/* $Id: fullscan.c 49096 2014-07-01 18:48:17Z twilen $ */
/* $Log: fullscan.c $
 * Revision 2.5  1999/09/10  22:14:49  Michiel
 * Bugfixes etc (1.4)
 *
 * Revision 2.4  1999/05/07  16:49:00  Michiel
 * bugfixes etc
 *
 * Revision 2.3  1999/05/04  17:59:09  Michiel
 * check mode, logfile, search rootblock implemented
 * bugfixes
 *
 * Revision 2.2  1999/05/04  04:27:13  Michiel
 * debugged upto buildrext
 *
 * Revision 2.1  1999/04/30  12:17:58  Michiel
 * Accepts OK disks, bitmapfix and hardlink fix works
 *
 * Revision 1.1  1999/04/22  15:25:10  Michiel
 * Initial revision
 * */

#define __USE_SYSBASE
#include <string.h>
#include <math.h>

#include "pfs3.h"
#include "doctor.h"
#include <proto/exec.h>
#include <proto/dos.h>
#include <clib/alib_protos.h>
#include <dos/dos.h>
#include <stdlib.h>
#include <stdio.h>

uint32 maxdatestamp = 0;
static bool pfsblocks;		/* SearchBlocks came across a block of a reserved area, of any type */


static void AddBuildBlockNode(char *name, struct buildblock *bbl)
{
//	printf("ABBN %s %p %p %x\n", name, bbl, bbl->b.data, bbl->b.data->id);
	MinAddHead(&volume.buildblocks, bbl);
}

void InitFullScan(void)
{
	NewList((struct List *)&volume.buildblocks);
}

/* free mem etc */
void ExitFullScan(void)
{	
	buildblock_t *bbl, *next;

	for (bbl = HeadOf(&volume.buildblocks); (next=bbl->next); bbl=next)
	{
		if (bbl->b.data)
			pfsfree(bbl->b.data);
		pfsfree (bbl);
	}
}

/* Allocate create blocks. Write them to the cache and free
 * memory.
 * pre: resbitmap ready and valid
 */
error_t AllocBuildBlocks(void)
{
	buildblock_t *bbl, *next;
	cachedblock_t tblk;
	error_t error = e_none;
	uint32 blocknr, offset, seqnr;
	uint16 type;

	for (bbl = HeadOf(&volume.buildblocks); bbl->next; bbl=next)
	{
//		printf("abb %p %p %x\n", bbl, bbl->b.data, bbl->b.data->id);
		volume.progress(0, 1);
		next = bbl->next;
		blocknr = fs_AllocResBlock();
//		printf("%ld %ld\n", next, blocknr);
		if (blocknr)
		{
			bbl->b.blocknr = blocknr;
			bbl->b.mode = done;
			volume.writeblock(&bbl->b);
			UpdateCache();		/* before it is named: an older copy of it can be in this place */
//			printf("id %lx\n", bbl->b.data->id);
			switch(bbl->b.data->id)
			{
				case EXTENSIONID:
					rbl->extension = blocknr;
					c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
					rext.mode = check;
					rext.data = pfscalloc(1, SIZEOF_RESBLOCK);
					rext.blocknr = blocknr;
					memcpy(rext.data, bbl->b.data, SIZEOF_RESBLOCK); 
					break;

				case SBLKID:
					rext.data->superindex[bbl->b.data->indexblock.seqnr] = blocknr;
					volume.writeblock((cachedblock_t *)&rext);
					break;

				case BMIBLKID:
					rbl->idx.large.bitmapindex[bbl->b.data->indexblock.seqnr] = blocknr;
					c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
					break;

				case IBLKID:
					/* MODE_SUPERINDEX, not MODE_SUPERDELDIR, decides
					 * whether anode index blocks hang off a superblock
					 * (cf. GetResBlock). Harmless while BuildRootBlock
					 * set neither bit; with supermode rebuilt this would
					 * store a superblock index in idx.small.indexblocks,
					 * which overlaps idx.large.bitmapindex.
					 */
					if (!(rbl->options & MODE_SUPERINDEX))
					{
						rbl->idx.small.indexblocks[bbl->b.data->indexblock.seqnr] = blocknr;
						c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
						break;
					}
					type = SBLKID;

				case BMBLKID:
					if (bbl->b.data->id == BMBLKID)
						type = BMIBLKID;

					seqnr = bbl->b.data->indexblock.seqnr/INDEX_PER_BLOCK;
					offset = bbl->b.data->indexblock.seqnr%INDEX_PER_BLOCK;
					tblk.data = pfscalloc(1, SIZEOF_RESBLOCK);
					/* without that one the next pass builds it, and names this block */
					if (!GetResBlock(&tblk, type, seqnr, true))
					{
						tblk.data->indexblock.index[offset] = blocknr;
						volume.writeblock(&tblk);
					}
					pfsfree(tblk.data);
					break;

			}
			MinRemove(bbl);
			pfsfree(bbl->b.data);
			pfsfree(bbl);
		}
		else
		{
			adderror("Allocation error");
			error = e_alloc_fail;
		}
	}
//	printf("abb %ld\n", error);
	return error;
}

