/* $Id: lru.c 10.21 1999/05/14 11:31:34 Michiel Exp Michiel $ */
/* $Log: lru.c $
 * Revision 10.21  1999/05/14  11:31:34  Michiel
 * Long filename support implemented; bugfixes
 *
 * Revision 10.20  1998/09/27  11:26:37  Michiel
 * ErrorMsg param
 *
 * Revision 10.19  1998/06/12  21:30:29  Michiel
 * Fixed bug 116: FreeResBlock
 *
 * Revision 10.18  1998/05/29  19:31:18  Michiel
 * fixed bug 108
 *
 * Revision 10.17  1997/03/03  22:04:04  Michiel
 * Release 16.21
 *
 * Revision 10.16  1995/11/15  15:52:10  Michiel
 * UpdateLE and UpdateLE_exa now call MakeLRU
 *
 * Revision 10.15  1995/11/07  15:00:58  Michiel
 * ResToBeFreed added
 * AllocLRU() changed for atomic update
 *
 * Revision 10.14  1995/10/04  14:05:41  Michiel
 * checking buffermemory against memorymask
 *
 * Revision 10.13  1995/09/01  11:22:53  Michiel
 * ErrorMsg adaption (see disk.c and volume.c)
 *
 * Revision 10.12  1995/07/28  07:58:58  Michiel
 * using SPECIAL_FLUSHED, needed for UpdateLE to recognize flushed
 * entries against deldirentries
 *
 * Revision 10.11  1995/07/21  06:53:54  Michiel
 * DELDIR adaptions
 *
 * Revision 10.10  1995/07/11  17:29:31  Michiel
 * ErrorMsg () calls use messages.c variables now.
 *
 * Revision 10.9  1995/06/23  17:27:53  Michiel
 * MIN_BUFFERS <= number of LRU buffers <= MAX_BUFFERS
 *
 * Revision 10.8  1995/02/28  18:35:32  Michiel
 * '12.6' bugfix in AllocLRU (direct write if dirty while updating)
 *
 * Revision 10.7  1995/02/15  16:43:39  Michiel
 * Release version
 * Using new headers (struct.h & blocks.h)
 *
 * Revision 10.6  1995/02/01  16:04:00  Michiel
 * UpdateLE_exa enforcer hit fixed
 *
 * Revision 10.5  1995/01/29  07:34:57  Michiel
 * Minbuffers now is a minimum, no longer an offset
 * ChechCache routine using hash table added.
 *
 * Revision 10.4  1995/01/18  04:29:34  Michiel
 * Bugfixes. Now ready for beta release.
 *
 * Revision 10.3  1994/11/15  17:48:34  Michiel
 * Flush block / UpdateReference bug fixed
 *
 * Revision 10.2  1994/10/27  11:32:46  Michiel
 * *** empty log message ***
 *
 * Revision 10.1  1994/10/24  11:16:28  Michiel
 * first RCS revision
 * */

#define __USE_SYSBASE

#include <exec/memory.h>
#include <exec/lists.h>
#include <dos/filehandler.h>
#include "debug.h"
#include <math.h>
#include <clib/alib_protos.h>

#include "blocks.h"
#include "struct.h"
#include "volume_protos.h"
#include "lru_protos.h"
#include "directory_protos.h"
#include "update_protos.h"
#include "disk_protos.h"
#include "allocation_protos.h"

#include "kswrapper.h"

/*
 * prototypes
 */

#define MIN_BUFFERS 10
#define MAX_BUFFERS 600
#define NEW_LRU_ENTRIES 5

