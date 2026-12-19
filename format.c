/* $Id: format.c 11.29 1999/05/14 11:21:33 Michiel Exp Michiel $ */
/* $Log: format.c $
 * Revision 11.29  1999/05/14  11:21:33  Michiel
 * Bigger reserved area (2x)
 * MODE_LONGFN
 *
 * Revision 11.28  1999/03/09  10:26:35  Michiel
 * 00136, 00137: 1024 byte sector support
 * 00114: reserved roving
 * 00110: release number define
 *
 * Revision 11.27  1999/02/22  16:27:09  Michiel
 * Changes for increasing deldir capacity
 *
 * Revision 11.26  1998/10/05  16:30:48  Michiel
 * fixed version number error in requester
 *
 * Revision 11.25  1998/09/27  11:26:37  Michiel
 * fixed supermode related bugs
 *
 * Revision 11.24  1998/09/03  07:12:14  Michiel
 * versie 17.4
 * bugfixes 118, 121, 123 and superindexblocks and td64 support
 *
 * Revision 11.23  1998/06/13  01:46:22  Michiel
 * show format requester longer
 * fixed bug 117
 * patched bug 118
 *
 * Revision 11.22  1998/05/29  19:31:18  Michiel
 * datestamp initially 1
 *
 * Revision 11.21  1998/05/27  20:16:13  Michiel
 * MODE_DATESTAMP added
 *
 * Revision 11.20  1996/03/07  10:09:48  Michiel
 * format bugs fixed
 *
 * Revision 11.19  1995/12/28  13:47:48  Michiel
 * rext->afsversion bugfix
 * small changes
 *
 * Revision 11.18  1995/11/15  15:47:45  Michiel
 * Creation of rootblock extension added (MakeRBlkExtension)
 *
 * Revision 11.17  1995/10/20  10:12:08  Michiel
 * Anode reserved area adaptions (16.3)
 *
 * Revision 11.16  1995/10/03  09:59:05  Michiel
 * MakeDeldir --> g->dirty
 *
 * Revision 11.15  1995/08/21  04:24:13  Michiel
 * better checks for out of memory
 *
 * Revision 11.14  1995/08/04  04:13:52  Michiel
 * deldirblock protection now is DELENTRY_PROT
 * CUTDOWN/AFSLITE protection: limited number of reserved blocks
 *
 * Revision 11.13  1995/07/21  06:59:31  Michiel
 * DELDIR adaptions
 *
 * Revision 11.12  1995/07/11  17:29:31  Michiel
 * ErrorMsg () calls use messages.c variables now.
 *
 * Revision 11.11  1995/07/11  09:23:36  Michiel
 * DELDIR stuff
 *
 * Revision 11.10  1995/07/07  14:39:17  Michiel
 * AFSLITE stuff
 *
 * Revision 11.9  1995/06/20  11:56:58  Michiel
 * Error induced softprotect uit
 *
 * Revision 11.8  1995/06/16  10:02:42  Michiel
 * using Allec & FreeBufMem
 *
 * Revision 11.7  1995/06/15  18:56:53  Michiel
 * pooled mem
 *
 * Revision 11.6  1995/05/20  12:12:12  Michiel
 * Updated messages to reflect Ami-FileLock
 * CUTDOWN version
 * protection update
 *
 * Revision 11.5  1995/04/13  13:18:06  Michiel
 * Extra options added to rootblock
 *
 * Revision 11.4  1995/02/15  16:43:39  Michiel
 * Release version
 * Using new headers (struct.h & blocks.h)
 *
 * Revision 11.3  1995/02/13  03:38:14  Michiel
 * Added 10 reserved blocks.
 *
 * Revision 11.2  1995/01/18  04:29:34  Michiel
 * Bugfixes. Now ready for beta release.
 *
 * Revision 11.1  1995/01/08  16:20:16  Michiel
 * New diskformat. Compiled.
 *
 * Revision 10.2  1994/11/15  17:52:30  Michiel
 * __USE_SYSBASE moved..
 *
 * Revision 10.1  1994/10/24  11:16:28  Michiel
 * first RCS revision
 * */

/*
 * General includes
 */

#define __USE_SYSBASE

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/devices.h>
#include <exec/io.h>
#include <dos/filehandler.h>
#include <intuition/intuition.h>
#include <proto/intuition.h>
#include "debug.h"
#include <math.h>
#include <string.h>

/*
 * Own includes
 */
