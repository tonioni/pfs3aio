/* LIVE @src volume.c @func FindEntriesAgain @src lru.c @func NameSum @func DecoupleBlock @func FlushBlock @func UpdateReference
 *
 * A volume comes back that was written to elsewhere (another machine, a repair)
 * while locks and files were open on it. Every entry is found again by the number
 * of its anode in its directory, wherever it is by now, when it still has its name: the
 * object can have been deleted, and a new one have the anode, which must not be written
 * to or deleted through this lock. The name is kept as a sum when the block with the
 * entry leaves the cache. An open file also needs the blocks it had: its writes would
 * go to another file. One of .DELDIR has its anodes also when others got its blocks: it
 * would read their data. A block that is loaded for one entry can have the number of
 * the one another entry was in: that must not take it back to its old place, where
 * something else can be now. What is gone gives an
 * error from now on: a block number that cannot be loaded, no anode number (a new
 * file may have it by now) and no chain. The place of a listing is not known any
 * more. The volume itself, .DELDIR and the files in it have no entry to look for.
 * An error on the way does not protect the volume, one protected before stays so.
 */
#include <stdlib.h>
#include <string.h>
#include "live.h"

typedef uintptr_t IPTR;
#define SPECIAL_DELFILE 2
#define SPECIAL_FLUSHED 3
#define ST_USERDIR 2
#define ST_SOFTLINK 3
#define ST_FILE (-3)
#define ETF_VOLUME 1
#define ETF_FILEENTRY 2
#define ETF_LOCK 3
#define IsFileEntry(e) ((e)->type.flags.type == ETF_FILEENTRY)
#define IsRealDir(oi) ((IPTR)(oi).file.direntry > SPECIAL_FLUSHED && ((oi).file.direntry->type == ST_USERDIR))
#define IsDelFile(oi) ((oi).delfile.special == SPECIAL_DELFILE)
#define IsFile(oi) ((IPTR)(oi).file.direntry > SPECIAL_FLUSHED && ((oi).file.direntry->type) <= 0)
#define UNLOCKALL() (g->locknr++)
#define HeadOf(list) ((void *)((list)->mlh_Head))

struct MinList { void *mlh_Head, *mlh_Tail, *mlh_TailPred; };
struct direntry { BYTE type; UBYTE nlength; UBYTE startofname, more[5]; };
struct canode { ULONG clustersize, blocknr, next, nr; };
struct anodechainnode { struct anodechainnode *next; struct canode an; };
struct anodechain { ULONG refcount; struct anodechainnode head; };
union objectinfo { struct { struct direntry *direntry; void *dirblock; } file; struct { IPTR special; ULONG slotnr; } delfile, deldir; };
typedef struct listentry
{
	struct listentry *next, *prev;
	struct { struct { unsigned dir:1, type:2; } flags; } type;
	ULONG anodenr, diranodenr;
	union objectinfo info;
	ULONG dirblocknr, dirblockoffset, namesum;
} listentry_t;
typedef struct { listentry_t le; struct anodechain *anodechain; } fileentry_t;
typedef struct { listentry_t le; ULONG nextdirblocknr, nextdirblockoffset; struct { struct direntry *direntry; void *dirblock; } nextentry; } lockentry_t;
struct volumedata { struct MinList fileentries; };
typedef struct { struct volumedata *currentvolume; BYTE softprotect; ULONG protectkey, locknr; struct { ULONG reserved_blksize; } glob_lrudata; } globaldata;

/* --- the disk as it is now --- */
static struct canode disk[] = {		/* anode numbers from 20 */
	{ 4, 1000, 21, 20 }, { 2, 3000, 0, 21 },	/* a file of two pieces */
	{ 0, ~0u, 0, 22 },				/* an empty one */
	{ 8, 5000, 0, 23 },
};
static struct direntry afile = { ST_FILE, 2, 'a', "b" }, adir = { ST_USERDIR, 2, 'a', "c" }, alink = { ST_SOFTLINK, 2, 'a', "b" },
	newfile = { ST_FILE, 2, 'A', "b" }, newdir = { ST_USERDIR, 2, 'a', "d" };
static struct { ULONG dir, nr; struct direntry *de; } entries[] = {
	{ 5, 20, &afile }, { 7, 22, &afile }, { 7, 30, &adir }, { 5, 31, &afile }, { 5, 32, &alink }, { 5, 33, &newfile }, { 5, 23, &newfile }, { 7, 34, &newdir },
};
static int block;				/* the directory block of the entry */

