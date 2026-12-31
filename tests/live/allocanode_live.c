/* LIVE @src anodes.c @func AllocAnode
 *
 * AllocAnode returns the free anode it found, marks just that one, and takes
 * a new anode block when the known ones are full: with and without split
 * anode numbers (old volumes have none), with and without an anode to connect
 * to, the free slot first, in the middle or last in its block. An anode next
 * to it belongs to another file.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

#define APB 84
#define BLOCKS 3		/* 0 and 1 on disk, 2 is made new */
#define MAX_ANODE_SEQNR 0xffff
#define DBERR(x)
typedef struct globaldata { UBYTE anodesplitmode; } globaldata;
struct cachedblock;
static struct canodeblock { struct { struct anode nodes[APB]; } blk; } block[BLOCKS];
static struct { ULONG *anblkbitmap; ULONG anblkbitmapsize; UWORD anodesperblock, reserved, curranseqnr, maxanseqnr; } andata;
static struct canodeblock *dirty;
static struct canodeblock *big_GetAnodeBlock(ULONG seqnr, globaldata *g) { (void)g; return seqnr < BLOCKS - 1 ? &block[seqnr] : NULL; }
static struct canodeblock *big_NewAnodeBlock(ULONG seqnr, globaldata *g) { (void)g; return seqnr == BLOCKS - 1 ? &block[seqnr] : NULL; }
static BOOL MakeBlockDirty(struct cachedblock *b, globaldata *g) { (void)g; dirty = (struct canodeblock *)b; return TRUE; }

#include "gen/AllocAnode.c"

/* the anodes of blocks 0 and 1 in use but slot of block seqnr; seqnr 2: none free */
static void run(int split, int connect, ULONG seqnr, int slot)
{
	static struct canodeblock before[BLOCKS];
	globaldata g = { .anodesplitmode = split };
	ULONG bitmap = ~0u, nr, want = split ? seqnr << 16 | slot : seqnr * APB + slot;
	ULONG from = split ? seqnr % 2 << 16 | 7 : seqnr % 2 * APB + 7;

	memset(block, 0, sizeof(block));
	memset(block, 0x11, 2 * sizeof(block[0]));
	if (seqnr < 2)
		memset(&block[seqnr].blk.nodes[slot], 0, sizeof(struct anode));
	memcpy(before, block, sizeof(block));
	before[seqnr].blk.nodes[slot].blocknr = 0xffffffff;
	andata.anblkbitmap = &bitmap;
	andata.anblkbitmapsize = sizeof(bitmap);
	andata.anodesperblock = andata.reserved = APB;
	andata.curranseqnr = 0;
	andata.maxanseqnr = 1;
	dirty = NULL;
	nr = AllocAnode(connect ? from : 0, &g);
	CHECK(nr == want && !memcmp(before, block, sizeof(block)) && dirty == &block[seqnr],
		  "split %d, connect %d, free anode %d of block %u: got %#x, want %#x", split, connect, slot, seqnr, nr, want);
}

int main(void)
{
	static const int slots[] = { 0, 40, APB - 1 };
	int split, connect, i;

	for (split = 0; split < 2; split++)
		for (connect = 0; connect < 2; connect++)
		{
			for (i = 0; i < 3; i++)
			{
				run(split, connect, 0, slots[i]);
				run(split, connect, 1, slots[i]);
			}
			run(split, connect, 2, 0);
		}

	if (fails) { printf("allocanode_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: AllocAnode returns the free anode, also on volumes without split anodes\n");
	return 0;
}
