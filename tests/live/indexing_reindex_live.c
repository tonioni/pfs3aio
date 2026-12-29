/* LIVE @src directory.c @func IxIsDir @func IxReindex
 *
 * Lifts the real IxIsDir and IxReindex: one step of reindexing a directory
 * moves the entries of one block with tag 0 into the shadow index. The
 * anodes, the dirblocks, IxMoveBlock, IxNewBlock and the index drops are
 * mocks; a moved block leaves the chain, or stays empty while a lock holds
 * it.
 *  - a step walks on from the anode in front of the block the last one
 *    moved, past the leaves and meta blocks, and reads none of the blocks
 *    in front of it again;
 *  - when nothing is left behind that anode, the step walks from the first
 *    block, finds a block in front that holds entries again and moves it;
 *    only a walk from the first block that finds nothing ends the reindex,
 *    which names the shadow index in the first block and clears the state;
 *  - a resume anode that was freed, belongs to another directory or names a
 *    block outside the reserved area is not used, and the step walks from
 *    the first block without reading a block outside the reserved area;
 *  - a new reindex starts at the first block, whatever an earlier one left;
 *  - short of reserved blocks, a step moves nothing and makes no shadow
 *    index, also when the drop of an earlier index had to stop.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

struct anodewalk { ULONG mark, steps; };
typedef struct canode { ULONG clustersize, blocknr, next, nr; } canode_t;
struct cachedblock;
struct cdirblock { ULONG blocknr; UWORD used; dirblock_t blk; UBYTE space[64]; };
struct volumedata { ULONG reindexdir, reindexanchor, reindexnext; };
typedef struct globaldata {
	struct volumedata *currentvolume;
	struct rootblock *rootblock;
	UWORD locknr;
	BOOL dirty;
} globaldata;

#define FIRSTENTRY(b) ((struct direntry *)((b)->blk.entries))
#define LOCK(b) ((b)->used = g->locknr)

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* anode n names block 100 + n, a reserved block; FILEANODE a data block */
#define NAN 64
#define FILEANODE 60
#define DIR 10
#define OTHER 40
static struct { ULONG clustersize, blocknr, next; } an[NAN];
static struct cdirblock pool[NAN];
static int loads, outside, moves, hold;
static ULONG moved[16];
static ULONG nextfree = 30;

static BOOL GetAnode(struct canode *a, ULONG nr, globaldata *g)
{
	(void)g;
	if (!nr || nr >= NAN)
		return FALSE;
	a->nr = nr;
	a->clustersize = an[nr].clustersize;
	a->blocknr = an[nr].blocknr;
	a->next = an[nr].next;
	return TRUE;
}

static BOOL NextBlock(struct canode *a, ULONG *offset, struct anodewalk *w, globaldata *g)
{
	(void)w;
	(*offset)++;
	while (*offset >= a->clustersize)
	{
		if (!a->next)
			return FALSE;
		*offset -= a->clustersize;
		if (!GetAnode(a, a->next, g))
			return FALSE;
	}
	return TRUE;
}

static struct cdirblock *LoadDirBlock(ULONG blocknr, globaldata *g)
{
	(void)g;
	if (blocknr < 100 || blocknr >= 100 + NAN)
	{
		outside++;
		return NULL;
	}
	loads++;
	return &pool[blocknr - 100];
}

static BOOL MakeBlockDirty(struct cachedblock *b, globaldata *g) { (void)b; (void)g; return TRUE; }
static BOOL IxUsable(struct cdirblock *head, BOOL *ioerr, globaldata *g) { (void)head; (void)g; *ioerr = FALSE; return FALSE; }
static BOOL IxDropDir(ULONG diranodenr, globaldata *g) { (void)diranodenr; (void)g; return TRUE; }
static LONG dropall;
static BOOL low, lowstart;
static LONG IxDropAll(ULONG diranodenr, globaldata *g) { (void)diranodenr; (void)g; return dropall; }
static BOOL IxLow(globaldata *g) { (void)g; return low; }
static BOOL IxShort(globaldata *g) { (void)g; return lowstart; }
static BOOL IxListed(ULONG diranodenr, struct cdirblock *head, globaldata *g) { (void)diranodenr; (void)head; (void)g; return FALSE; }