/* Allocate a block from the generated reserved bitmap.
 * This reserved bitmap must be complete and valid
 */
uint32 fs_AllocResBlock(void)
{
	uint32 i, field, blocknr;
	int32 j;

	for (i=0; i<volume.resbitmap->lwsize; i++)
	{
		field = volume.resbitmap->map[i];
		if (field)
		{
			for (j=31; j>=0; j--)
			{
				if (field & (1 << j))
				{
					blocknr = rbl->firstreserved + (i*32+(31-j))*volume.rescluster;
					if (blocknr < rbl->lastreserved)
					{
						volume.resbitmap->map[i] &= ~(1 << j);
						/* the one with the bad sector, which this replaces, can be free by now */
						if (c_ClearBlock(volume.firstblock + blocknr, SIZEOF_RESBLOCK))
							return blocknr;
					}
				}
			}
		}
	}

	/* reserved area full */
	return 0;
}

/* Redefine volume from rootblock located at 'bloknr'. On error it stays as it was.
 */
error_t Repartition(uint32 bloknr)
{
	rootblock_t *nrbl;			/* not the global rbl */
	error_t error = e_none;
	volume_t old = volume;
	int shift;

	if (bloknr < ROOTBLOCK)
		return e_syntax_error;

	nrbl = pfscalloc(1, MAXRESBLOCKSIZE);

	/* Read the rootblock this call is about. Reading the standard
	 * location instead made the misplaced-rootblock path re-read the
	 * block whose absence started the search, so it always failed the
	 * check below - the one caller that passes a searched-for block
	 * number was the one that could not work.
	 */
	error = c_GetBlock ((uint8 *)nrbl, bloknr, volume.blocksize);
	if (error)
		goto ret_error;

	if (!IsRootBlock(nrbl) || !(nrbl->disksize >> volume.blocklogshift))
	{
		error = e_syntax_error;
		goto ret_error;
	}

	/* a misplaced volume with blocks of another size than the RDB says: with
	 * that size none of its block numbers is right
	 */
	for (shift = 0; shift <= 3; shift++)
		if (shift != volume.blocklogshift && SizeFits(nrbl, nrbl->disksize, shift))
		{
			error = e_syntax_error;
			goto ret_error;
		}

	/* the size field is in native sectors, the block numbers are in
	 * logical blocks; treating one as the other redefined the volume
	 * 2, 4 or 8 times too large on a >512 byte block volume, putting
	 * lastblock - and with it every bounds check - past the end of the
	 * partition
	 */
	volume.firstblock = bloknr - ROOTBLOCK;
	volume.disksize = min(nrbl->disksize >> volume.blocklogshift, (0xFFFFFFFFUL >> volume.blocklogshift) - volume.firstblock);	/* none behind sector 2^32 */
	volume.lastblock = volume.firstblock + volume.disksize - 1;

	/* the volume is now described by this rootblock, so the native
	 * values have to follow it rather than keep describing the RDB
	 * partition that was just rejected
	 */
	volume.firstblocknative = volume.firstblock << volume.blocklogshift;
	volume.lastblocknative = ((volume.lastblock + 1) << volume.blocklogshift) - 1;
	volume.disksizenative = (volume.lastblock - volume.firstblock) << volume.blocklogshift;
	volume.fulldisksizenative = nrbl->disksize;

	volume.lastreserved = nrbl->lastreserved;
	volume.repartitioned = true;

	/* the way to the disk was chosen for the end the partition has: behind it
	 * 32-bit commands can reach a wrong place (past 4 GB), or the disk ends
	 */
	if (volume.lastblocknative > old.lastblocknative &&
		(!SetAccessmode(detectbuf) || volume.getrawblocks(detectbuf, 1, volume.lastblock)))
	{
		volume = old;
		error = e_read_error;
	}

 ret_error:

	pfsfree(nrbl);
	return error;
}

