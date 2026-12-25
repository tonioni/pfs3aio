/* LIVE @src directory.c @func IxGivenUp @func IxNote @func IxForget @func IxDropShadow @func IxGiveUp @func IxChainBlocks @func IxSpare @func IxIsDir @func IxIdle
 *
 * Lifts the real IxGivenUp, IxNote, IxForget, IxDropShadow, IxGiveUp,
 * IxChainBlocks, IxSpare, IxIsDir and IxIdle: the handler reindexes directories that lost their index while the
 * volume is idle. IxReindex, IxDropDir, the anodes and the dirblocks are
 * mocks.
 *  - IxNote keeps each directory once, up to IX_PENDING, and not one given
 *    up; IxForget takes one or all out, also from the given-up list;
 *  - a given-up directory, also in the last of IX_GIVENUP slots, is not
 *    noted; its shadow index is dropped when the spare reserved blocks take
 *    a copy of the directory on a clean volume, else it stays and no other
 *    directory is stepped until it can go;
 *  - IxIdle does nothing without indexing, on a volume with a metadata
 *    error, soft protected, inhibited, in sleep mode or write protected,
 *    without a rootblock extension, or with nothing noted;
 *  - it steps a reindex left unfinished first, then the noted directories
 *    in turn; a done directory is forgotten;
 *  - a listing (ERROR_OBJECT_IN_USE) stops the round and keeps the note;
 *    another error gives the directory up;
 *  - a deleted directory (its anode freed, outside the reserved area, or
 *    its first block naming another one) is forgotten without reading a
 *    block outside the reserved area; so is an unfinished reindex of one;
 *  - one with more blocks than the leaves of half full index blocks under a
 *    full root block take is given up before a step;
 *  - too few spare reserved blocks end the round while the volume is dirty,
 *    the update gives the copies back; on a clean volume the directory is
 *    given up.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

#define IX_PENDING 8
#define IX_GIVENUP 16
#define DB_ENTRYSPACE 1000
#define RESERVED_BUFFER 10
#define RESFREE_THRESHOLD 10
#define UNLOCKALL() (g->locknr++)

struct anodewalk { ULONG mark, steps; };
typedef struct canode { ULONG clustersize, blocknr, next, nr; } canode_t;
struct cdirblock { ULONG blocknr; dirblock_t blk; UBYTE space[512]; };
struct volumedata {
	void *rblkextension;
	int metadata_error;
	ULONG reindexdir, reindexanchor, reindexnext;
	ULONG ixpending[IX_PENDING];
	ULONG ixgivenup[IX_GIVENUP];
	UWORD ixgiveupnext;
};
typedef struct globaldata {
	struct volumedata *currentvolume;
	struct rootblock *rootblock;
	int indexing, softprotect, inhibitcount, writeprotected, dirty, sleepmode;
	UWORD locknr;
} globaldata;

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* directories: anode d owns first block d + 1000 with blocks[d] blocks behind it */
#define NDIR 64
static ULONG blocks[NDIR], firstof[NDIR];
static LONG results[NDIR][8];		/* IxReindex results in turn, 99: end */
static SIPTR errors[NDIR][8];
static int resn[NDIR];
static ULONG reindexed[64];
static int nreindexed, ndropped, nloaded;
static ULONG dropped[8];
static UWORD ixmax = 125;
static struct cdirblock dblk;

static UWORD IxMax(globaldata *g) { (void)g; return ixmax; }

static BOOL GetAnode(struct canode *a, ULONG nr, globaldata *g)
{
	(void)g;
	if (!nr || nr >= NDIR || !firstof[nr])
		return FALSE;
	a->nr = nr;
	a->clustersize = 1;
	/* a freed anode has no block */
	a->blocknr = firstof[nr] == (ULONG)~0UL ? (ULONG)~0UL : nr + 1000;
	/* the walk counts down the blocks behind the first */
	a->next = blocks[nr];
	return TRUE;
}

static BOOL NextBlock(struct canode *a, ULONG *offset, struct anodewalk *w, globaldata *g)
{
	(void)offset; (void)w; (void)g;
	if (!a->next)
		return FALSE;
	a->next--;
	return TRUE;
}

static struct cdirblock *LoadDirBlock(ULONG blocknr, globaldata *g)
{
	(void)g;
	nloaded++;
	memset(&dblk, 0, sizeof dblk);
	dblk.blocknr = blocknr;
	dblk.blk.id = DBLKID;
	dblk.blk.anodenr = firstof[blocknr - 1000];
	return &dblk;
}

