/* LIVE @src directory.c @func SetDeldir
 *
 * Lifts the checkout's real SetDeldir, the handler side of setdeldir. Its
 * UpdateDisk commits pending changes first and is FALSE both when a commit
 * fails and when there is nothing to commit.
 *  - The size of a clean volume changes although UpdateDisk is FALSE.
 *  - The rootblock gets the options for a deldir in the same commit: without
 *    them the next mount takes no notice of it, and pfsdoctor removes it.
 *  - The size of a dirty volume changes after the commit.
 *  - A failed commit gives PFS_ERROR_INCONSISTENT and the size stays.
 *  - A size out of range (-1, 33) gives ERROR_BAD_NUMBER.
 *  - A volume without an extension, or with a damaged size in it, gives
 *    PFS_ERROR_INCONSISTENT.
 *  - A lock on the deldir or on a deleted file gives ERROR_OBJECT_IN_USE.
 *  - A smaller size puts the dropped blocks on the reserved free list and
 *    frees their deleted files, in this order: freeing can commit, and after a
 *    power cut a block that is still there would free the anodes of new files.
 *    Freeing reads other blocks, so the deldir block is locked in the cache.
 *    A block that is no deldir block is dropped, but not freed: it can belong to
 *    something else.
 *  - Without room for a new block it gives ERROR_DISK_FULL and keeps the
 *    blocks added so far. It leaves the free reserved blocks that the update
 *    behind it needs, but tries the first block always: without that an old
 *    volume is not mounted.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

#define PFS_ERROR_INCONSISTENT 213	/* ERROR_DISK_NOT_VALIDATED, as in struct.h */
#define MAXDELDIR_BLOCKS 32
#define RESFREE_THRESHOLD 20

struct minnode { struct minnode *mln_Succ, *mln_Pred; };
struct minlist { void *mlh_Head; };
#define HeadOf(list) ((void *)((list)->mlh_Head))

union objectinfo { struct { int special; } deldir; };
#define SPECIAL_DELDIR 1
#define SPECIAL_DELFILE 2
#define IsDelDir(oi) ((oi).deldir.special==SPECIAL_DELDIR)
#define IsDelFile(oi) ((oi).deldir.special==SPECIAL_DELFILE)
typedef struct listentry { struct listentry *next; union objectinfo info; } listentry_t;

struct cdeldirblock {
	struct cdeldirblock *next;
	ULONG used;
	struct minnode lru;
	struct { struct deldirentry entries[DELENTRIES_PER_BLOCK]; } blk;
};
#define LRU_CHAIN(b) (&(b)->lru)
#define LOCK(blk) ((blk)->used = g->locknr)
struct crootblockextension {
	struct { UWORD deldirsize; ULONG deldirroving; ULONG deldir[MAXDELDIR_BLOCKS]; } blk;
};
struct volumedata {
	struct crootblockextension *rblkextension;
	struct minlist fileentries, deldirblks;
};
typedef struct globaldata {
	struct volumedata *currentvolume;
	struct rootblock *rootblock;
	BOOL dirty, deldirenabled;
	ULONG locknr;
	struct { struct minlist LRUpool; } glob_lrudata;
} globaldata;

struct cachedblock;
static struct crootblockextension rext;
static struct volumedata vol;
static globaldata gd;
static listentry_t locks[2], fe_tail;
static struct cdeldirblock dd_tail, ddblks[MAXDELDIR_BLOCKS];
static int update_fails, updates, freed_chains, unlocked, named, restobefreed, room;

static struct rootblock root;
static ULONG committed;		/* its options at the last commit */