/* Does this start as a block of the reserved area? All of them have 0 behind the id. */
bool IsReservedId(void *data)
{
	static const uint16 ids[] = { DBLKID, ABLKID, IBLKID, BMBLKID, BMIBLKID, DELDIRID, EXTENSIONID, SBLKID };
	uint16 *id = data;
	int i;

	for (i = 0; i < 8 && *id != ids[i]; i++);
	return i < 8 && !id[1];
}

/* Last block of the reserved area from the reserved bitmap that follows the
 * rootblock on disk. The bitmap has no length of its own: the area ends with
 * the last long that has a free bit. When it is full there it goes on behind
 * that, as long as most of the 32 blocks of a long start as blocks of the area:
 * some can be damaged. The cluster ends with the area, or before the first
 * reserved block that it has free or that starts as a block of its own.
 * The end in [rbl] counts with the free twentieth of pfsdoctor, that fits any:
 * it tells that more of the bitmap follows, and where the area ends when the
 * file behind it starts like one. With another twentieth one of the two is damaged.
 * 0 without a bitmap, or when format does not give an area of that size a
 * cluster of that size, else [cluster] is that size.
 */
uint32 BitmapLastReserved(rootblock_t *rbl, uint32 *cluster)
{
	uint32 resblocksize = rbl->reserved_blksize;
	uint32 *buf, *l, first[8], i, k, ids, skip, n = 0, last = 0, known = 0;
	bool end = false;

	if (rbl->alwaysfree == volume.disksize / 20 && !((rbl->lastreserved - ROOTBLOCK + 1) % (32 * volume.rescluster)))
		known = (rbl->lastreserved - ROOTBLOCK + 1) / (32 * volume.rescluster);

	buf = pfscalloc(1, resblocksize);

	for (k = 0; k < 256; k++)
	{
		if ((end = last && known <= n && (last < n || last == known)))
			break;

		/* the sector of the rootblock can be a bad one, and nothing in it is needed */
		skip = !k && volume.blocksize == sizeof(rootblock_t);
		if (c_GetBlock((uint8 *)buf + skip * volume.blocksize, ROOTBLOCK + volume.firstblock + k * volume.rescluster + skip, resblocksize - skip * volume.blocksize))
			break;

		l = buf;
		if (!k)
		{
			bitmapblock_t *bm = (bitmapblock_t *)((rootblock_t *)buf + 1);

			if (bm->id != BMBLKID)
				break;
			l = (uint32 *)bm->bitmap;
			memcpy(first, l, sizeof(first));
		}
		else
		{
			if ((end = IsReservedId(buf) || (first[k / 32] & (0x80000000UL >> (k % 32)))))
				break;
		}

		for (; l < buf + resblocksize / 4; l++)
		{
			n++;
			if (*l)
				last = n;
		}
		while (last && last < n && last != known)
		{
			for (ids = i = 0; i < 32; i++)
				ids += !c_GetBlock((uint8 *)buf, ROOTBLOCK + volume.firstblock + (last * 32 + i) * volume.rescluster, resblocksize) && IsReservedId(buf);
			if (ids < 24)
				break;
			last++;
		}
	}
	pfsfree(buf);

	/* the cluster of format.c: 125 longs beside the rootblock, 256 in each 1K behind it */
	i = 1 + (last + 130) / 256;
	if (!end || !last || (1024 * i + resblocksize - 1) / resblocksize != k)
		return 0;
	*cluster = k * volume.rescluster;
	return ROOTBLOCK + last * 32 * volume.rescluster - 1;
}

