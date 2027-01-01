/* $Id: access.c 49096 2014-07-01 18:48:17Z twilen $ */
/* $Log: access.c $
 * Revision 2.6  1999/09/11  16:45:50  Michiel
 * Bug (1024 byte blok supprort) in AccessTest fixed
 *
 * Revision 2.5  1999/07/28  09:24:56  Michiel
 * Unneeded anodeblock searches removed
 *
 * Revision 2.4  1999/05/07  16:49:00  Michiel
 * bugfixes etc
 *
 * Revision 2.3  1999/05/07  09:31:31  Michiel
 * bugfix
 *
 * Revision 2.2  1999/05/04  04:27:13  Michiel
 * debugged upto buildrext
 *
 * Revision 2.1  1999/04/30  12:17:58  Michiel
 * Accepts OK disks, bitmapfix and hardlink fix works
 *
 * Revision 1.2  1999/04/22  15:26:49  Michiel
 * compiled
 * */

#include <exec/ports.h>
#include <stdlib.h>
#include "pfs3.h"
#include "doctor.h"
#include <string.h>

/**************************************
 * Non-checking functions for access to structures on PFS3 disks
 **************************************/

/* get a buildblock from the buildblock cache
 */
cachedblock_t *GetBuildBlock(uint16 bloktype, uint32 seqnr)
{
	struct buildblock *bbl;
	
	for (bbl = HeadOf(&volume.buildblocks); bbl->next; bbl = bbl->next)
	{
		if (bbl->b.data->id == bloktype &&
			bbl->b.data->indexblock.seqnr == seqnr)
		{
			return &bbl->b;
		}
	}

	return NULL;
}

/* get reserved block
 * anything, except deldir, root, boot, dir and rext
 */
error_t GetResBlock(cachedblock_t *blok, uint16 bloktype, uint32 seqnr, bool fix)
{
	cachedblock_t blk, *t;
	uint32 blknr, *bp = NULL, index, offset;
	static uint32 gone;				/* the block REPAIR searched last in vain */
	static uint16 gonetype;
	error_t error = e_none;

	// controleer build block lijst
	t = GetBuildBlock(bloktype, seqnr);
	if (t)
	{
		blok->blocknr = t->blocknr;
		blok->mode = t->mode;
		memcpy(blok->data, t->data, SIZEOF_RESBLOCK);
		return e_none;
	}

	/* every anode of it asks again, and a search reads the whole reserved area */
	if (mode == repair && bloktype == gonetype && seqnr == gone)
		fix = false;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	index = seqnr/INDEX_PER_BLOCK;
	offset = seqnr%INDEX_PER_BLOCK;
	switch(bloktype)
	{
		case SBLKID:

			if (seqnr > MAXSUPER)
			{
				pfsfree (blk.data);
				return e_number_error;
			}
			
			bp = &rext.data->superindex[seqnr];
			if (!*bp)
			{
				if (fix)
				{
					adderror("superindex block not found");
					adderror("seq = %lu index = %lu offset = %lu %08lx", seqnr, index, offset, bloktype);
					error = RepairSuperIndex(bp, seqnr);
					if (error)
					{
						*bp = 0;
						gonetype = bloktype;
						gone = seqnr;
					}
					else
					{
						volume.writeblock((cachedblock_t *)&rext);
						KillAnodeBitmap();
					}
				}
			}
			break;

		case BMIBLKID:

			/* seqnr is derived from on-disk data and indexes a fixed
			 * size array in the rootblock, so it must be range checked
			 * like the SBLKID case above. Without this a corrupt seqnr
			 * read (and, in fix mode, wrote) past the end of the array.
			 */
			if (seqnr > MAXBITMAPINDEX)
			{
				pfsfree (blk.data);
				return e_number_error;
			}

			bp = &rbl->idx.large.bitmapindex[seqnr];
			if (!*bp)
			{
				if (fix)
				{
					adderror("bitmapindex block not found");
					adderror("seq = %lu index = %lu offset = %lu %08lx", seqnr, index, offset, bloktype);
					error = RepairBitmapIndex(bp, seqnr);
					if (error)
						*bp = 0;
					else
						c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
				}
			}
			break;

		case IBLKID:

			if (rbl->options & MODE_SUPERINDEX)
			{
				error = GetResBlock(&blk, SBLKID, index, fix);
				if (error)
				{
					pfsfree (blk.data);
					return error;
				}

				bp = &blk.data->indexblock.index[offset];
			}
			else
			{
				/* same range check as the driver's GetAnodeBlock() */
				if (seqnr > MAXSMALLINDEXNR)
				{
					pfsfree (blk.data);
					return e_number_error;
				}

				bp = &rbl->idx.small.indexblocks[seqnr];
			}
			if (!*bp)
			{
				if (fix)
				{
					adderror("anodeindex block not found");
					adderror("seq = %lu index = %lu offset = %lu %08lx", seqnr, index, offset, bloktype);
					error = RepairAnodeIndex(bp, seqnr);
					if (error)
					{
						*bp = 0;
						gonetype = bloktype;
						gone = seqnr;
					}
					else
					{
						/* the anodebitmap, which is made per aib, 
						 * could be too small
						 */
						KillAnodeBitmap();
						if (rbl->options & MODE_SUPERINDEX)
							volume.writeblock((cachedblock_t *)&blk);
						else
							c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
					}
				}
			}
			break;
			
		case ABLKID:
		
			error = GetResBlock(&blk, IBLKID, index, fix);
			if (error)
			{
				pfsfree (blk.data);
				return error;
			}
			
			bp = &blk.data->indexblock.index[offset];
			if (!*bp)
			{
				if (fix)
				{
					adderror("anode block not found");
					adderror("seq = %lu index = %lu offset = %lu %08lx", seqnr, index, offset, bloktype);
					/* RepairAnodeTree only visits the slots that are set: an
					 * emptied slot of a block in use is searched here, once
					 */
					if (mode == repair)
					{
						if (RepairAnodeBlock(bp, seqnr) || !*bp)
						{
							*bp = 0;
							gonetype = bloktype;
							gone = seqnr;
						}
						else
							volume.writeblock((cachedblock_t *)&blk);
					}
				}
			}
			break;

		case BMBLKID:

			error = GetResBlock(&blk, BMIBLKID, index, fix);
			if (error)
			{
				pfsfree (blk.data);
				return error;
			}

			bp = &blk.data->indexblock.index[offset];
			if (!*bp)
			{
				if (fix)
				{
					adderror("bitmap block not found");
					adderror("seq = %lu index = %lu offset = %lu %08lx", seqnr, index, offset, bloktype);
					error = RepairBitmapBlock(bp, seqnr);
					if (error)
						*bp = 0;
					else
						volume.writeblock((cachedblock_t *)&blk);
				}
			}
			break;
	}

	blknr = *bp;

	pfsfree (blk.data);
	if (!blknr)
		return e_not_found;

	error = volume.getblock(blok, blknr);
	if (error)
		return error;

	return e_none;
}