#include "blocks.h"
#include "struct.h"
#include "format_protos.h"
#include "disk_protos.h"
#include "directory_protos.h"
#include "allocation_protos.h"
#include "volume_protos.h"
#include "anodes_protos.h"
#include "init_protos.h"
#include "update_protos.h"
#include "lru_protos.h"
#include "versionhistory.doc"

#include "kswrapper.h"

/*
 * Contents
 */
static void ShowVersion (globaldata *g);
static ULONG MakeBootBlock(BOOL write, globaldata *g);
static rootblock_t *MakeRootBlock (DSTR diskname, ULONG reservedkib, SIPTR *error, globaldata *g);
static BOOL MakeBitmap (globaldata *g);
static BOOL MakeRootDir (SIPTR *error, globaldata *g);
static ULONG CalcNumReserved (globaldata *g, ULONG resblocksize);
static ULONG MinNumReserved (ULONG numblocks, ULONG resblocksize);
static void MakeReservedBitmap (struct rootblock **rbl, ULONG numreserved, globaldata *g);
static crootblockextension_t *MakeFormatRBlkExtension (struct rootblock *rbl, globaldata *g);

/**********************************************************************/
/*                               FORMAT                               */
/*                               FORMAT                               */
/*                               FORMAT                               */
/**********************************************************************/

/* reservedkib: size of the reserved area in KiB, 0 for the default;
 * requester: show the version requester
 */
BOOL FDSFormat (DSTR diskname, LONG disktype, SIPTR *error, ULONG reservedkib, BOOL requester, globaldata *g)
{
  struct rootblock *rootblock;
  struct volumedata *volume;
  struct crootblockextension *rext;
  ULONG err;
  UWORD i;

	ENTER("FDSFormat");

#if DELDIR
	g->deldirenabled = FALSE;
#endif

	/* remove error-induced soft protect */
	if (g->softprotect < 0) {
		*error = ERROR_DISK_WRITE_PROTECTED;
		return DOSFALSE;
	}

	if (!diskname || diskname[0] == 0 || diskname[0] >= DNSIZE - 1) {
		*error = ERROR_INVALID_COMPONENT_NAME;
		return DOSFALSE;
	}

	if (g->softprotect && g->protectkey == ~0)
		g->softprotect = g->protectkey = 0;

	/* update dos envec and geom */
	GetDriveGeometry (g);

	ULONG *env = (ULONG*)g->dosenvec;

	// logical blocksize = size_block * sectors per block
	ULONG cbs = (env[DE_SIZEBLOCK] << 2) * env[DE_SECSPERBLK];

	if (requester)
		ShowVersion (g);

	/* issue 00118: disk cannot exceed MAX_DISK_SIZE */
	if (g->geom->dg_TotalSectors > MAXDISKSIZE) {
		*error = ERROR_OBJECT_TOO_LARGE;
		return DOSFALSE;
	}

	// Only 512, 1024, 2048 and 4096 block sizes are supported.
	// Last two require new large partition mode.
	// Both sector size and logical block size must be powers of two.
	if (g->geom->dg_SectorSize < 512 || g->geom->dg_SectorSize > 4096 || cbs > 4096 ||
		(g->geom->dg_SectorSize & (g->geom->dg_SectorSize - 1)) ||
		(cbs & (cbs - 1))) {
		*error = ERROR_BAD_NUMBER;
		return DOSFALSE;
	}
	
	// block size might have changed
	// (formatting old pfs3 partition that ignored DE_SECSPERBLK)
	// reallocate data cache. Only done after the checks above, so a
	// rejected format leaves the geometry of the previous volume intact.
	if (!SwitchBlockSize (cbs, g->blocksize, g)) {
		*error = ERROR_NO_FREE_STORE;
		return DOSFALSE;	
	}

	// partition without any usable block (invalid DosEnvec)
	if (g->lastblock < g->firstblock) {
		*error = ERROR_BAD_NUMBER;
		return DOSFALSE;
	}

	// only detect the access mode here: the boot block is written
	// below, after everything that can fail has succeeded
	err = MakeBootBlock (FALSE, g);
	if (err != 0) {
		*error = err;
 		return DOSFALSE;
	}

	if (!(rootblock = MakeRootBlock (diskname, reservedkib, error, g)))
		return DOSFALSE;

	/*  make volumedata BEFORE rext ! (bug 00135) */
	g->currentvolume = volume = MakeVolumeData (rootblock, g);

	/* add extension */
	if (!(rext = MakeFormatRBlkExtension (rootblock, g))) {
		*error = ERROR_NO_FREE_STORE;
		goto failure;
	}

	volume->rblkextension = rext;
	rootblock->options |= MODE_EXTENSION;
	InitModules (volume, TRUE, g);
	if (volume->metadata_error) {
		*error = PFS_ERROR_INCONSISTENT;
		goto failure;
	}

	if (!MakeBitmap (g)) {
		*error = ERROR_DISK_FULL;
		goto failure;
	}
	
	/* Anode zero is valid during initial reservation, but is also the
	 * allocation failure sentinel. Verify every expected number in sequence.
	 */
	for (UWORD expected = 0; expected < ANODE_ROOTDIR; expected++) {
		i = AllocAnode (0, g);
		if (i != expected) {
			*error = ERROR_DISK_FULL;
			goto failure;
		}
	}

	if (!MakeRootDir (error, g))
		goto failure;

#if DELDIR
	/* add deldir */
	if ((err = SetDeldir(2, g)) != 0) {
		*error = err;
		goto failure;
	}
	rootblock->options |= MODE_DELDIR | MODE_SUPERDELDIR;
	g->dirty = TRUE;
#endif

	if ((err = MakeBootBlock (TRUE, g)) != 0) {
		*error = err;
		goto failure;
	}

	if (!UpdateDisk (g)) {
		*error = PFS_ERROR_INCONSISTENT;
		goto failure;
	}
	FreeVolumeResources (volume, g);
	g->currentvolume = NULL;
	g->rootblock = NULL;

	return DOSTRUE;

failure:
	FreeVolumeResources (volume, g);
	g->currentvolume = NULL;
	g->rootblock = NULL;
	g->dirty = FALSE;
#if DELDIR
	g->deldirenabled = FALSE;
#endif
	return DOSFALSE;
}