static BOOL CheckVolume(struct volumedata *v, BOOL write, SIPTR *error, globaldata *g)
{
	(void)v;
	if (write && g->writeprotected)
	{
		*error = ERROR_DISK_WRITE_PROTECTED;
		return FALSE;
	}
	return TRUE;
}

static BOOL IxDropDir(ULONG diranodenr, globaldata *g)
{
	if (ndropped < 8)
		dropped[ndropped] = diranodenr;
	ndropped++;
	if (g->currentvolume->reindexdir == diranodenr)
		g->currentvolume->reindexdir = g->currentvolume->reindexanchor = 0;
	return TRUE;
}

static LONG IxReindex(ULONG diranodenr, SIPTR *error, globaldata *g)
{
	LONG r;

	if (nreindexed < 64)
		reindexed[nreindexed] = diranodenr;
	nreindexed++;
	r = results[diranodenr][resn[diranodenr]];
	*error = errors[diranodenr][resn[diranodenr]];
	if (r != 99)
		resn[diranodenr]++;
	else
		r = 0;
	/* a step that goes on keeps the shadow index of the directory, one that
	 * fails leaves it, the last one names it in the first block */
	if (r > 0)
		g->currentvolume->reindexdir = diranodenr;
	else if (!r)
		g->currentvolume->reindexdir = 0;
	return r;
}

static ULONG IxChainBlocks(ULONG diranodenr, ULONG limit, globaldata *g);
static ULONG IxSpare(globaldata *g);
#include "gen/IxGivenUp.c"			/* the REAL functions from ../../directory.c */
#include "gen/IxNote.c"
#include "gen/IxForget.c"
#include "gen/IxDropShadow.c"
#include "gen/IxGiveUp.c"
#include "gen/IxChainBlocks.c"
#include "gen/IxSpare.c"
#include "gen/IxIsDir.c"
#include "gen/IxIdle.c"

static struct volumedata vol;
static struct rootblock rb;
static globaldata gd;

static void reset(void)
{
	memset(&vol, 0, sizeof vol);
	vol.rblkextension = &vol;
	memset(blocks, 0, sizeof blocks);
	memset(firstof, 0, sizeof firstof);
	memset(results, 0, sizeof results);
	memset(errors, 0, sizeof errors);
	memset(resn, 0, sizeof resn);
	nreindexed = ndropped = nloaded = 0;
	ixmax = 125;
	rb.reserved_free = 10000;
	rb.firstreserved = 1000;
	rb.lastreserved = 1000 + NDIR;
	memset(&gd, 0, sizeof gd);
	gd.currentvolume = &vol;
	gd.rootblock = &rb;
	gd.indexing = 1;
}

/* directory d of n blocks behind the first, whose reindex gives r[] in turn */
static void dir(ULONG d, ULONG n, const LONG *r, const SIPTR *e, int k)
{
	int i;

	firstof[d] = d;
	blocks[d] = n;
	for (i = 0; i < 8; i++)
	{
		results[d][i] = i < k ? r[i] : 99;
		errors[d][i] = e && i < k ? e[i] : 0;
	}
}

static int pending(ULONG d)
{
	int i;

	for (i = 0; i < IX_PENDING; i++)
		if (vol.ixpending[i] == d)
			return 1;
	return 0;
}

static int givenup(ULONG d)
{
	int i;

	for (i = 0; i < IX_GIVENUP; i++)
		if (vol.ixgivenup[i] == d)
			return 1;
	return 0;
}