/* FALSE when nothing is dirty, as the handler's; a failed commit keeps dirty */
static BOOL UpdateDisk(globaldata *g)
{
	updates++;
	if (!g->dirty || update_fails)
		return FALSE;
	committed = root.options;
	g->dirty = FALSE;
	return TRUE;
}
static int badblock = -1;	/* no deldir block where the extension says */
static struct cdeldirblock *GetDeldirBlock(UWORD nr, globaldata *g) { (void)g; return nr == badblock ? NULL : &ddblks[nr]; }
/* setup() gives the entry of block n the anode 500 + n */
static BOOL FreeAnodesInChain(ULONG anodenr, globaldata *g)
{
	ULONG nr = anodenr - 500;

	freed_chains++;
	unlocked += ddblks[nr].used != g->locknr;
	/* a commit in here must not have the entry any more: AllocDeldirSlot clears it, SetDeldir drops its block */
	named += !g->dirty || (ddblks[nr].blk.entries[0].anodenr &&
		(rext.blk.deldirsize != nr || rext.blk.deldir[nr] || rext.blk.deldirroving));
	return TRUE;
}
static ULONG openfile;		/* its anode, ~0 for every file */
static BOOL ScanLockList(listentry_t *list, ULONG anodenr) { (void)list; return openfile == anodenr || openfile == ~0u; }
static void FlushBlock(void *b, globaldata *g) { (void)b; (void)g; }
static void MinRemove(struct minnode *n) { (void)n; }
static void MinAddHead(struct minlist *l, struct minnode *n) { (void)l; (void)n; }
static void ResToBeFreed(ULONG blocknr, globaldata *g) { (void)blocknr; (void)g; restobefreed++; }
static void MakeBlockDirty(void *b, globaldata *g) { (void)b; g->dirty = TRUE; }
static BOOL NewDeldirBlock(UWORD seqnr, globaldata *g)
{
	(void)g;
	if (!room)
		return FALSE;
	room--; root.reserved_free--;
	rext.blk.deldir[seqnr] = 100 + seqnr;
	return TRUE;
}

#define DB(x)
#include "gen/SetDeldir.c"


static void setup(int size, int dirty)
{
	int i;
	memset(&rext, 0, sizeof(rext));
	memset(ddblks, 0, sizeof(ddblks));
	rext.blk.deldirsize = size;
	for (i = 0; i < size; i++)
	{
		rext.blk.deldir[i] = 100 + i;
		ddblks[i].blk.entries[0].anodenr = 500 + i;
	}
	vol.rblkextension = &rext;
	fe_tail.next = NULL;
	vol.fileentries.mlh_Head = &fe_tail;
	dd_tail.next = NULL;
	vol.deldirblks.mlh_Head = &dd_tail;
	gd.currentvolume = &vol;
	gd.rootblock = &root;
	root.options = committed = MODE_HARDDISK;
	gd.dirty = dirty;
	gd.deldirenabled = size > 0;
	gd.locknr = 7;
	update_fails = updates = freed_chains = unlocked = named = restobefreed = 0;
	room = MAXDELDIR_BLOCKS;
	root.reserved_free = 1000;
}