/*
 * Protection and cutdown check
 */
static void ShowVersion (globaldata *g)
{
  /* data needed for requester */
  static const struct EasyStruct req =
  {
	sizeof(struct EasyStruct),
	0,
	"Professional File System 3 V" RELEASE,
	(STRPTR)FORMAT_MESSAGE,
	"OK"
  };

  ULONG iflags = IDCMP_INACTIVEWINDOW | IDCMP_MOUSEBUTTONS | IDCMP_INTUITICKS;
  ULONG regnr = 0;
  struct Window	*window;
  ULONG rec_idcmp, retval, tick;

#ifdef KSWRAPPER
	if (!g->v37DOS)
		return;
#endif

	/*
	 * Show  copyright message
	 */
	tick = 0;
	window = BuildEasyRequestArgs (NULL, &req, iflags, &regnr);
	while ( (retval = SysReqHandler (window, &rec_idcmp, TRUE )) != 0 )
	{
		if (retval == -1)
		{
			if (rec_idcmp & IDCMP_INTUITICKS)
			{
				tick++;
				rec_idcmp = 0;
				if (tick == 60)
					break;
			}
			else
			{
				break;
			}
		}
	}
	FreeSysRequest (window);
}



/*
 * write == FALSE: only detect the access mode (reads only).
 * write == TRUE: creates & writes the two bootblocks
 */
static ULONG MakeBootBlock (BOOL write, globaldata *g)
{
  struct bootblock *bbl;
  ULONG error = 0;

	if (!(bbl = AllocBufmem (2 * BLOCKSIZE, g)))
		return ERROR_NO_FREE_STORE;

	if (write) {
		memset (bbl, 0, 2*BLOCKSIZE);
		bbl->disktype = ID_PFS_DISK;
		error = RawWrite ((UBYTE *)bbl, 2, BOOTBLOCK1, g);
	}
#if ACCESS_DETECT
	else if (!detectaccessmode((UBYTE*)bbl, g))
		error = ERROR_OBJECT_TOO_LARGE;
#endif
	FreeBufmem (bbl, g);
	return error;
}

/*
 * creates rootblock (does not write)
 * including reserved bitmap
 * (will be written by Update and freed by FreeVolumeRes.)
 */