/* The size of the reserved blocks as format chooses it (MakeRootBlock): larger ones past the 1K and
 * 2K bitmap limits, counted in sectors of the drive, and none is smaller than a logical block.
 */
uint32 FormatResblocksize(void)
{
	uint32 n = volume.fulldisksizenative;

	return max(volume.blocksize, n > MAXDISKSIZE2K ? 4096 : n > MAXDISKSIZE1K ? 2048 : 1024);
}

/* special case: no alloc needed
 * Create rootblock. The datestamp is set to the highest value found by
 * SeachBlocks, increased by 0x299. All references are uptodate.
 * before: the volume from before the last format is wanted (UNFORMAT)
 */
error_t BuildRootBlock(rootblock_t *rbl, bool before)
{
	struct DateStamp time;
	uint32 i, j;
	scanelement_t ind[MAXBITMAPINDEX + 1];
	uint32 resblocksize = FormatResblocksize();

	volume.status(0, "Building rootblock", 3);
	memset (rbl, 0, volume.blocksize);
	DateStamp (&time);

	rbl->disktype = ID_PFS_DISK;
	/* MODE_EXTENSION because BuildRext() always builds one - without the
	 * bit the driver ignores the extension block entirely, and with it
	 * the superindex. MODE_LONGFN so that entries with names longer than
	 * 31 characters are not thrown away by the directory pass that comes
	 * after this rebuild; see BuildRext() for the size. That pass also sets
	 * MODE_LARGEFILE when it finds a file above 4 GB.
	 */
	rbl->options = MODE_HARDDISK | MODE_SPLITTED_ANODES | MODE_DIR_EXTENSION |
			MODE_SIZEFIELD | MODE_DATESTAMP | MODE_EXTROVING |
			MODE_EXTENSION | MODE_LONGFN;

	/* the size field holds the partition size in native sectors, which
	 * is what the driver stores and what CheckRootBlock() compares
	 * against; volume.disksize counts logical blocks
	 */
	rbl->disksize = volume.fulldisksizenative;

	/* the anode index needs superblocks past MAXSMALLDISK */
	if (volume.disksize > MAXSMALLDISK)
		rbl->options |= MODE_SUPERINDEX;

	/* reserved blocks over 1024 bytes, or logical blocks over 512, mean
	 * the new on-disk format
	 */
	if (resblocksize > 1024 || volume.blocklogshift) {
		rbl->disktype = ID_PFS2_DISK;
	}

	if (rbl->disktype == ID_PFS2_DISK) {
		if (volume.disksize > MAXDISKSIZE4K) {
			adderror("Too large (>1.6TB) partition size");
			return e_options_error;
		}
	} else {
		if (volume.disksize > MAXDISKSIZE1K) {
			adderror("Too large (>104GB) partition size");
			return e_options_error;
		}
	}

	volume.rescluster = resblocksize / volume.blocksize;
	rbl->reserved_blksize = resblocksize;
	
	rbl->datestamp = ~0;	// don't be a break on search functions
	rbl->creationday = (UWORD)time.ds_Days;
	rbl->creationminute = (UWORD)time.ds_Minute;
	rbl->creationtick = (UWORD)time.ds_Tick;
	rbl->protection	= 0xf0;
	rbl->firstreserved = 2;
	/* the scan stops at the first stretch of free reserved blocks */
	if (!(rbl->lastreserved = BitmapLastReserved(rbl, &i)))
		rbl->lastreserved = SearchLastReserved(&volume);
	else
		rbl->rblkcluster = i;	/* only the rootblock is lost: that bitmap still tells what was in use (WasFree) */
	if (before && rbl->rblkcluster)
	{
		/* it is of the last format, and does not tell what was in use before */
		rbl->lastreserved = LastReservedBefore(rbl->lastreserved);
		rbl->rblkcluster = 0;
	}
	volume.progress(0,1);
	rbl->reserved_free = (rbl->lastreserved - rbl->firstreserved)/volume.rescluster;

	/* blocks 0 .. lastreserved are taken by the reserved area, so the
	 * free count is disksize - lastreserved - 1. volume.disksize counts
	 * the blocks that really exist between the partition limits; using
	 * the raw partition size handed out a block past the end.
	 */
	rbl->blocksfree = volume.disksize - rbl->lastreserved - 1;
	rbl->alwaysfree = rbl->blocksfree/20;

	rbl->diskname[0] = strlen("FixedDisk");
	memcpy(rbl->diskname+1, "FixedDisk", strlen("FixedDisk"));
	
	/* extension is created by build extension */

	/* create bitmap index */
	memset (ind, 0, (MAXBITMAPINDEX + 1) * sizeof(scanelement_t));
	volume.status(1, "Searching bitmap blocks", rbl->lastreserved - 2);
	SearchBlocks(ind, 0, MAXBITMAPINDEX, rbl->firstreserved, rbl->lastreserved, BMIBLKID);
	/* the partition of another filesystem: with NONINTERACTIVE nobody was asked */
	if (!pfsblocks)
		return e_rbl_not_found;
	volume.progress(0,1);
	if (rbl->options & MODE_SUPERINDEX)
		j = MAXBITMAPINDEX + 1;
	else
		j = MAXSMALLBITMAPINDEX + 1;

	for (i=0; i<j; i++)
		rbl->idx.large.bitmapindex[i] = ind[i].blocknr;

	/* create anodeindex */
	if (!(rbl->options & MODE_SUPERINDEX))
	{
		memset (ind, 0, (MAXBITMAPINDEX + 1) * sizeof(scanelement_t));
		volume.status(1,"Searching index blocks", rbl->lastreserved - 2);
		SearchBlocks(ind, 0, MAXSMALLINDEXNR, rbl->firstreserved, rbl->lastreserved, IBLKID);
		for (i = 0; i< MAXSMALLINDEXNR + 1; i++)
			rbl->idx.small.indexblocks[i] = ind[i].blocknr;
	}
	rbl->datestamp = maxdatestamp + 0x200;
	volume.progress(0,1);
	volume.status(1, " ", 100);
	return e_none;
}

