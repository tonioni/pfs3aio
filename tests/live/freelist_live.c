/* LIVE @src allocation.c @func MarkBlocks @func UpdateFreeList @func UndoFreeList
 *
 * UpdateFreeList marks the ranges of the tobefreed list free in the bitmap,
 * UndoFreeList takes them back. The real functions are lifted from
 * allocation.c; the bitmap blocks are mocks, and a model that sets bit after
 * bit gives the expected bitmap.
 *  - ranges of one block, inside a longword, over longwords and over
 *    several bitmap blocks: only their bits change, the free count follows,
 *    and each changed bitmap block is dirty and locked;
 *  - the undo gives the bitmap and the count of before and unlocks;
 *  - a bitmap block that cannot be read: FALSE, and what was freed before it
 *    is taken back.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "live.h"

#define TBF_CACHE_SIZE 256
#define TBF_BLOCKNR 0
#define TBF_SIZE 1
#define LONGS 125
#define NBM 6
#define START 700

struct cachedblock { UWORD used; };
typedef struct cbitmapblock { UWORD used; int dirty; struct { ULONG bitmap[LONGS]; } blk; } cbitmapblock_t;
struct bmcursor { cbitmapblock_t *bitmap; ULONG first; };
#define NOBITMAP 0x80000000UL
typedef struct globaldata {
	struct { ULONG blocksfree; } *rootblock;
	struct { BOOL rootblockchangeflag; } *currentvolume;
	UWORD locknr;
} globaldata;
static struct { ULONG clean_blocksfree, longsperbmb, bitmapstart, tobefreed[TBF_CACHE_SIZE][2], tobefreed_index; } alloc_data;
#define LOCK(b) ((b)->used = g->locknr)

static cbitmapblock_t bm[NBM];
static ULONG model[NBM][LONGS], before[NBM][LONGS];
static int broken = -1, failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static cbitmapblock_t *GetBitmapBlock(ULONG seqnr, globaldata *g)
{
	(void)g;
	return seqnr >= NBM || (int)seqnr == broken ? NULL : &bm[seqnr];
}
static BOOL MakeBlockDirty(struct cachedblock *b, globaldata *g) { (void)g; ((cbitmapblock_t *)b)->dirty = 1; return TRUE; }

#include "gen/MarkBlocks.c"			/* the REAL functions from ../../allocation.c */
#include "gen/UpdateFreeList.c"
#include "gen/UndoFreeList.c"

static typeof(*((globaldata *)0)->rootblock) rb;
static typeof(*((globaldata *)0)->currentvolume) vol;

static BOOL same(ULONG want[NBM][LONGS])
{
	int i;

	for (i = 0; i < NBM; i++)
		if (memcmp(bm[i].blk.bitmap, want[i], sizeof want[i]))
			return FALSE;
	return TRUE;
}

/* ranges of blocks from the first one the bitmap covers; bad: unreadable bitmap block */
static void run(const char *what, const ULONG (*r)[2], int n, int bad)
{
	globaldata gd = { &rb, &vol, 7 }, *g = &gd;
	ULONG b, freed = 0;
	int i, touched[NBM] = { 0 };
	BOOL ok;

	memset(bm, 0, sizeof bm);
	for (i = 0; i < NBM * LONGS; i++)
		bm[i / LONGS].blk.bitmap[i % LONGS] = (ULONG)rand() * 2654435761u;
	for (i = 0; i < n; i++)		/* the blocks to free are taken */
		for (b = r[i][0]; b < r[i][0] + r[i][1]; b++)
			bm[b / 32 / LONGS].blk.bitmap[b / 32 % LONGS] &= ~(1u << (31 - b % 32));
	for (i = 0; i < NBM; i++)
		memcpy(before[i], bm[i].blk.bitmap, sizeof before[i]);
	memcpy(model, before, sizeof model);
	for (i = 0; i < n; i++)
	{
		alloc_data.tobefreed[i][TBF_BLOCKNR] = START + r[i][0];
		alloc_data.tobefreed[i][TBF_SIZE] = r[i][1];
		freed += r[i][1];
		for (b = r[i][0]; b < r[i][0] + r[i][1]; b++)
		{
			model[b / 32 / LONGS][b / 32 % LONGS] |= 1u << (31 - b % 32);
			touched[b / 32 / LONGS] = 1;
		}
	}
	alloc_data.tobefreed_index = n;
	alloc_data.longsperbmb = LONGS;
	alloc_data.bitmapstart = START;
	alloc_data.clean_blocksfree = 1000;
	broken = bad;
	ok = UpdateFreeList(g);
	if (bad >= 0)
	{
		CHECK(!ok, "%s: unreadable bitmap block accepted", what);
		CHECK(same(before), "%s: the freed blocks are not taken back", what);
		CHECK(alloc_data.clean_blocksfree == 1000 && rb.blocksfree == 1000, "%s: free count %lu", what,
			(unsigned long)alloc_data.clean_blocksfree);
		return;
	}
	CHECK(ok && same(model), "%s: wrong bitmap", what);
	CHECK(alloc_data.clean_blocksfree == 1000 + freed && rb.blocksfree == 1000 + freed, "%s: free count %lu, want %lu",
		what, (unsigned long)alloc_data.clean_blocksfree, (unsigned long)(1000 + freed));
	for (i = 0; i < NBM; i++)
		CHECK(bm[i].dirty == touched[i] && (bm[i].used == 7) == touched[i], "%s: bitmap block %d dirty %d locked %d",
			what, i, bm[i].dirty, bm[i].used);
	UndoFreeList(g);
	CHECK(same(before) && alloc_data.clean_blocksfree == 1000, "%s: undo", what);
	for (i = 0; i < NBM; i++)
		CHECK(!bm[i].used, "%s: bitmap block %d locked after the undo", what, i);
}

#define BMB (LONGS * 32)
int main(void)
{
	static const ULONG one[][2] = { { 0, 1 } }, inside[][2] = { { 5, 9 } }, word[][2] = { { 32, 32 } },
		edge[][2] = { { 31, 2 } }, end[][2] = { { BMB - 1, 1 }, { BMB, 1 } },
		over[][2] = { { BMB - 7, 2 * BMB + 20 } }, all[][2] = { { 0, NBM * BMB } },
		mixed[][2] = { { 3 * BMB + 3, 70 }, { 10, 100 }, { 3 * BMB + 80, 1 }, { BMB + 1, BMB } };
	ULONG r[20][2], at;
	int i, n;

	run("one block", one, 1, -1);
	run("inside a longword", inside, 1, -1);
	run("one longword", word, 1, -1);
	run("over a longword", edge, 1, -1);
	run("end of a bitmap block", end, 2, -1);
	run("over bitmap blocks", over, 1, -1);
	run("whole bitmap", all, 1, -1);
	run("ranges out of order", mixed, 4, -1);
	run("second range unreadable", mixed, 4, 0);
	run("range half unreadable", over, 1, 1);
	run("last range unreadable", mixed, 4, 2);
	for (i = 0; i < 2000 && !failures; i++)
	{
		for (at = rand() % 40, n = 0; n < 20 && at < NBM * BMB - 1500; n++)
		{
			r[n][0] = at;
			r[n][1] = 1 + rand() % (rand() % 4 ? 70 : 1400);
			at += r[n][1] + rand() % 1500;
		}
		run("random ranges", (const ULONG (*)[2])r, n, -1);
	}
	if (failures)
		return 1;
	printf("  PASS: ranges are freed and taken back bit for bit, an unreadable bitmap block leaves nothing freed\n");
	return 0;
}