static rootblock_t *MakeRootBlock (DSTR diskname, ULONG reservedkib, SIPTR *error, globaldata *g)
{
	struct rootblock *rbl;
	struct DateStamp time;
	ULONG numreserved;
	ULONG rescluster;
	ULONG resblocksize;
	ULONG numblocks;
	ULONG reserved;
	ULONG options = 0, disktype = ID_PFS_DISK;
	ULONG *env = (ULONG*)g->dosenvec;

	g->supermode = 0;

	// determine reserved blocksize and logical blocksize
	resblocksize = 1024;
	if (g->geom->dg_TotalSectors > MAXSMALLDISK)
	{
		options |= MODE_SUPERINDEX;
		g->supermode = 1;
		if (g->geom->dg_TotalSectors > MAXDISKSIZE1K) {
			resblocksize = 2048;
			if (g->geom->dg_TotalSectors > MAXDISKSIZE2K) {
				resblocksize = 4096;
			}
		}
	}

	// resblocksize is always at least same as logical block size
	if (resblocksize < g->blocksize_phys) {
		resblocksize = g->blocksize_phys;
	}
	if (g->blocksize > resblocksize) {
		resblocksize = g->blocksize;
	}

	// resblock size > 1024 or logical block > 512: new format type
	if (resblocksize > 1024 || g->blocklogshift) {
		disktype = ID_PFS2_DISK;
	}
#if LARGE_FILE_SIZE > 1
	// file sizes above 4G: new format type
	disktype = ID_PFS2_DISK;
	options |= MODE_LARGEFILE;
#endif
	// max supported resblock size is 4096
	if (resblocksize > 4096) {
		resblocksize = 4096;
	}

	rescluster = resblocksize >> BLOCKSHIFT;
	numblocks = g->lastblock - g->firstblock + 1;
	numreserved = CalcNumReserved (g, resblocksize);
	/* the size asked for, never below the minimum: the format takes the
	 * bitmap from the reserved area */
	if (reservedkib) {
		ULONG n = resblocksize / 1024;
		ULONG asked = reservedkib / n + (reservedkib % n != 0);
		ULONG min = MinNumReserved (numblocks, resblocksize);

		if (asked > MAXNUMRESERVED) {
			*error = ERROR_BAD_NUMBER;
			return NULL;
		}
		asked = (asked + 31) & ~31;
		numreserved = asked > min ? asked : min;
	}

	/* The reserved area (it starts at the rootblock) must leave room for
	 * data blocks, otherwise the free block counters below underflow.
	 * Partitions this small are not usable anyway.
	 */
	reserved = rescluster*numreserved + ROOTBLOCK;
	if (numblocks < 128 || numblocks <= reserved) {
		*error = ERROR_DISK_FULL;
		return NULL;
	}

	if (!(rbl = AllocBufmem (BLOCKSIZE, g))) {
		*error = ERROR_NO_FREE_STORE;
		return NULL;
	}

	memset (rbl, 0, BLOCKSIZE);
	DateStamp (&time);

	rbl->disktype = disktype;
#ifdef SIZEFIELD
	rbl->options = MODE_HARDDISK | MODE_SPLITTED_ANODES | MODE_DIR_EXTENSION |
				   MODE_SIZEFIELD | MODE_DATESTAMP | MODE_EXTROVING |
				   MODE_LONGFN;
	rbl->disksize = g->geom->dg_TotalSectors;
#else
	rbl->options = MODE_HARDDISK | MODE_SPLITTED_ANODES | MODE_DIR_EXTENSION |
				   MODE_DATESTAMP | MODE_EXTROVING | MODE_LONGFN;
#endif
	rbl->options |= options;

	// Store geometry if partition only drive or new format type
	if (env[DE_LOWCYL] == 0 || disktype != ID_PFS_DISK) {
		rbl->options |= MODE_STORED_GEOM;
	}

	if (!InitLRU(g, resblocksize)) {
		FreeBufmem(rbl, g);
		*error = ERROR_NO_FREE_STORE;
		return NULL;
	}

	if (rbl->disktype != ID_PFS_DISK) {
		g->supermode = 1;
		rbl->options |= MODE_SUPERINDEX;
#if WARN_EXPERIMENTAL
		// show experimental warning if new format
		ULONG args[7];
		args[0] = g->blocksize_phys;
		args[1] = BLOCKSIZE;
		args[2] = resblocksize;
		args[3] = g->firstblocknative;
		args[4] = g->firstblock;
		args[5] = g->lastblocknative;
		args[6] = g->lastblock;
		NormalErrorMsg(AFS_WARNING_EXPERIMENTAL_DISK, args, 1);
#endif
	}

	rbl->reserved_blksize = resblocksize;

	rbl->datestamp = 1;
	rbl->creationday = (UWORD)time.ds_Days;
	rbl->creationminute = (UWORD)time.ds_Minute;
	rbl->creationtick = (UWORD)time.ds_Tick;
	rbl->protection	= 0xf0;
	rbl->firstreserved = ROOTBLOCK;
	rbl->lastreserved = reserved - 1;
	rbl->reserved_free = numreserved;
	/* usable blocks = lastblock - firstblock + 1 (NOT
	 * dg_TotalSectors >> blocklogshift, which counts one block too many
	 * when the partition start is not aligned to the logical block
	 * size; the bitmap would then contain a phantom block past the end
	 * of the partition)
	 */
	rbl->blocksfree = numblocks - reserved;
	rbl->alwaysfree = rbl->blocksfree/20;
	// rbl->roving_ptr = 0;

	memcpy(rbl->diskname, diskname, min(*diskname+1, DNSIZE));
	MakeReservedBitmap(&rbl, numreserved, g);	// sets reserved_free & rblkcluster too

	return rbl;
}