/* block of anode n in directory dir with tag and entries or none */
static void mkblock(ULONG n, ULONG dir, UWORD tag, int full)
{
	an[n].clustersize = 1;
	an[n].blocknr = 100 + n;
	memset(&pool[n], 0, sizeof pool[n]);
	pool[n].blocknr = 100 + n;
	pool[n].blk.id = DBLKID;
	pool[n].blk.not_used = tag;
	pool[n].blk.anodenr = dir;
	pool[n].blk.entries[0] = full ? 30 : 0;
}

static void link(const ULONG *chain, int n)
{
	int i;

	for (i = 0; i < n; i++)
		an[chain[i]].next = i + 1 < n ? chain[i + 1] : 0;
}

static struct cdirblock *IxNewBlock(ULONG diranodenr, ULONG after, UWORD tag, ULONG parent, ULONG *nr,
	globaldata *g)
{
	ULONG n = nextfree++;

	(void)parent; (void)g;
	mkblock(n, diranodenr, tag, 0);
	an[n].next = an[after].next;
	an[after].next = n;
	*nr = n;
	return &pool[n];
}

/* empties blk; it leaves the chain unless a lock holds it */
static BOOL IxMoveBlock(ULONG diranodenr, struct cdirblock *head, struct cdirblock *blk, SIPTR *error,
	globaldata *g)
{
	ULONG n = blk->blocknr - 100, i;

	(void)diranodenr; (void)head; (void)error; (void)g;
	if (moves < 16)
		moved[moves] = n;
	moves++;
	blk->blk.entries[0] = 0;
	if (hold)
		return TRUE;
	for (i = 1; i < NAN; i++)
		if (an[i].next == n)
			an[i].next = an[n].next;
	memset(&an[n], 0, sizeof an[n]);
	return TRUE;
}

#include "gen/IxIsDir.c"			/* the REAL functions from ../../directory.c */
#include "gen/IxReindex.c"

static struct volumedata vol;
static struct rootblock rb;
static globaldata gd;

/* DIR: first block, its shadow index 11, leaves 12, 16, 17, then the old
 * blocks 13, 14, 15 with entries */
static void setup(void)
{
	static const ULONG chain[] = { DIR, 11, 12, 16, 17, 13, 14, 15 };

	memset(an, 0, sizeof an);
	memset(pool, 0, sizeof pool);
	memset(&vol, 0, sizeof vol);
	mkblock(DIR, DIR, 0, 1);
	mkblock(11, DIR, IXT_INDEX, 0);
	mkblock(12, DIR, IXT_LEAF, 1);
	mkblock(16, DIR, IXT_LEAF, 1);
	mkblock(17, DIR, IXT_LEAF, 1);
	mkblock(13, DIR, 0, 1);
	mkblock(14, DIR, 0, 1);
	mkblock(15, DIR, 0, 1);
	link(chain, 8);
	mkblock(OTHER, OTHER, 0, 1);
	an[FILEANODE].clustersize = 1;
	an[FILEANODE].blocknr = 9000;
	vol.reindexdir = DIR;
	vol.reindexanchor = 11;
	moves = loads = outside = hold = 0;
	nextfree = 30;
}

static SIPTR steperror;
static LONG step(void)
{
	SIPTR error = 0;
	LONG r;

	loads = 0;
	r = IxReindex(DIR, &error, &gd);
	steperror = error;
	return r;
}