static c_anodeblock_t tablk = { 0 };
static ULONG tanodedata[MAXRESBLOCKSIZE / 4];
static anodeblock_t *tanodeblk = (anodeblock_t*)tanodedata;

/* the 512 bytes of the block that hold [n], one of the numbers of an anode */
#define PART(n)	(((uint8 *)&(n) - (uint8 *)blk->data) / 512)

/* An anode outside the volume (as it was before REPAIR cut it to a smaller partition), not one in use
 * without blocks: it is of some other block. That of a hard link has the numbers of anodes in it,
 * which can be that high.
 */
static bool Foreign(anode_t *n)
{
	return n->blocknr >= max(volume.disksize, volume.oldsize) && (n->blocknr != 0xffffffff || n->clustersize) && (uint16)n->blocknr >= ANODES_PER_BLOCK;
}

/* Something names anode [offset] of the block, but its block number is 0: the handler never
 * leaves an anode in use like that. Or it is a foreign one. With all 512 bytes around it zero,
 * or a foreign anode in them, that part of the block was lost, and the empty and the foreign anodes
 * of all such parts become those of the newest older copy. A part with more foreign anodes than
 * others is old data of another block, whose numbers can look right: every anode with a number in it
 * comes from the copy. That comes before any of them is used, for each block, with ANODES_PER_BLOCK
 * as [offset]. Anodes that nothing names go again with the repair of the anode bitmap.
 */