/* Create rootblockextension. Needed for AFS 2.3 options.
 */
BOOL MakeRBlkExtension (globaldata *g)
{
  struct volumedata *volume = g->currentvolume;
  ULONG blocknr;

	if (!(blocknr = AllocReservedBlock (g)))
		return FALSE;

	volume->rootblk->extension = blocknr;
	if (!(volume->rblkextension = MakeFormatRBlkExtension(volume->rootblk, g))) {
		FreeReservedBlock (blocknr, g);
		return FALSE;
	}
	/* the lost extension held the epoch: no index written so far is valid,
	 * one written after the mount advanced the datestamp is */
	if (volume->rootblk->options & MODE_INDEXING)
		volume->rblkextension->blk.index_epoch = volume->rootblk->datestamp + 1;

	volume->rootblk->options |= MODE_EXTENSION;
	volume->rootblockchangeflag = TRUE;
	return TRUE;
}

static crootblockextension_t *MakeFormatRBlkExtension (struct rootblock *rbl, globaldata *g)
{
  crootblockextension_t *rext;

	if (!(rext = AllocBufmem (sizeof(struct cachedblock) + rbl->reserved_blksize, g)))
		return FALSE;

	memset (rext, 0, sizeof(struct cachedblock) + rbl->reserved_blksize);

	rext->volume				= g->currentvolume;
	rext->blocknr				= rbl->extension;
	// rext->oldblocknr			= 0;
	rext->changeflag			= TRUE;
	rext->blk.id 		  		= EXTENSIONID;
	// rext->blk.ext_options 	= 0;
	rext->blk.pfs2version       = (VERNUM<<16) + REVNUM;
	rext->blk.root_date[0]      = rbl->creationday;
	rext->blk.root_date[1]      = rbl->creationminute;
	rext->blk.root_date[2]      = rbl->creationtick;
	rext->blk.dd_protection     = DELENTRY_PROT;
	rext->blk.dd_creationday    = rbl->creationday;
	rext->blk.dd_creationminute = rbl->creationminute;
	rext->blk.dd_creationtick   = rbl->creationtick;
	// rext->blk.volume_date[0] = 0;	/* volume date, initially 0: see gurubook */
	// rext->blk.volume_date[1] = 0;
	// rext->blk.volume_date[2] = 0;
	// rext->blk.tobedone currently zero 
	// rext->reserved_roving initially zero
	rext->blk.fnsize			= 32;

	// Store geometry
	ULONG *env = (ULONG*)g->dosenvec;
	int size = env[0] > 16 ? 16 : env[0];
	rext->blk.dosenvec[0] = size;
	memcpy(&rext->blk.dosenvec[1], &env[1], size * sizeof(ULONG));

	g->dirty = TRUE;
	return rext;
}

static BOOL MakeBitmap (globaldata *g)
{
  ULONG i;

	/* use no_bmb as calculated by InitAllocation */
	for (i=0;i<alloc_data.no_bmb;i++)
		if (!NewBitmapBlock (i,g))
			return FALSE;
	return TRUE;
}

static BOOL MakeRootDir (SIPTR *error, globaldata *g)
{
  ULONG blocknr, anodenr;

	if (!(blocknr = AllocReservedBlock (g))) {
		*error = ERROR_DISK_FULL;
		return FALSE;
	}
	anodenr = AllocAnode (0, g);
	if (anodenr != ANODE_ROOTDIR) {
		FreeReservedBlock (blocknr, g);
		*error = ERROR_DISK_FULL;
		return FALSE;
	}
	if (!MakeDirBlock (blocknr, anodenr, anodenr, 0, g)) {
		FreeAnode (anodenr, g);
		FreeReservedBlock (blocknr, g);
		*error = ERROR_NO_FREE_STORE;
		return FALSE;
	}
	return TRUE;
}