/* Allocate LRU queue
*/
BOOL InitLRU (globaldata *g, UWORD reserved_blksize)
{
  int i;
  UBYTE resshift;

	ENTER("InitLRU");

	/* the hash key counts reserved blocks: a new key needs a new cache */
	for (resshift = 0; (1UL << (resshift + BLOCKSHIFT)) < reserved_blksize; resshift++)
		;
	if (g->glob_lrudata.LRUarray && g->glob_lrudata.reserved_blksize == reserved_blksize &&
		g->glob_lrudata.resshift == resshift)
		return TRUE;

	DeallocLRU(g);

	g->glob_lrudata.reserved_blksize = reserved_blksize;
	g->glob_lrudata.resshift = resshift;

	i = g->dosenvec->de_NumBuffers;

	/* If HDToolbox default of 30, use 150 when Fast RAM is available and
	 * 70 on Chip-RAM-only machines. At least MIN_BUFFERS are used
	 * (enforced by ResizeLRU), at most MAX_BUFFERS.
	 */
	if (i == 30)
		i = AvailMem(MEMF_FAST) ? 150 : 70;
	if (i > MAX_BUFFERS)
		i = MAX_BUFFERS;
	g->uip = FALSE;
	g->locknr = 1;

	/* If memory is short, mount with a smaller cache instead of failing.
	 * ResizeLRU clamps to MIN_BUFFERS.
	 */
	while (!ResizeLRU(g, i))
	{
		if (i <= MIN_BUFFERS)
			return FALSE;
		i /= 2;
	}
	return TRUE;
}

/* Pick a cache block that can be released: the least recently used one that
 * is not locked, written out first if dirty. The returned block is decoupled,
 * not cleared, and still linked in LRUqueue. Returns NULL if there is none.
 */
static void DecoupleBlock(struct cachedblock *block, globaldata *g);

static struct lru_cachedblock *EvictLRU(globaldata *g)
{
  struct lru_cachedblock *lrunode;
  ULONG error;

	for (lrunode = (struct lru_cachedblock *)g->glob_lrudata.LRUqueue.mlh_TailPred; lrunode->prev; lrunode = lrunode->prev)
	{
		/* skip locked blocks, and blocks AllocLRU handed out that are
		 * not linked into a volume list yet (FlushBlock would MinRemove
		 * them through NULL links)
		 */
		if (ISLOCKED(&lrunode->cblk) || !lrunode->cblk.next)
			continue;

		/* Its blocknr is still the committed location. */
		if (lrunode->cblk.changeflag == CBLK_DIRTY_PENDING)
			continue;

		if (lrunode->cblk.changeflag)
		{
			DB(Trace(1,"AllocLRU","ResToBeFreed %lx\n",&lrunode->cblk));
			UpdateDatestamp(&lrunode->cblk, g);
			error = RawWrite ((UBYTE *)&lrunode->cblk.data, RESCLUSTER, lrunode->cblk.blocknr, g);
			if (error) {
				ULONG args[2];
				args[0] = lrunode->cblk.blocknr;
				args[1] = error;
				ErrorMsg (AFS_ERROR_LRU_UPDATE_FAIL, args, g);
				/* The eviction write failed and this dirty block is
				 * the only copy of its contents (the parents already
				 * reference its new location). Do not discard it -
				 * keep it cached and try to evict another block.
				 */
				continue;
			}
			/* Queue the old (committed) location for freeing only
			 * after the new location has actually been written.
			 */
			ResToBeFreed(lrunode->cblk.oldblocknr, g);
			lrunode->cblk.oldblocknr = 0;
		}

		/* the caller clears it */
		DecoupleBlock(&lrunode->cblk, g);
		return lrunode;
	}
	return NULL;
}

/* Change the number of cache buffers in place, to MIN_BUFFERS..limit. Growing
 * adds buffers and shrinking releases unused ones, so cached blocks are kept
 * and the old and a new cache never have to exist at the same time. Growing
 * is all or nothing and returns 0 if it fails. Shrinking stops early if the
 * remaining buffers are locked; the resulting number of buffers is returned.
 */