void FillHole(c_anodeblock_t *blk, uint32 offset)
{
	static uint32 searched = ~0UL;		/* the last block a copy was searched for */
	anode_t *node = blk->data->nodes;
	c_anodeblock_t copy;
	uint32 i, used = 0, bloknr;
	int foreign[MAXRESBLOCKSIZE / 512] = { 0 };		/* how many more than others */
	bool old = false, filled = false;

	for (i = 0; i < SIZEOF_RESBLOCK / 4; i++)
		if (((uint32 *)blk->data)[i])
			used |= 1 << i / 128;
	for (i = 0; i < ANODES_PER_BLOCK; i++)
		if (Foreign(&node[i]))
		{
			used &= ~(1 << PART(node[i].blocknr));
			foreign[PART(node[i].blocknr)]++;
		}
		else if (node[i].blocknr)
			foreign[PART(node[i].blocknr)]--;
	for (i = 0; i < SIZEOF_RESBLOCK / 512; i++)
		old |= foreign[i] > 0;
	if ((offset < ANODES_PER_BLOCK ? used & 1 << PART(node[offset].blocknr) : !old) || searched == blk->data->seqnr)
		return;
	searched = blk->data->seqnr;

	volume.status(1, "Searching anode block", 256);
	if (!(bloknr = SearchBlock(ABLKID, searched, blk->blocknr, blk->data->datestamp - 1, 0, 0)))
		return;
	copy.data = pfsmalloc(SIZEOF_RESBLOCK);
	if (!volume.getblock((cachedblock_t *)&copy, bloknr))
		for (i = 0; i < ANODES_PER_BLOCK; i++)
			if (foreign[PART(node[i].clustersize)] > 0 || foreign[PART(node[i].next)] > 0 ||
				(!(used & 1 << PART(node[i].blocknr)) && copy.data->nodes[i].blocknr &&
				(!node[i].blocknr || Foreign(&node[i]))))
			{
				node[i] = copy.data->nodes[i];
				filled = true;
			}
	pfsfree(copy.data);
	if (filled)
	{
		volume.writeblock((cachedblock_t *)blk);
		fixederror("Replaced block %lu with backup %lu", blk->blocknr, bloknr);
		if (blk != &tablk)
			tablk.data = NULL;			/* kill anode read cache */
	}
}

bool GetAnode(canode_t *anode, uint32 anodenr, bool fix)
{
	anodenr_t *split = (anodenr_t *)&anodenr;

	if (!(tablk.data && tanodeblk->seqnr == split->seqnr))
	{
		tablk.data = tanodeblk;
		if (GetResBlock((cachedblock_t *)&tablk, ABLKID, split->seqnr, fix))
		{
			tablk.data = NULL;
			return false;
		}
	}

	/* slot ANODES_PER_BLOCK is one past the last one in the block */
	if (split->offset >= ANODES_PER_BLOCK)
		return false;

	if (fix && mode == repair && (!tablk.data->nodes[split->offset].blocknr || Foreign(&tablk.data->nodes[split->offset])))
		FillHole(&tablk, split->offset);

	anode->nr = anodenr;
	anode->clustersize = tablk.data->nodes[split->offset].clustersize;
	anode->blocknr     = tablk.data->nodes[split->offset].blocknr;
	anode->next        = tablk.data->nodes[split->offset].next;
	return true;
}

/* The date of the block of this anode, 0 without one */
uint32 AnodeDate(uint32 anodenr)
{
	canode_t anode;

	return GetAnode(&anode, anodenr, false) ? tablk.data->datestamp : 0;
}

/* The number of that block, 0 without one */
uint32 AnodeBlock(uint32 anodenr)
{
	canode_t anode;

	return GetAnode(&anode, anodenr, false) ? tablk.blocknr : 0;
}

bool SaveAnode(canode_t *anode, uint32 nr)
{
	anodenr_t *split = (anodenr_t *)&nr;
	c_anodeblock_t ablk;
	static uint32 buffer[MAXRESBLOCKSIZE/4];

	tablk.data = NULL;			/* kill anode read cache */
	ablk.data = (anodeblock_t *)buffer;
	if (GetResBlock((cachedblock_t *)&ablk, ABLKID, split->seqnr, false))
		return false;

	/* slot ANODES_PER_BLOCK is one past the last one in the block: with
	 * 4096 byte reserved blocks it lands exactly on the end of 'buffer'
	 */
	if (split->offset >= ANODES_PER_BLOCK)
		return false;

	ablk.data->nodes[split->offset].clustersize = anode->clustersize;
	ablk.data->nodes[split->offset].blocknr     = anode->blocknr;
	ablk.data->nodes[split->offset].next        = anode->next;
	volume.writeblock((cachedblock_t *)&ablk);
	return true;
}

ULONG GetDEFileSize(struct direntry *direntry, struct extrafields *extra, ULONG *high)
{
	*high = 0;
	if (rbl->options & MODE_LARGEFILE)
		*high = extra->fsizex;
	return direntry->fsize;
}

ULONG GetDDFileSize(struct deldirentry *dde, ULONG *high)
{
	*high = 0;
	if ((rbl->options & MODE_LARGEFILE) && dde->filename[0] < DELENTRYFNSIZE) {
		UWORD fsizex;

		memcpy(&fsizex, &dde->filename[16], sizeof(fsizex));
		*high = fsizex;
		return dde->fsize;
	}
	return dde->fsize;
}