int main(void)
{
	ULONG err;

	setup(2, 0);
	err = SetDeldir(8, &gd);
	CHECK(err == 0, "clean volume: no error");
	CHECK(rext.blk.deldirsize == 8 && gd.deldirenabled, "clean volume: 8 blocks");
	CHECK(committed == (MODE_HARDDISK | MODE_DELDIR | MODE_SUPERDELDIR), "a volume without the options for a deldir gets them with it: %#x", committed);

	setup(2, 1);
	err = SetDeldir(8, &gd);
	CHECK(err == 0 && rext.blk.deldirsize == 8, "dirty volume: committed, 8 blocks");

	setup(2, 1);
	update_fails = 1;
	err = SetDeldir(8, &gd);
	CHECK(err == PFS_ERROR_INCONSISTENT, "failed commit: PFS_ERROR_INCONSISTENT");
	CHECK(rext.blk.deldirsize == 2, "failed commit: size stays");

	setup(2, 0);
	CHECK(SetDeldir(-1, &gd) == ERROR_BAD_NUMBER, "-1: ERROR_BAD_NUMBER");
	CHECK(SetDeldir(33, &gd) == ERROR_BAD_NUMBER, "33: ERROR_BAD_NUMBER");
	CHECK(updates == 0 && rext.blk.deldirsize == 2, "out of range: nothing done");

	rext.blk.deldirsize = 33;
	CHECK(SetDeldir(2, &gd) == PFS_ERROR_INCONSISTENT && !restobefreed && rext.blk.deldirsize == 33, "damaged size: refused, nothing freed");
	vol.rblkextension = NULL;
	CHECK(SetDeldir(2, &gd) == PFS_ERROR_INCONSISTENT && updates == 0, "no extension: PFS_ERROR_INCONSISTENT");

	setup(2, 0);
	locks[0].info.deldir.special = 0;
	locks[0].next = &locks[1];
	locks[1].info.deldir.special = SPECIAL_DELDIR;
	locks[1].next = &fe_tail;
	vol.fileentries.mlh_Head = &locks[0];
	CHECK(SetDeldir(4, &gd) == ERROR_OBJECT_IN_USE, "lock on the deldir: ERROR_OBJECT_IN_USE");
	locks[1].info.deldir.special = SPECIAL_DELFILE;
	CHECK(SetDeldir(4, &gd) == ERROR_OBJECT_IN_USE, "lock on a deleted file: ERROR_OBJECT_IN_USE");
	CHECK(rext.blk.deldirsize == 2, "in use: size stays");

	setup(8, 0);
	rext.blk.deldirroving = 100;
	err = SetDeldir(2, &gd);
	CHECK(err == 0 && rext.blk.deldirsize == 2, "8 -> 2: 2 blocks");
	CHECK(freed_chains == 6, "8 -> 2: the files of the 6 dropped blocks freed");
	CHECK(!unlocked, "8 -> 2: %d deldir blocks not locked while their files are freed", unlocked);
	CHECK(restobefreed == 6 && !rext.blk.deldir[2] && !rext.blk.deldir[7], "8 -> 2: dropped blocks to be freed");
	CHECK(!named, "8 -> 2: %d deleted files freed while the volume still names them", named);

	setup(4, 0);
	badblock = 3;
	err = SetDeldir(2, &gd);
	badblock = -1;
	CHECK(err == 0 && rext.blk.deldirsize == 2 && !rext.blk.deldir[3] && restobefreed == 1 && freed_chains == 1, "no deldir block where one should be: dropped, not freed");

	setup(MAXDELDIR_BLOCKS, 0);
	err = SetDeldir(0, &gd);
	CHECK(err == 0 && rext.blk.deldirsize == 0 && freed_chains == 32 && !named, "32 -> 0: all 32 blocks dropped");

	setup(0, 0);
	err = SetDeldir(0, &gd);
	CHECK(err == 0 && rext.blk.deldirsize == 0 && !gd.deldirenabled, "0: off");

	setup(2, 0);
	room = 3;
	err = SetDeldir(8, &gd);
	CHECK(err == ERROR_DISK_FULL, "no room: ERROR_DISK_FULL");
	CHECK(rext.blk.deldirsize == 5, "no room: the 3 blocks added stay");

	setup(2, 0);
	root.reserved_free = 24;
	err = SetDeldir(8, &gd);
	CHECK(err == ERROR_DISK_FULL && rext.blk.deldirsize == 6 && root.reserved_free == 20, "24 reserved blocks free: 4 blocks added, %lu left for the update", (unsigned long)root.reserved_free);

	setup(0, 0);
	root.reserved_free = 5;
	CHECK(SetDeldir(1, &gd) == 0 && rext.blk.deldirsize == 1, "few free: the first block all the same");
	setup(0, 0);
	root.reserved_free = 5;
	CHECK(SetDeldir(2, &gd) == ERROR_DISK_FULL && rext.blk.deldirsize == 1, "few free: but no second one");

	if (fails) { printf("setdeldir_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: SetDeldir changes the size of a clean and a dirty volume, refuses a failed commit, a bad size and a deldir in use\n");
	return 0;
}