static LONG SetLRUSize(globaldata *g, LONG requested, LONG limit)
{
	struct lru_cachedblock **array, *node;
	LONG count = g->glob_lrudata.poolsize, i;
	BOOL warned = FALSE;

	/* buffers may be freed: the anode blocks found lately are looked up again */
	memset(g->glob_anodedata.recent, 0, sizeof(g->glob_anodedata.recent));

	if (!g->glob_lrudata.reserved_blksize)
		return 0;

	if (requested < MIN_BUFFERS)
		requested = MIN_BUFFERS;
	else if (requested > limit)
		requested = limit;

	if (requested > count)
	{
		array = AllocVec(sizeof(*array) * requested, MEMF_CLEAR);
		if (!array)
			return 0;
		if (count)
			CopyMem(g->glob_lrudata.LRUarray, array, sizeof(*array) * count);
		for (i = count; i < requested; i++)
		{
			array[i] = AllocVec(sizeof(struct lru_cachedblock) +
				g->glob_lrudata.reserved_blksize,
				g->dosenvec->de_BufMemType | MEMF_CLEAR);
			if (!array[i])
			{
				while (i > count)
					FreeVec(array[--i]);
				FreeVec(array);
				return 0;
			}
		}
		FreeVec(g->glob_lrudata.LRUarray);
		g->glob_lrudata.LRUarray = array;
		for (i = count; i < requested; i++)
		{
			if (!warned && (((ULONG)array[i]) & ~g->dosenvec->de_Mask))
			{
				ErrorMsg(AFS_WARNING_MEMORY_MASK, NULL, g);
				warned = TRUE;
			}
			MinAddHead(&g->glob_lrudata.LRUpool, array[i]);
		}
		count = requested;
	}
	else
	{
		array = g->glob_lrudata.LRUarray;
		while (count > requested)
		{
			if (IsMinListEmpty(&g->glob_lrudata.LRUpool))
			{
				node = EvictLRU(g);
				if (!node)
					break;
			}
			else
				node = HeadOf(&g->glob_lrudata.LRUpool);
			MinRemove(node);
			for (i = 0; array[i] != node; i++);
			array[i] = array[--count];
			array[count] = NULL;
			FreeVec(node);
		}
	}
	g->dosenvec->de_NumBuffers = g->glob_lrudata.poolsize = count;
	return count;
}

/* The configured number of buffers, never above MAX_BUFFERS. */
LONG ResizeLRU(globaldata *g, LONG requested)
{
	return SetLRUSize(g, requested, MAX_BUFFERS);
}

void DeallocLRU(globaldata *g)
{
	int j;

	memset(g->glob_anodedata.recent, 0, sizeof(g->glob_anodedata.recent));
	if (g->glob_lrudata.LRUarray) {
		for(j = 0; j < g->glob_lrudata.poolsize; j++)
			if (g->glob_lrudata.LRUarray[j])
				FreeVec(g->glob_lrudata.LRUarray[j]);
		FreeVec(g->glob_lrudata.LRUarray);
	}
	g->glob_lrudata.LRUarray = NULL;
	g->glob_lrudata.poolsize = 0;
	NewList((struct List *)&g->glob_lrudata.LRUqueue);
	NewList((struct List *)&g->glob_lrudata.LRUpool);
}


/* Allocate a block from the LRU chain and make
** it current LRU. Its data is cleared unless fill,
** for a caller that reads all of it (AllocLRURead).
** Returns NULL if none available
*/
struct cachedblock *GetLRU (BOOL fill, globaldata *g)
{
  struct lru_cachedblock *lrunode;
  int retries = 0;
  LONG poolsize;

	ENTER("AllocLRU");

	if (g->glob_lrudata.LRUarray == NULL)
		return NULL;

	/* Use free block from pool or flush lru unused
	** block (there MUST be one!)
	*/
retry:
	if (IsMinListEmpty(&g->glob_lrudata.LRUpool))
	{
		lrunode = EvictLRU(g);
		if (lrunode)
		{
			if (fill)
				memset(&lrunode->cblk, 0, sizeof(struct cachedblock));
			else
				memset(&lrunode->cblk, 0, sizeof(struct cachedblock) + g->glob_lrudata.reserved_blksize);
			goto ready;
		}
	}
	else
	{
		lrunode = HeadOf(&g->glob_lrudata.LRUpool);
		goto ready;
	}

	/* Attempt to allocate new entries. MAX_BUFFERS limits the configured
	 * size only. A packet keeps every block it touches locked until it is
	 * done, and deleting a file above 4 GiB on a volume with 512 byte blocks
	 * needs more buffers than that. Only memory limits the growth.
	 */
	poolsize = g->glob_lrudata.poolsize;
	if (SetLRUSize(g, poolsize + NEW_LRU_ENTRIES, 0x7fffffff) <= poolsize) {
		/* No suitable block found -> we are in trouble */
		NormalErrorMsg (AFS_ERROR_OUT_OF_BUFFERS, NULL, 1);
		retries++;
		if (retries > 3)
			return NULL;
	}
	goto retry;

ready:
	MinRemove(lrunode);
	MinAddHead(&g->glob_lrudata.LRUqueue, lrunode);