/* Search deldirblocks, indexblocks, anodeblocks, bitmapblocks
 * el = preallocated and cleared array of scanelement for storing result
 * seqlow = lowest element array
 * seqhigh = highest element array
 * start = first blocknr
 * stop = last blocknr
 * A block newer than the rootblock is of an update that never committed. While
 * the rootblock itself is built its date is ~0.
 */
void SearchBlocks(scanelement_t el[], uint32 seqlow, uint32 seqhigh,
	uint32 start, uint32 stop, uint16 bloktype)
{
	cachedblock_t blk;
	uint32 i, seqnr, ds = 0;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	volume.status(1, NULL, (stop-start)/volume.rescluster);
	for (i = start; i <= stop; i+=volume.rescluster)
	{
		volume.progress(1,1);
		if (volume.getblock(&blk, i))
			continue;

		pfsblocks |= IsReservedId(blk.data);
		if (blk.data->id == bloktype)
		{
			seqnr = blk.data->indexblock.seqnr;
			ds = blk.data->indexblock.datestamp;
			if (seqnr >= seqlow && seqnr <= seqhigh &&
				ds <= rbl->datestamp && ds >= el[seqnr-seqlow].datestamp)
			{
				el[seqnr-seqlow].blocknr = i;
				el[seqnr-seqlow].datestamp = ds;
				maxdatestamp = max(ds, maxdatestamp);
			}
		}
	}

	pfsfree (blk.data);
	volume.status(1," ",100);
}