int main(void)
{
	LONG r;

	rb.firstreserved = 100;
	rb.lastreserved = 100 + NAN - 1;
	gd.currentvolume = &vol;
	gd.rootblock = &rb;

	/* steps walk on from the anode in front of the moved block */
	setup();
	r = step();
	CHECK(r == 1 && moves == 1 && moved[0] == 13 && vol.reindexnext == 17,
		"first step: moves 13 behind the leaves, keeps 17 (%ld, %d, %lu, %lu)", (long)r, moves,
		(unsigned long)moved[0], (unsigned long)vol.reindexnext);
	CHECK(loads == 6, "first step: reads the first block and the chain up to 13 (%d)", loads);
	r = step();
	CHECK(r == 1 && moves == 2 && moved[1] == 14 && vol.reindexnext == 17, "second step: moves 14");
	CHECK(loads == 3, "second step: reads the first block, 17 to check it and 14, not the leaves in front (%d)",
		loads);
	r = step();
	CHECK(r == 1 && moves == 3 && moved[2] == 15, "third step: moves 15");
	r = step();
	CHECK(r == 0 && moves == 3 && pool[DIR].blk.ownanode == 11 && !vol.reindexdir && !vol.reindexanchor &&
		!vol.reindexnext, "last step: nothing left, the first block names the shadow index, the state is cleared");

	/* a block in front holds entries again: the walk from the first block finds it */
	setup();
	hold = 1;
	step();
	step();
	CHECK(moves == 2 && moved[1] == 14 && vol.reindexnext == 13, "held blocks stay: 14 moved behind 13 (%lu)",
		(unsigned long)vol.reindexnext);
	pool[13].blk.entries[0] = 30;
	r = step();
	CHECK(r == 1 && moves == 3 && moved[2] == 15, "behind the resume anode first: 15");
	r = step();
	CHECK(r == 1 && moves == 4 && moved[3] == 13, "then the walk from the first block finds 13 again (%lu)",
		(unsigned long)moved[3]);
	r = step();
	CHECK(r == 0 && moves == 4 && pool[DIR].blk.ownanode == 11, "and the reindex ends only after that walk");

	/* a resume anode that is not a block of the directory is not used */
	setup();
	vol.reindexnext = 20;	/* freed: no block */
	r = step();
	CHECK(r == 1 && moved[0] == 13 && loads == 6, "freed resume anode: walk from the first block (%d)", loads);
	setup();
	vol.reindexnext = 14;
	memset(&an[14], 0, sizeof an[14]);
	an[13].next = 15;
	r = step();
	CHECK(r == 1 && moved[0] == 13, "resume anode of a block gone from the chain: walk from the first block");
	setup();
	vol.reindexnext = OTHER;
	r = step();
	CHECK(r == 1 && moved[0] == 13 && loads == 7, "resume anode of another directory: walk from the first block (%d)",
		loads);
	setup();
	vol.reindexnext = FILEANODE;
	r = step();
	CHECK(r == 1 && moved[0] == 13 && !outside, "resume anode of a data block: not read, walk from the first block");

	/* a new reindex starts at the first block */
	setup();
	vol.reindexdir = vol.reindexanchor = 0;
	vol.reindexnext = 14;
	r = step();
	CHECK(r == 1 && moves == 1 && moved[0] == 13 && vol.reindexdir == DIR && vol.reindexanchor == 30 &&
		vol.reindexnext == 17, "new reindex: shadow index 30, the first old block moves (%lu)",
		(unsigned long)moved[0]);

	/* short of reserved blocks: the next step updates first */
	setup();
	low = gd.dirty = TRUE;
	r = step();
	CHECK(r == 1 && !moves, "few blocks before an update: another step");
	lowstart = TRUE;
	setup();
	r = step();
	CHECK(r == -1 && steperror == ERROR_DISK_FULL && !moves && vol.reindexdir == DIR, "few blocks: nothing moved");
	setup();
	vol.reindexdir = vol.reindexanchor = 0;
	r = step();
	CHECK(r == -1 && steperror == ERROR_DISK_FULL && nextfree == 30 && !vol.reindexdir,
		"few blocks: no shadow index");
	low = lowstart = gd.dirty = FALSE;
	dropall = 1;
	r = step();
	CHECK(r == -1 && steperror == ERROR_DISK_FULL && nextfree == 30 && !vol.reindexdir,
		"leaves of an earlier index left: no shadow index");
	dropall = -1;
	r = step();
	CHECK(r == -1 && steperror == ERROR_SEEK_ERROR && nextfree == 30, "read error in the drop");
	dropall = 0;

	if (failures)
		return 1;
	printf("  PASS: IxReindex walks on from the last moved block, ends only after a walk from the first block,\n"
		"        ignores a stale resume anode and starts a new reindex at the first block\n");
	return 0;
}