	DB(Trace(1,"AllocLRU","Allocated block %lx\n", &lrunode->cblk));

	//  LOCK(&lrunode->cblk);
	return &lrunode->cblk;
}


/* Adds a block to the ReservedToBeFreedCache
 */
void ResToBeFreed(ULONG blocknr, globaldata *g)
{
	/* bug 00116, 13 June 1998 */
	if (blocknr)
	{
		/* check if cache has space left */
		if (alloc_data.rtbf_index < alloc_data.rtbf_size)
		{
			alloc_data.reservedtobefreed[alloc_data.rtbf_index++] = blocknr;
		}
		else
		{
			/* reallocate cache */
			ULONG newsize = alloc_data.rtbf_size ? alloc_data.rtbf_size * 2 : RTBF_CACHE_SIZE;
			ULONG *newbuffer = AllocMem(sizeof(*newbuffer) * newsize, MEMF_ANY);
			if (newbuffer)
			{
				if (alloc_data.reservedtobefreed)
				{
					CopyMem(alloc_data.reservedtobefreed, newbuffer, sizeof(*newbuffer) * alloc_data.rtbf_index);
					FreeMem(alloc_data.reservedtobefreed, sizeof(*newbuffer) * alloc_data.rtbf_size);
				}
				alloc_data.reservedtobefreed = newbuffer;
				alloc_data.rtbf_size = newsize;
				alloc_data.reservedtobefreed[alloc_data.rtbf_index++] = blocknr;
				return;
			}

			/* this should never happen */
			DB(Trace(10,"ResToBeFreed","reserved to be freed cache full\n"));
#ifdef BETAVERSION
			ErrorMsg (AFS_BETA_WARNING_1, NULL, g);
#endif
			/* Cache full and no memory to extend it. Leak the block
			 * (recoverable by a disk repair tool) rather than freeing
			 * it early: the committed rootblock may still reference
			 * it, and an early free would allow it to be reallocated
			 * and overwritten before the next update commits.
			 */
		}
	}
}


/* Tells the names of two objects apart. On a disk that was changed elsewhere a new object can
 * have the anode of a deleted one (FindEntriesAgain).
 */
ULONG NameSum (struct direntry *de)
{
  UBYTE *name = &de->startofname;
  ULONG i, sum = 0;

	for (i = 0; i < de->nlength; i++)
		sum = sum * 31 + name[i];
	return sum;
}

/* Makes a cached block ready for reuse:
** - Remove from queue
** - (dirblock) Decouple all references to the block
** NOTE: NOT REMOVED FROM LRU!
*/
static void DecoupleBlock (struct cachedblock *block, globaldata *g)
{
  lockentry_t *le;

	DB(Trace(10,"FlushBlock","Flushing block %lx\n", block->blocknr));

	/* remove block from blockqueue */
	MinRemove(block);

	/* decouple references */
	if (IsDirBlock(block))
	{
		/* check fileinfo references */
		for (le = (lockentry_t *)HeadOf(&block->volume->fileentries); le->le.next; le = (lockentry_t *)le->le.next)
		{
			/* only dirs and files have fileinfos that need to be updated,
			** but the volume * pointer of volumeinfos never points to
			** a cached block, so the type != ETF_VOLUME check is not
			** necessary. Just check the dirblockpointer
			*/
			if (le->le.info.file.dirblock == (struct cdirblock *)block)
			{
				le->le.dirblocknr = block->blocknr;
				le->le.dirblockoffset = (UBYTE *)le->le.info.file.direntry - (UBYTE *)block;
				le->le.diranodenr = ((struct cdirblock *)block)->blk.anodenr;
				le->le.namesum = NameSum (le->le.info.file.direntry);
#if DELDIR
				le->le.info.deldir.special = SPECIAL_FLUSHED;  /* flushed reference */
#else
				le->le.info.direntry = NULL;
#endif
				le->le.info.file.dirblock = NULL;
			}

			/* exnext references */
			if (le->le.type.flags.dir && le->nextentry.dirblock == (struct cdirblock *)block)
			{
				le->nextdirblocknr = block->blocknr;
				le->nextdirblockoffset = (UBYTE *)le->nextentry.direntry - (UBYTE *)block;
#if DELDIR
				le->nextentry.direntry = (struct direntry *)SPECIAL_FLUSHED;
#else
				le->nextentry.direntry = NULL;
#endif
				le->nextentry.dirblock = NULL;
			}
		}
	}

}