/* search for a block on a volume.
 * bloktype - kind of block to look for
 * seqnr - longword on offset 8 (not for REXT)
 * last - blocknr. Max is last + 32
 * datestamp - maximum datestamp on offset 4, 0 = no max
 * anodenr, parent - for dirblocks only, 0 = ignore
 * returns bloknr
 *
 * bloktypes: REXT, BM, BMI, S, AI, A, D
 */
uint32 SearchBlock(uint16 bloktype, uint32 seqnr, uint32 last, uint32 datestamp, uint32 anodenr,
	uint32 parent)
{
	cachedblock_t blk;
	uint32 ds, tmp, i, top, pos, left, bloknr;
	int found = 0;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	bloknr = ds = 0;

	if (!datestamp)
		datestamp = rbl->datestamp;

	/* every reserved block once, down from last and then from the end. They
	 * start at the rootblock, so not at multiples of rescluster.
	 */
	top = (rbl->lastreserved - ROOTBLOCK) / volume.rescluster;
	pos = last ? min(top, (last + 64 - ROOTBLOCK) / volume.rescluster) : top;

	volume.status(1,NULL,1024);
	for (left = top + 1; left; left--, pos = pos ? pos - 1 : top)
	{
		i = ROOTBLOCK + pos * volume.rescluster;

		/* break if nothing found for 512 blocks, and already found promising
		 * candidate. Uses roundrobin allocation: from the place of the lost block the
		 * newest copy comes first, not from the end of the area when it is not known
		 */
		if (last && found && !--found)
			break;

		volume.progress(1,1);
		if (volume.getblock(&blk, i))
			continue;

		if (blk.data->id == bloktype)
		{
			if (blk.data->indexblock.seqnr != seqnr && bloktype != EXTENSIONID)
				continue;

			if (anodenr && (blk.data->dirblock.anodenr != anodenr ||
					blk.data->dirblock.parent != parent))
				continue;

			/* found block */
			tmp = (bloktype == EXTENSIONID) ?
				  (blk.data->extensionblock.datestamp) :
				  (blk.data->dirblock.datestamp);

			if (datestamp && tmp > datestamp)
				continue;

			/* a promising candidate, or one more of its date: a newer one can follow */
			if (tmp >= ds && datestamp && datestamp - tmp < 100)
				found = 512;		// 1.3: was 128

			/* with a full cache a commit writes a block more than once, each time to a place
			 * behind the last. So of those with one date the last one in front of the lost
			 * block counts: one behind it is from before a format or a round ago, and one in
			 * a place that was in use shows a write that got lost, a copy is in a free one
			 */
			if (tmp > ds || !bloknr || (tmp == ds && (i < last) * 2 + WasFree(i) > (bloknr < last) * 2 + WasFree(bloknr)))
			{
				ds = tmp;
				bloknr = i;
			}
		}
	}

	pfsfree (blk.data);
	volume.status(1," ",100);
	return bloknr;
}