static BOOL GetAnode(struct canode *an, ULONG nr, globaldata *g)
{
	if (nr < 20 || nr > 23)		/* no such block: the driver reports it and protects the volume */
	{
		g->softprotect = 1; g->protectkey = ~0;
		return FALSE;
	}
	*an = disk[nr - 20];
	return TRUE;
}

static void (*loaded)(globaldata *);	/* what a directory block that is read brings with it */
static BOOL FetchObject(ULONG dir, ULONG nr, union objectinfo *info, SIPTR *error, globaldata *g)
{
	size_t i;

	if (loaded) loaded(g);
	for (i = 0; i < sizeof entries / sizeof *entries; i++)
		if (entries[i].dir == dir && entries[i].nr == nr)
		{
			info->file.direntry = entries[i].de;
			info->file.dirblock = &block;
			return TRUE;
		}
	if (dir == 9)				/* no directory any more */
	{
		g->softprotect = 1; g->protectkey = ~0;
	}
	*error = ERROR_OBJECT_NOT_FOUND;
	return FALSE;
}

static ULONG taken;			/* the block of an anode that another file has now, not known for 1 */
static LONG BlockTaken(struct canode *an, globaldata *g) { (void)g; return taken == 1 ? -1 : an->blocknr == taken; }

static int freed;
static void DetachAnodeChain(struct anodechain *ac, globaldata *g) { if (!--ac->refcount) freed++; }

#include "gen/NameSum.c"
#include "gen/FindEntriesAgain.c"

/* a block of the cache with the entries of a directory */
#define DELDIR 1
#define DB(x)
struct cachedblock { struct volumedata *volume; ULONG blocknr; UWORD data[2]; };
struct cdirblock { struct volumedata *volume; ULONG blocknr; struct { UWORD id, not_used; ULONG anodenr; struct direntry entries[3]; } blk; };
#define IsDirBlock(b) (*(b)->data == 0x4442)
static int removed;
static void MinRemove(struct cachedblock *b) { (void)b; removed++; }
#include "gen/DecoupleBlock.c"
#include "gen/FlushBlock.c"
#include "gen/UpdateReference.c"
static struct cdirblock same;		/* has the number of a block of before */
static void load600(globaldata *g) { UpdateReference(600, &same, g); }

static struct volumedata vol;
static globaldata g;
static union { listentry_t le; fileentry_t fe; lockentry_t lock; } e[2];
static struct anodechain chain;
static struct anodechainnode tail;

/* one entry (n of them with the same chain), flushed as the volume went */
static listentry_t *open_entry(int n, int type, int dir, ULONG diranodenr, ULONG anodenr, ULONG dirblocknr)
{
	int i;

	memset(&g, 0, sizeof g); memset(e, 0, sizeof e);
	g.currentvolume = &vol; g.locknr = 1; freed = 0;
	for (i = 0; i < n; i++)
	{
		e[i].le.next = i + 1 < n ? &e[i + 1].le : (listentry_t *)&vol.fileentries.mlh_Tail;
		e[i].le.type.flags.type = type; e[i].le.type.flags.dir = dir;
		e[i].le.anodenr = anodenr; e[i].le.diranodenr = diranodenr;
		e[i].le.dirblocknr = dirblocknr; e[i].le.dirblockoffset = 40;
		e[i].le.namesum = NameSum(dir ? &adir : &afile);
		e[i].le.info.delfile.special = dirblocknr ? SPECIAL_FLUSHED : type == ETF_VOLUME ? 0 : SPECIAL_DELFILE;
	}
	vol.fileentries.mlh_Head = &e[0]; vol.fileentries.mlh_Tail = NULL;
	return &e[0].le;
}

/* the chain a file had when it was opened: that of anode 20, its last piece has size blocks */
static void with_chain(int n, ULONG size)
{
	int i;

	chain.refcount = n; chain.head.an = disk[0]; chain.head.next = &tail;
	tail.an = disk[1]; tail.an.clustersize = size; tail.next = NULL;
	for (i = 0; i < n; i++) e[i].fe.anodechain = &chain;
}

static BOOL right(listentry_t *le, struct direntry *de, ULONG nr)
{
	return le->info.file.direntry == de && le->info.file.dirblock == &block && !le->dirblocknr && !le->dirblockoffset && le->anodenr == nr;
}

static BOOL gone(listentry_t *le)
{
	return le->dirblocknr == ~0u && !le->anodenr && le->info.delfile.special <= SPECIAL_FLUSHED && !le->info.file.dirblock;
}