/* DecoupleBlock and wipe the memory */
void FlushBlock (struct cachedblock *block, globaldata *g)
{
	DecoupleBlock(block, g);
	memset(block, 0, sizeof(struct cachedblock) + g->glob_lrudata.reserved_blksize);
}

/* updates references of listentries to dirblock
*/
void UpdateReference (ULONG blocknr, struct cdirblock *blk, globaldata *g)
{
  lockentry_t *le;

	DB(Trace(1,"UpdateReference","block %lx\n", blocknr));

	for (le = (lockentry_t *)HeadOf(&blk->volume->fileentries); le->le.next; le = (lockentry_t *)le->le.next)
	{
		/* ignoring the fact that not all objectinfos are fileinfos, but the
		** 'volumeinfo.volume' and 'deldirinfo.deldir' fields never are NULL anyway, so ...
		** maybe better to check for SPECIAL_FLUSHED
		*/
		if (le->le.info.file.dirblock == NULL && le->le.dirblocknr == blocknr)
		{
			le->le.info.file.dirblock = blk;
			le->le.info.file.direntry = (struct direntry *)((UBYTE *)blk + le->le.dirblockoffset);
			le->le.dirblocknr =
			le->le.dirblockoffset = 0;
		}

		/* exnext references */
		if (le->le.type.flags.dir && le->nextdirblocknr == blocknr)
		{
			le->nextentry.dirblock = blk;
			le->nextentry.direntry = (struct direntry *)((UBYTE *)blk + le->nextdirblockoffset);
			le->nextdirblocknr =
			le->nextdirblockoffset = 0;
		}
	}
}

/* Updates objectinfo of a listentry (if necessary)
 * This function only reloads the flushed directory block referred to. The
 * load directory block routine will actually restore the reference.
 */
void UpdateLE (listentry_t *le, globaldata *g)
{
	//DB(Trace(1,"UpdateLE","Listentry %lx\n", le));

	if (!le || le->volume != g->currentvolume)
		return;

	/* don't update volumeentries or deldirs!! */
#if DELDIR
	if (le->info.deldir.special <= SPECIAL_DELFILE)
#else
	if (IsVolumeEntry(le))
#endif
		return;

	if (le->dirblocknr && !LoadDirBlock(le->dirblocknr, g))
		return;
	if (!le->info.file.dirblock)
		return;

	MakeLRU (le->info.file.dirblock);
	LOCK(le->info.file.dirblock);
}

void UpdateLE_exa (lockentry_t *le, globaldata *g)
{
	//DB(Trace(1,"UpdateLE_exa","LE %lx\n", le));

	if (!le || le->le.volume != g->currentvolume)
		return;

	if (le->le.type.flags.dir)
	{
#if DELDIR
		if (IsDelDir(le->le.info))
			return;
#endif

		if (le->nextdirblocknr)
			LoadDirBlock (le->nextdirblocknr, g);

		if (le->nextentry.dirblock)
		{
			MakeLRU (le->nextentry.dirblock);
			LOCK(le->nextentry.dirblock);
		}
	}
}

/*
 * Cache check ..
 * The 'mask' is used as a fast modulo operator for the hash table size.
 */

struct cachedblock *CheckCache (struct MinList *list, UWORD mask, ULONG blocknr, globaldata *g)
{
  struct cachedblock *block;

	for (block = HeadOf(&list[HASHKEY(blocknr)&mask]); block->next; block=block->next)
	{
		if (block->blocknr == blocknr)
		{
			MakeLRU(block);
			return block;
		}
	}

	return NULL;
}