/* Get last reserved block */
uint32 SearchLastReserved(volume_t *vol)
{
	cachedblock_t blk;
	/* format with RESERVED makes the area as large as it is told, 32 blocks at a time */
	uint32 i, last, cdwn, end = vol->disksize - 32 * volume.rescluster;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	cdwn = 4096;
	/* the default is not less than a 256th of the sectors, counted as 512 bytes, or a 512th above 256 GB */
	i = last = (vol->fulldisksizenative > 1UL << 29 ? vol->fulldisksizenative : vol->fulldisksizenative * 2) / vol->blocksize;
	i += ROOTBLOCK - i % volume.rescluster;
	vol->status(1, "Scanning disk", end - last);
	while (i < end)
	{
		vol->progress(1,1);
		/* A block of a file that only starts like one would take the files before it into
		 * the reserved area, and they would go. So would what is behind a bad sector if
		 * the scan ended there. A file that is the image of another PFS volume is not
		 * told apart.
		 */
		if (!volume.getblock(&blk, i) && IsReservedId(blk.data))
		{
			cdwn = 1024;
			last = i;
		}
		else if (!cdwn--)
			break;		/* these are not reserved */

		i += volume.rescluster;
	}

	pfsfree (blk.data);
	vol->status(1, " ", 100);
	/* format takes 32 blocks at a time; the handler refuses an area that ends inside a block */
	return last + 32 * volume.rescluster - 1 - (last - ROOTBLOCK) % (32 * volume.rescluster);
}

/* Search filesystem on specified execdevice/unit. Start at startblok,
 * end at endblok
 */
uint32 SearchFileSystem(uint32 startblok, uint32 endblok)
{
	rootblock_t *rbl;
	uint32 blnr = 0, b;

	rbl = pfscalloc(1, MAXRESBLOCKSIZE);

	volume.status(0, "Searching filesystem", endblok-startblok);
	/* every block: rescluster is 0 until a rootblock is accepted */
	for (b = startblok; b<endblok; b++)
	{
		volume.progress(1,1);
		// read block and check if it is a rootblock */
		if (c_GetBlock ((uint8 *)rbl, b, volume.blocksize))
			break;

		if (IsRootBlock(rbl))
		{
			blnr = b;
			break;
		}
	}

	pfsfree(rbl);
	return blnr;
}

/* cached block structure is managed by caller
 * block data is managed by this function
 * creates an extension block with uptodate reference to
 * superblock and no deldir.
 */
error_t BuildRext(c_extensionblock_t *rext)
{
	struct DateStamp time;
	struct buildblock *bbl;
	extensionblock_t *r;
	scanelement_t ind[MAXSUPER + 1];
	int i;

	volume.status(1, "Building rext", (rbl->lastreserved-rbl->firstreserved)/volume.rescluster);

	r = rext->data = pfscalloc(1, SIZEOF_RESBLOCK);
	bbl = pfsmalloc(sizeof(struct buildblock));

	memset (r, 0, volume.blocksize);
	memset (bbl, 0, sizeof(*bbl));
	DateStamp (&time);

	r->id = EXTENSIONID;
	r->datestamp = rbl->datestamp;
	r->pfs2version = (17<<16) + 99;
	/* MODE_LONGFN is set on the rebuilt rootblock, so this has to hold a
	 * size the driver accepts (< FNSIZE) and pfsdoctor considers legal
	 * (30..108). The original size cannot be recovered, so take the
	 * largest one: a smaller value would make the directory pass delete
	 * every entry whose name is longer than it.
	 */
	r->fnsize = FNSIZE - 1;
	/* the DosEnvec stored at format time went with the old block */
	rbl->options &= ~MODE_STORED_GEOM;
	/* the epoch of the old extension is gone: no index written so far is
	 * valid */
	if (rbl->options & MODE_INDEXING)
		r->index_epoch = rbl->datestamp + 1;
	r->root_date[0] = time.ds_Days;
	r->root_date[1] = time.ds_Minute;
	r->root_date[2] = time.ds_Tick;

	volume.progress(1, 1);
	if (rbl->options & MODE_SUPERINDEX)
	{
		memset (ind, 0, (MAXSUPER + 1) * sizeof(scanelement_t));
		SearchBlocks(ind, 0, MAXSUPER, rbl->firstreserved, rbl->lastreserved, SBLKID);
		for (i=0; i<16; i++)
			r->superindex[i] = ind[i].blocknr;
	}

	/* add to list */
	bbl->b.blocknr = rext->blocknr = ~0;
	bbl->b.mode    = rext->mode    = build;
	bbl->b.data    = (reservedblock_t *)r;
	AddBuildBlockNode("BuildRext", bbl);

	volume.status(1, " ", 100);
	return e_none;
}