int main(void)
{
	listentry_t *le;
	int i;

	/* locks */
	le = open_entry(1, ETF_LOCK, 1, 7, 30, 600);
	FindEntriesAgain(&g);
	CHECK(right(le, &adir, 30), "lock on a directory: its entry is found in the block where it is now");
	le = open_entry(1, ETF_LOCK, 0, 5, 31, 600);
	FindEntriesAgain(&g);
	CHECK(right(le, &afile, 31), "lock on a file: found");
	le = open_entry(1, ETF_LOCK, 1, 5, 30, 600);
	FindEntriesAgain(&g);
	CHECK(gone(le) && !g.softprotect, "entry not in its directory any more: gives an error from now on (block %u, anode %u)", le->dirblocknr, le->anodenr);
	FindEntriesAgain(&g);
	CHECK(gone(le), "and it stays so when the volume comes back again");
	le = open_entry(1, ETF_LOCK, 1, 5, 31, 600);
	FindEntriesAgain(&g);
	CHECK(gone(le), "a file has the anode of the directory now: gone");
	for (i = 0; i < 2; i++)
	{
		le = open_entry(1, ETF_LOCK, i, 5, 32, 600);
		FindEntriesAgain(&g);
		CHECK(gone(le), "a soft link has the anode of the %s now: gone", i ? "directory" : "file");
	}

	/* a new object has the anode of the deleted one: the first letter of its name is another one, or the last */
	le = open_entry(1, ETF_LOCK, 0, 5, 33, 600);
	FindEntriesAgain(&g);
	CHECK(gone(le), "lock on a file, a new one has its anode: gone");
	le = open_entry(1, ETF_LOCK, 1, 7, 34, 600);
	FindEntriesAgain(&g);
	CHECK(gone(le), "lock on a directory, a new one has its anode: gone");
	open_entry(1, ETF_FILEENTRY, 0, 5, 23, 600);
	with_chain(1, 0); chain.head.an = disk[3]; chain.head.next = NULL;
	FindEntriesAgain(&g);
	CHECK(gone(&e[0].le) && freed == 1, "open file, a new one has its anode and its blocks: gone");

	/* two locks, and the block with the entry of the second one leaves the cache */
	{
		struct cdirblock blk = { &vol, 600, { 0x4442, 0, 7, { afile, adir, newdir } } };

		g.glob_lrudata.reserved_blksize = 0;
		open_entry(2, ETF_LOCK, 1, 0, 30, 0);
		for (i = 0; i < 2; i++)
		{
			e[i].le.namesum = 0;
			e[i].le.info.file.direntry = i ? &blk.blk.entries[1] : &afile;
			e[i].le.info.file.dirblock = i ? (void *)&blk : &block;
		}
		FlushBlock((struct cachedblock *)&blk, &g);
		CHECK(!e[0].le.namesum && !e[0].le.dirblocknr && e[0].le.info.file.direntry == &afile, "the block of another entry leaves the cache: nothing changed");
		CHECK(removed == 1 && e[1].le.dirblocknr == 600 && e[1].le.diranodenr == 7 && !e[1].le.info.file.dirblock && e[1].le.info.deldir.special == SPECIAL_FLUSHED &&
			e[1].le.dirblockoffset == (UBYTE *)&blk.blk.entries[1] - (UBYTE *)&blk && e[1].le.namesum == NameSum(&adir), "its own: the place and the name are kept (%u, sum %x)", e[1].le.dirblocknr, e[1].le.namesum);
	}

	/* listings */
	open_entry(1, ETF_LOCK, 1, 7, 30, 600);
	e[0].lock.nextdirblocknr = 610;
	FindEntriesAgain(&g);
	CHECK(e[0].lock.nextdirblocknr == ~0u, "listing under way: its place is lost, not read (block %u)", e[0].lock.nextdirblocknr);
	le = open_entry(1, ETF_VOLUME, 1, 0, 5, 0);
	FindEntriesAgain(&g);
	CHECK(!le->dirblocknr && le->anodenr == 5 && !le->info.delfile.special && !e[0].lock.nextdirblocknr, "lock on the volume, no listing: as it was");
	e[0].lock.nextdirblocknr = 610;
	FindEntriesAgain(&g);
	CHECK(e[0].lock.nextdirblocknr == ~0u && !le->dirblocknr, "listing of the root directory: its place is lost, the lock stays");

	/* open files */
	le = open_entry(1, ETF_FILEENTRY, 0, 5, 20, 600); with_chain(1, 2);
	FindEntriesAgain(&g);
	CHECK(right(le, &afile, 20) && e[0].fe.anodechain == &chain && chain.refcount == 1, "open file with the same blocks: goes on, with its chain");
	le = open_entry(2, ETF_FILEENTRY, 0, 5, 20, 600); with_chain(2, 3);
	FindEntriesAgain(&g);
	CHECK(gone(le) && gone(&e[1].le) && !e[0].fe.anodechain && !e[1].fe.anodechain && freed == 1 && chain.refcount == 0,
		  "file opened twice that has other blocks now: both give an error, the chain is freed once (%d)", freed);
	le = open_entry(1, ETF_FILEENTRY, 0, 7, 20, 600); with_chain(1, 2);
	FindEntriesAgain(&g);
	CHECK(gone(le) && !e[0].fe.anodechain && freed == 1, "open file whose entry is gone: gives an error, also with the same blocks");
	le = open_entry(1, ETF_FILEENTRY, 0, 5, 20, 600); with_chain(1, 2); tail.an.nr = 99;
	FindEntriesAgain(&g);
	CHECK(gone(le) && freed == 1 && !g.softprotect && !g.protectkey, "anode that cannot be read: gone, the volume is not protected for it");

	/* an open file of .DELDIR */
	le = open_entry(1, ETF_FILEENTRY, 0, 0, 20, 0); with_chain(1, 2);
	FindEntriesAgain(&g);
	CHECK(!le->dirblocknr && le->anodenr == 20 && e[0].fe.anodechain == &chain && le->info.delfile.special == SPECIAL_DELFILE,
		  "open deleted file with the same blocks: as it was");
	le = open_entry(1, ETF_FILEENTRY, 0, 0, 20, 0); with_chain(1, 1);
	FindEntriesAgain(&g);
	CHECK(gone(le) && !e[0].fe.anodechain && freed == 1, "open deleted file that has other blocks now: gives an error");
	for (i = 0; i < 4; i++)
	{
		static const ULONG by[] = { 1000, 3000, 1, 3000 };

		le = open_entry(1, ETF_FILEENTRY, 0, i < 3 ? 0 : 5, 20, i < 3 ? 0 : 600); with_chain(1, 2); taken = by[i];
		FindEntriesAgain(&g);
		CHECK(i < 3 ? gone(le) && !e[0].fe.anodechain && freed == 1 : right(le, &afile, 20), "%s with the same anodes, %s: %s", i < 3 ? "open deleted file" : "a file",
			i == 2 ? "whose blocks cannot be looked up" : "a block of them is in use", i < 3 ? "gives an error" : "it is its own");
	}
	taken = 0;

	/* two of a directory whose block has the number it had, with something else in it: the second is gone, or in another place; and its listing */
	same.volume = &vol; loaded = load600;
	for (i = 0; i < 2; i++)
	{
		open_entry(2, ETF_LOCK, 1, 7, 30, 600);
		if (i) { e[1].le.anodenr = 31; e[1].le.diranodenr = 9; }
		e[1].lock.nextdirblocknr = 600;
		FindEntriesAgain(&g);
		CHECK(right(&e[0].le, &adir, 30) && (i ? gone(&e[1].le) : right(&e[1].le, &adir, 30)), "the second of two in block 600, %s: block %u", i ? "gone" : "moved", e[1].le.dirblocknr);
		CHECK(e[1].lock.nextdirblocknr == ~0u && !e[1].lock.nextentry.dirblock, "its listing does not go on in the block of today");
	}
	loaded = NULL;

	/* the protection; the blocks read for one entry are free for the next */
	le = open_entry(2, ETF_LOCK, 1, 9, 30, 600);
	FindEntriesAgain(&g);
	CHECK(gone(le) && gone(&e[1].le) && !g.softprotect && !g.protectkey, "directory gone: no error of the volume (%d)", g.softprotect);
	CHECK(g.locknr == 3, "the blocks read for each entry are unlocked behind it (%u)", g.locknr - 1);
	open_entry(1, ETF_LOCK, 1, 9, 30, 600); g.softprotect = 1; g.protectkey = 77;
	FindEntriesAgain(&g);
	CHECK(g.softprotect == 1, "protected before: stays protected");

	if (fails) { printf("open_entries_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: what was open is found again on a disk changed elsewhere, or gives an error\n");
	return 0;
}