// returns number of reserved blocks needed
// TODO: this method is 2T limited
static ULONG CalcNumReserved (globaldata *g, ULONG resblocksize)
{
	ULONG temp, taken;

	temp = g->geom->dg_TotalSectors;
	taken = 32;
	for (ULONG i = 2048; i && i / 2 < temp; i <<= 1) {
		UWORD m = 14;
		if (i >= 512 * 2048) {
			m = 10;
		}
		taken += taken * m / 16;
	}
	taken /= resblocksize / 1024;
	taken = min(MAXNUMRESERVED, taken - 1);
	taken = (taken + 31) & ~0x1f;		/* multiple of 32 */
	return taken;
}

/* the smallest reserved area for numblocks blocks, a multiple of 32: the
 * bitmap and its index blocks twice, as a commit writes every changed block
 * to a free one, the rootblock cluster with the reserved bitmap, the blocks
 * the format makes (extension, anode, index and super index block, root
 * directory, two deldir blocks) and RESERVED_BUFFER
 */
static ULONG MinNumReserved (ULONG numblocks, ULONG resblocksize)
{
	ULONG perblock = resblocksize / 4 - 3;	/* longs of a bitmap block, entries of an index block */
	ULONG bitmap = ((numblocks >> 5) + 1 + perblock - 1) / perblock;
	ULONG index = (bitmap + perblock - 1) / perblock;
	ULONG min = 2 * (bitmap + index) + 7 + RESERVED_BUFFER;
	ULONG longs, kib;

	/* the rootblock cluster as MakeReservedBitmap sizes it, for an area
	 * of up to min + 32 + the cluster itself */
	longs = (min + 32 + 64) / 32;
	kib = 1 + (longs > 125 ? (longs - 125 + 255) / 256 : 0);
	min += (kib * 1024 + resblocksize - 1) / resblocksize;
	return (min + 31) & ~31;
}

/* makes reserved bitmap and allocates rootblockextension */
static void MakeReservedBitmap (struct rootblock **rbl, ULONG numreserved, globaldata *g)
{
  struct bitmapblock *bmb;
  struct rootblock *newrootblock;
  ULONG *bitmap, numblocks, i, last, cluster, rescluster;
  ULONG resblksize = (*rbl)->reserved_blksize;

	/* calculate number of 1024 byte blocks */
	numblocks = 1;
	for(i=125; i<numreserved/32; i+=256)
		numblocks++;

	// convert to number of reserved blocks and allocate
	numblocks = (1024*numblocks +  resblksize - 1) / resblksize;
	(*rbl)->reserved_free -= numblocks;

	// convert to number of sectors
	rescluster = resblksize >> BLOCKSHIFT;
	cluster = (*rbl)->rblkcluster = rescluster * numblocks;

	/* reallocate rootblock */
	newrootblock = AllocBufmemR(cluster << BLOCKSHIFT, g);
	memset (newrootblock, 0, cluster << BLOCKSHIFT);
	memcpy (newrootblock, *rbl, BLOCKSIZE);
	FreeBufmem(*rbl, g);
	*rbl = newrootblock;
	bmb = (bitmapblock_t *)(*rbl+1);		/* bitmap directly behind rootblock */

	/* init bitmapblock header */
	bmb->id = BMBLKID;
	bmb->seqnr = 0;

	/* fill bitmap */
	bitmap = bmb->bitmap;
	for (i = 0; i<numreserved/32; i++)
		*bitmap++ = ~0;

	/* the last border. Only written when a partial word exists:
	 * numreserved is always a multiple of 32, and the unconditional
	 * write went one ULONG past the allocation when the bitmap exactly
	 * filled the rootblock cluster.
	 */
	if (numreserved % 32)
	{
		last = 0;
		for (i=0; i < numreserved%32; i++)
			last |= 0x80000000>>i;
		*bitmap = last;
	}

	/* allocate taken blocks + rootblock extension (de + 1)
	 * The reserved area starts with the rootblock.
	 * Convert numblocks from 1K blocks to actual reserved area blocks
	 * */
	for (i=0; i < numblocks + 1; i++)
		bmb->bitmap[i/32] ^= 0x80000000>>(i%32);

	/* rootblock extension position */
	(*rbl)->extension = (*rbl)->firstreserved + cluster;
	(*rbl)->reserved_free--;
}