/* zet mode to build. With needchild a block that would index nothing is
 * not built (e_not_found): a missing block is only rebuilt for its children.
 */
error_t BuildIndexBlock(c_indexblock_t *blk, uint16 bloktype, uint32 seqnr, bool needchild)
{
	struct buildblock *bbl;
	indexblock_t *ib;
	int i;
	uint16 childtype;
	scanelement_t *ind;

	switch (bloktype)
	{
		case IBLKID:	childtype = ABLKID; break;
		case BMIBLKID:	childtype = BMBLKID; break;
		case SBLKID:	childtype = IBLKID; break;
		default:		return e_fatal_error;
	}

	volume.status(1, "Building indexblock", INDEX_PER_BLOCK);
	ind = pfscalloc(INDEX_PER_BLOCK, sizeof(scanelement_t));

	SearchBlocks (ind, seqnr*INDEX_PER_BLOCK, seqnr*INDEX_PER_BLOCK + INDEX_PER_BLOCK - 1, rbl->firstreserved, rbl->lastreserved, childtype);
	for (i=0; i<INDEX_PER_BLOCK && !ind[i].blocknr; i++);
	if (needchild && i == INDEX_PER_BLOCK)
	{
		pfsfree(ind);
		return e_not_found;
	}

	ib = blk->data = pfscalloc(1, SIZEOF_RESBLOCK);
	bbl = pfsmalloc(sizeof(struct buildblock));

	memset (ib, 0, volume.blocksize);
	memset (bbl, 0, sizeof(*bbl));

	ib->id = bloktype;
	ib->datestamp = rbl->datestamp;
	ib->seqnr = seqnr;

	/* fill index */
	for (i=0; i<INDEX_PER_BLOCK; i++)
		ib->index[i] = ind[i].blocknr;
	
	/* add to list */
	bbl->b.blocknr = blk->blocknr = ~0;
	bbl->b.mode    = blk->mode    = build;
	bbl->b.data    = (reservedblock_t *)ib;
	AddBuildBlockNode("BuildIndexBlock", bbl);

	pfsfree(ind);
	volume.status(1, " ", 100);
	return e_none;
}

/* A bitmap block with everything in use: until RepairMainBitmap fills it in,
 * the handler must not find a free block in it.
 */
error_t BuildBitmapBlock(c_bitmapblock_t *blk, uint32 seqnr)
{
	struct buildblock *bbl;
	bitmapblock_t *bmb;

	volume.status(1, "Building bitmapblock", 100);
	bmb = blk->data = pfscalloc(1, SIZEOF_RESBLOCK);
	bbl = pfsmalloc(sizeof(struct buildblock));

	/* the buffer is SIZEOF_RESBLOCK, not one logical block */
	memset (bmb, 0, SIZEOF_RESBLOCK);
	memset (bbl, 0, sizeof(*bbl));

	bmb->id = BMBLKID;
	bmb->datestamp = rbl->datestamp;
	bmb->seqnr = seqnr;

	/* add to list */
	bbl->b.blocknr = blk->blocknr = ~0;
	bbl->b.mode    = blk->mode    = build;
	bbl->b.data    = (reservedblock_t *)bmb;
	AddBuildBlockNode("BuildBitmapBlock", bbl);

	volume.status(1, " ", 100);
	return e_none;
}