int main(void)
{
	static const LONG two[] = { 1, 1, 0 }, inuse[] = { -1 }, full[] = { 1, -1 }, more[] = { 1, 1, 1 };
	static const SIPTR inuse_e[] = { ERROR_OBJECT_IN_USE }, full_e[] = { 0, ERROR_DISK_FULL };
	int i, steps;
	BOOL r;

	/* notes: once each, up to IX_PENDING, not one given up */
	reset();
	IxNote(5, &gd);
	IxNote(5, &gd);
	for (i = 10; i < 20; i++)
		IxNote(i, &gd);
	CHECK(pending(5) && pending(16) && !pending(17), "notes: 5 %d, 16 %d, 17 %d", pending(5), pending(16), pending(17));
	vol.ixgivenup[IX_GIVENUP - 1] = 30;
	IxNote(30, &gd);
	IxForget(12, FALSE, &gd);
	IxNote(30, &gd);
	CHECK(!pending(30) && !pending(12), "given up not noted (%d), forgotten one gone (%d)", pending(30), pending(12));
	IxForget(0, TRUE, &gd);
	for (i = 0; i < IX_PENDING; i++)
		CHECK(!vol.ixpending[i] && !vol.ixgivenup[i], "all forgotten: slot %d %lu %lu", i,
			(unsigned long)vol.ixpending[i], (unsigned long)vol.ixgivenup[i]);

	/* nothing to do: no reindex step */
	reset();
	dir(5, 3, two, NULL, 3);
	CHECK(!IxIdle(&gd) && !nreindexed, "nothing noted: no step");
	IxNote(5, &gd);
	gd.indexing = 0;
	CHECK(!IxIdle(&gd) && !nreindexed, "indexing off: no step");
	gd.indexing = 1;
	vol.metadata_error = 1;
	CHECK(!IxIdle(&gd) && !nreindexed, "metadata error: no step");
	vol.metadata_error = 0;
	gd.softprotect = 1;
	CHECK(!IxIdle(&gd) && !nreindexed, "soft protected: no step");
	gd.softprotect = 0;
	gd.inhibitcount = 1;
	CHECK(!IxIdle(&gd) && !nreindexed, "inhibited: no step");
	gd.inhibitcount = 0;
	gd.writeprotected = 1;
	CHECK(!IxIdle(&gd) && !nreindexed, "write protected: no step");
	gd.writeprotected = 0;
	gd.sleepmode = 1;
	CHECK(!IxIdle(&gd) && !nreindexed, "sleep mode: no step");
	gd.sleepmode = 0;
	vol.rblkextension = NULL;
	CHECK(!IxIdle(&gd) && !nreindexed, "no rootblock extension (no index can be valid): no step");
	vol.rblkextension = &vol;

	/* steps until done, then the next noted directory; a done one is forgotten */
	dir(7, 3, two, NULL, 3);
	IxNote(7, &gd);
	for (steps = 0; steps < 20 && IxIdle(&gd); steps++)
		;
	CHECK(nreindexed == 6 && reindexed[0] == 5 && reindexed[2] == 5 && reindexed[3] == 7 && reindexed[5] == 7,
		"two directories of three steps each: %d steps, first %lu, fourth %lu", nreindexed,
		(unsigned long)reindexed[0], (unsigned long)reindexed[3]);
	CHECK(!pending(5) && !pending(7) && !givenup(5) && !givenup(7) && !IxIdle(&gd), "done: forgotten");

	/* an unfinished reindex goes first, even of a directory never noted */
	reset();
	dir(5, 3, two, NULL, 3);
	dir(9, 3, two, NULL, 3);
	IxNote(5, &gd);
	vol.reindexdir = 9;
	IxIdle(&gd);
	CHECK(nreindexed == 1 && reindexed[0] == 9, "unfinished reindex first: stepped %lu", (unsigned long)reindexed[0]);

	/* a listing holds it off: the round ends, the note stays, the next idle time goes on */
	reset();
	dir(5, 3, inuse, inuse_e, 1);
	IxNote(5, &gd);
	r = IxIdle(&gd);
	CHECK(!r && pending(5) && !givenup(5), "listing: round ends %d, noted %d, given up %d", r, pending(5), givenup(5));
	r = IxIdle(&gd);
	CHECK(r && nreindexed == 2, "listing gone: the next idle time steps again (%d steps)", nreindexed);

	/* another error: given up and not noted again; the shadow index goes
	 * when the spare blocks take a copy of the directory */
	reset();
	dir(5, 3, full, full_e, 2);
	IxNote(5, &gd);
	CHECK(IxIdle(&gd) && vol.reindexdir == 5, "first step keeps the shadow index");
	r = IxIdle(&gd);
	CHECK(!r && givenup(5) && !pending(5) && ndropped == 1 && dropped[0] == 5 && !vol.reindexdir,
		"disk full: given up %d, shadow dropped %d", givenup(5), ndropped);

	/* the shadow index of a given-up directory stays while the spare blocks
	 * cannot take a copy of it, and holds the other directories off */
	reset();
	dir(5, 300, full, full_e, 2);
	dir(7, 3, two, NULL, 3);
	IxNote(5, &gd);
	IxIdle(&gd);
	IxNote(7, &gd);
	rb.reserved_free = RESFREE_THRESHOLD + 4 * RESERVED_BUFFER + DB_ENTRYSPACE / 8 + 200;
	r = IxIdle(&gd);
	CHECK(!r && givenup(5) && !ndropped && vol.reindexdir == 5, "short of blocks: shadow kept (dropped %d)", ndropped);
	CHECK(!IxIdle(&gd) && nreindexed == 2 && pending(7), "kept shadow: other directories wait (%d steps)", nreindexed);
	gd.dirty = 1;
	rb.reserved_free = 10000;
	CHECK(!IxIdle(&gd) && !ndropped, "kept shadow, dirty volume: waits for the update");
	gd.dirty = 0;
	CHECK(IxIdle(&gd) && ndropped == 1 && !vol.reindexdir, "kept shadow, blocks free again: dropped");
	CHECK(IxIdle(&gd) && reindexed[nreindexed - 1] == 7, "then the next directory");
	IxNote(5, &gd);
	CHECK(!pending(5), "given up: not noted again");
	IxForget(5, FALSE, &gd);
	IxNote(5, &gd);
	CHECK(pending(5), "forgotten (a user reindex): noted again");

	/* deleted directories: the first block names another one, the anode is
	 * freed, or it names a block outside the reserved area */
	reset();
	dir(5, 3, two, NULL, 3);
	firstof[5] = 6;
	IxNote(5, &gd);
	CHECK(IxIdle(&gd) && !nreindexed && !pending(5) && !givenup(5), "first block of another directory: forgotten, no step");
	reset();
	dir(5, 3, two, NULL, 3);
	firstof[5] = (ULONG)~0UL;
	IxNote(5, &gd);
	CHECK(IxIdle(&gd) && !nreindexed && !pending(5) && !nloaded, "freed anode: forgotten, no block read");
	reset();
	dir(5, 3, two, NULL, 3);
	rb.lastreserved = 1004;
	IxNote(5, &gd);
	CHECK(IxIdle(&gd) && !nreindexed && !pending(5) && !nloaded, "block outside the reserved area: forgotten, no block read");
	reset();
	dir(5, 3, two, NULL, 3);
	vol.reindexdir = 5;
	firstof[5] = 6;
	CHECK(IxIdle(&gd) && !nreindexed && !vol.reindexdir, "unfinished reindex of a deleted directory: dropped from memory");

	/* too many blocks for the index */
	reset();
	ixmax = 16;
	dir(5, 97, more, NULL, 3);
	IxNote(5, &gd);
	CHECK(IxIdle(&gd) && !nreindexed && givenup(5), "more blocks than the leaves of half a full root: given up, no step");
	reset();
	ixmax = 16;
	dir(5, 96, more, NULL, 3);
	IxNote(5, &gd);
	IxIdle(&gd);
	CHECK(nreindexed == 1, "as many as the leaves of half a full root: stepped (%d)", nreindexed);

	/* spare reserved blocks: a dirty volume waits for the update, a clean one gives up */
	reset();
	dir(5, 300, more, NULL, 3);
	rb.reserved_free = RESFREE_THRESHOLD + 4 * RESERVED_BUFFER + DB_ENTRYSPACE / 8 + 150;
	IxNote(5, &gd);
	gd.dirty = 1;
	r = IxIdle(&gd);
	CHECK(!r && !nreindexed && pending(5) && !givenup(5), "too few spare blocks, dirty: round ends, note kept");
	gd.dirty = 0;
	r = IxIdle(&gd);
	CHECK(!r && !nreindexed && givenup(5) && !pending(5), "too few spare blocks, clean: given up");
	reset();
	dir(5, 300, more, NULL, 3);
	rb.reserved_free = RESFREE_THRESHOLD + 4 * RESERVED_BUFFER + DB_ENTRYSPACE / 8 + 151;
	IxNote(5, &gd);
	CHECK(IxIdle(&gd) && nreindexed == 1, "enough spare blocks: stepped");
	rb.reserved_free = RESFREE_THRESHOLD + 4 * RESERVED_BUFFER + DB_ENTRYSPACE / 8;
	gd.dirty = 1;
	CHECK(!IxIdle(&gd) && nreindexed == 1 && !givenup(5) && vol.reindexdir == 5,
		"spare blocks gone during the reindex, dirty: waits for the update");
	gd.dirty = 0;
	CHECK(!IxIdle(&gd) && givenup(5) && !ndropped, "spare blocks gone after the update: given up, shadow kept");

	if (failures)
		return 1;
	printf("  PASS: IxIdle reindexes noted directories while idle, waits for a listing and an update,\n"
		"        forgets deleted ones and gives up one that fails, is too large or lacks reserved blocks\n");
	return 0;
}
