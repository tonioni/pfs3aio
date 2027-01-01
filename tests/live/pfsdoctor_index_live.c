/* LIVE @src pfsdoctor/fullscan.c @func BuildIndexBlock @func BuildBitmapBlock @func fs_AllocResBlock @src pfsdoctor/standardscan.c @func LostBlock @func ReadFront @func OnlyIdLost @func RepairAnodeTree @func RepairIndexBlock @func KeepAnodes @func RepairAnodeBlock @func InitAnodeBitmap @func RepairBitmapTree @func RepairBitmapBlock
 *
 * REPAIR rebuilds a missing anode tree block from the blocks it finds to
 * index. A slot that was empty (a corrupt anode number asked for a block
 * that never existed) with nothing found builds nothing, so no empty
 * superblock joins the tree; with one child found the block is built with
 * it. The same goes for a slot that was in use; only a bitmap index block is
 * built empty (its blocks follow).
 * The anode bitmap of a last superblock without any index block covers one
 * index block, not a size taken from the block header in front of the index.
 * The bitmap tree has as many index blocks as the handler gives the volume,
 * and a lost bitmap block is built with no block free.
 * An anode or index block that lost only its id gets it back in place and
 * no older copy is searched; a block with a datestamp the rootblock does not
 * know, a wrong seqnr or the id of another kind of block gets the backup.
 * An anode block with a seqnr above 0xffff, which none can ever have had,
 * keeps its place and gets its own back; with one the index just has no block
 * for now it can be an old block where a write got lost, and is searched.
 * The block written back carries its id, and an empty slot is not taken for
 * a block. A lost block with nothing to index counts as repaired: its slot is
 * emptied, and REPAIR checks the volume once more. The slot of a block that was
 * built stays in use: the anode bitmap is sized by the slots, and files with
 * anodes behind its end would be cut. The older copy of an index block or a
 * superblock names older blocks: its slots are looked up anew. A block in its place
 * can be an older copy too: those of the extension and of each index block are
 * looked at before the blocks they name are checked (RenewSlots).
 * One sector that cannot be read does not end REPAIR: the block is lost, also when
 * its id is in a sector that can. CHECK ends with the error. Of an anode block the
 * anodes in front of the bad sector are kept: whole ones only, in the backup, which
 * has older ones, or in the place of the block when there is none and the disk takes
 * it back. A newer copy is taken as it is. A new block does not get a free one that
 * the disk does not take.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int32_t int32; typedef int error_t;
enum { e_none, e_remove, e_empty, e_not_found, e_out_of_memory, e_fatal_error, e_block_outside_reserved, e_number_error, e_read_error };
enum mode { check = 0, info, build, repair, search, unformat, done };	/* doctor.h */
#define SIZEOF_RESBLOCK 1024
#define INDEX_PER_BLOCK ((rbl->reserved_blksize - 3*4) / sizeof(LONG))
#define LONGS_PER_BMB ((rbl->reserved_blksize/4)-3)
#define ANODES_PER_BLOCK ((rbl->reserved_blksize - 4*4) / sizeof(anode_t))
typedef void reservedblock_t;
typedef struct { uint32 blocknr; enum mode mode; void *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; indexblock_t *data; } c_indexblock_t;
typedef struct { uint32 blocknr; enum mode mode; extensionblock_t *data; } c_extensionblock_t;
typedef struct { uint32 blocknr; enum mode mode; anodeblock_t *data; } c_anodeblock_t;
typedef struct { uint32 blocknr; enum mode mode; bitmapblock_t *data; } c_bitmapblock_t;
typedef struct buildblock { struct buildblock *next, *prev; cachedblock_t b; } buildblock_t;
typedef struct { uint32 blocknr, datestamp; } scanelement_t;
typedef struct { uint32 start, stop, step, lwsize, map[2]; } bitmap_t;

static rootblock_t root, *rbl = &root;
static extensionblock_t rextdata;
static c_extensionblock_t rext = { 0, check, &rextdata };
static enum mode mode = repair;
static struct { enum { syntax } stage; } ss;
static bool aborting;
static char bericht[256];
static uint8 disk[SIZEOF_RESBLOCK];		/* what a read of any block returns */
static uint32 child, builds, stop;
static error_t readerr;		/* what a read returns (0 = the block in disk[]) */
static indexblock_t *built;

/* as vol_GetBlock: the block number is set only by a read that works */
static uint32 backup, searches;	/* the older copy a search finds, and how often it was asked */
static indexblock_t *copy;		/* what a read of that one returns, if not the same */
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	bool old = copy && nr == backup;

	if (readerr && !old)
	{
		if (readerr == e_read_error)
			memcpy(b->data, disk, 512);		/* the sector before the bad one */
		return readerr;
	}
	b->blocknr = nr; b->mode = check;
	memcpy(b->data, old ? (uint8 *)copy : disk, SIZEOF_RESBLOCK);
	return e_none;
}
static uint32 writes;
static uint16 wid;		/* the id of the block written last */
static uint32 wseq;		/* and its seqnr */
static anodeblock_t *wblock;	/* and all of it */
static uint32 wnr;		/* and its place: a bad sector in block 300 can be read again after a write */
static error_t writeblock(cachedblock_t *b)
{
	static uint8 last[SIZEOF_RESBLOCK];

	writes++; wid = *(uint16 *)b->data; wseq = ((anodeblock_t *)b->data)->seqnr; wnr = b->blocknr;
	wblock = memcpy(last, b->data, SIZEOF_RESBLOCK);
	if (readerr == e_read_error && wnr == 300)
	{
		memcpy(disk, last, SIZEOF_RESBLOCK);
		readerr = e_none;
	}
	return e_none;
}
/* the first sector of block 300 can be read, the second only without readerr */
static error_t c_GetBlock(uint8 *data, uint32 nr, uint32 bytes) { if (readerr && nr != 300) return readerr; memcpy(data, disk + (nr - 300) * 512, bytes); return e_none; }
static uint32 c_GetFront(uint8 *data, uint32 nr) { return 0; }
static void UpdateCache(void) { }
static struct { uint32 dead, nr, bytes; } clear;	/* a block the disk does not take, and what was cleared last */
static bool c_ClearBlock(uint32 nr, uint32 bytes) { clear.nr = nr; clear.bytes = bytes; return nr != clear.dead; }
static void status(int l, char *t, uint32 n) { (void)l; (void)t; (void)n; }
static void progress(int l, long n) { (void)l; (void)n; }
static void showmsg(char *t, ...) { (void)t; }
static struct {
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *);
	void (*status)(int, char *, uint32); void (*progress)(int, long); void (*showmsg)(char *, ...);
	uint32 blocksize; bitmap_t *anodebitmap; uint32 firstblock, lastblock; bitmap_t *resbitmap; uint32 rescluster;
} volume = { getblock, writeblock, status, progress, showmsg, 512, NULL };
#define pfscalloc calloc
#define pfsmalloc malloc
#define pfsfree free
static void adderror(char *t, ...) { (void)t; }
static char *fixed = "";	/* the repair reported last */
static void fixederror(char *t) { fixed = t; }
static void enterblock(uint32 b) { (void)b; }
static void exitblock(void) { }
static void ResBlockUsed(uint32 b) { (void)b; }
static cachedblock_t *GetBuildBlock(uint16 t, uint32 s) { (void)t; (void)s; return NULL; }
static struct { int calls; uint16 id; uint32 block, seqnr; } renewed;	/* what RenewIndex was asked for */
static void RenewIndex(uint16 id, uint32 nr, uint32 seqnr) { renewed.calls++; renewed.id = id; renewed.block = nr; renewed.seqnr = seqnr; }
static uint32 SearchBlock(uint16 t, uint32 s, uint32 l, uint32 d, uint32 a, uint32 p) { (void)t; (void)s; (void)l; (void)d; (void)a; (void)p; searches++; return backup; }
static void SearchBlocks(scanelement_t el[], uint32 lo, uint32 hi, uint32 a, uint32 b, uint16 t) { (void)lo; (void)hi; (void)a; (void)b; (void)t; if (child) el[3].blocknr = child; }
static void AddBuildBlockNode(char *n, struct buildblock *bbl) { (void)n; builds++; built = bbl->b.data; }
static struct { uint32 block, seqnr; } checked;		/* the block a slot named, and its number, when it was checked last */
static error_t repairchild(uint32 *b, uint32 s) { checked.block = *b; checked.seqnr = s; return e_none; }
static error_t RepairSuperIndex(uint32 *b, uint32 s) { return repairchild(b, s); }
static error_t RepairAnodeIndex(uint32 *b, uint32 s) { return repairchild(b, s); }
static struct { uint32 newer, block, n, base; uint16 id; } looked;	/* what RenewSlots was asked for; newer: it gives that to slot 1 */
static void RenewSlots(cachedblock_t *index, uint16 id, uint32 *slots, uint32 n, uint32 base)
{
	looked.block = index->blocknr; looked.id = id; looked.n = n; looked.base = base;
	if (looked.newer)
		slots[1] = looked.newer;
}
static struct { int calls; uint32 block, offset; } filled;	/* what FillHole was asked for */
static void FillHole(c_anodeblock_t *blk, uint32 offset) { filled.calls++; filled.block = blk->blocknr; filled.offset = offset; }
static void KillAnodeBitmap(void) { }
static error_t AnodeUsed(uint32 n) { (void)n; return e_none; }
static bitmap_t *bg_InitBitmap(uint32 a, uint32 b, uint32 c) { static bitmap_t bm; (void)a; (void)c; stop = b; return &bm; }
static error_t GetResBlock(cachedblock_t *b, uint16 t, uint32 s, bool fix) { (void)t; (void)s; (void)fix; return getblock(b, 100); }
error_t BuildIndexBlock(c_indexblock_t *blk, uint16 bloktype, uint32 seqnr, bool needchild);
#define ROOTBLOCK 2
static error_t c_WriteBlock(uint8 *d, uint32 b, uint32 n) { (void)d; (void)b; (void)n; return e_none; }
static uint32 bmindexes;
static error_t RepairBitmapIndex(uint32 *b, uint32 s) { (void)b; (void)s; bmindexes++; return e_none; }

#include "gen/LostBlock.c"
#include "gen/ReadFront.c"
#include "gen/OnlyIdLost.c"
#include "gen/RepairAnodeTree.c"
#include "gen/RepairBitmapTree.c"
#include "gen/BuildBitmapBlock.c"
#include "gen/RepairBitmapBlock.c"
#include "gen/BuildIndexBlock.c"
#include "gen/fs_AllocResBlock.c"
#include "gen/RepairIndexBlock.c"
#include "gen/KeepAnodes.c"
#include "gen/RepairAnodeBlock.c"
#include "gen/InitAnodeBitmap.c"

/* REPAIR of superblock slot 1 holding 'slot', a read giving no superblock there */
static error_t repairslot(uint32 slot, uint32 found)
{
	memset(disk, 0, sizeof(disk));
	child = found;
	builds = 0;
	return RepairIndexBlock(SBLKID, repairchild, &slot, 1);
}

int main(void)
{
	indexblock_t *sb = (indexblock_t *)disk;
	uint32 nr;
	error_t e;

	root.reserved_blksize = 1024;
	root.datestamp = 9;

	e = repairslot(0, 0);
	CHECK(e != e_none && !builds && !*fixed, "empty slot, nothing to index: no block built, nothing fixed (error %d, built %u)", e, builds);
	e = repairslot(0, 500);
	CHECK(e == e_none && builds == 1 && built->id == SBLKID && built->seqnr == 1 && built->index[3] == 500,
		  "empty slot, one index block found: superblock built with it (built %u, index[3] %d)", builds, built->index[3]);
	e = repairslot(777, 0);
	CHECK(e == e_not_found && !builds && !strcmp(fixed, "No replacement found - removing block"),
		  "slot leading to another block, nothing to index: no block built, a repair (error %d, built %u, %s)", e, builds, fixed);
	nr = 777;
	e = RepairIndexBlock(BMIBLKID, repairchild, &nr, 1);
	CHECK(e == e_none && builds == 1 && built->id == BMIBLKID && !nr, "the same for a bitmap index block: built empty (error %d, built %u, slot %u)", e, builds, nr);
	memset(disk, 0, sizeof(disk));
	child = 500; builds = 0; nr = 777;
	e = RepairIndexBlock(IBLKID, repairchild, &nr, 1);
	CHECK(e == e_none && builds == 1 && nr == 777, "a built anode index block: its slot stays in use, the anode bitmap covers it (error %d, built %u, slot %u)", e, builds, nr);

	readerr = e_block_outside_reserved;
	e = repairslot(777, 0);
	CHECK(e == e_not_found && !builds && !strcmp(fixed, "No replacement found - removing block"),
		  "slot outside the reserved area, nothing to index: no block built, a repair (error %d, built %u, %s)", e, builds, fixed);
	e = repairslot(777, 500);
	CHECK(e == e_none && builds == 1 && built->index[3] == 500, "slot outside the reserved area, one found: built with it (built %u)", builds);
	mode = check;
	e = repairslot(777, 500);
	CHECK(e == e_block_outside_reserved && !builds, "check: a slot outside the reserved area is an error, nothing built (error %d)", e);
	mode = repair;
	readerr = e_none;

	{	/* RepairAnodeBlock: SearchBlock finds no backup */
		anodeblock_t *ab = (anodeblock_t *)disk;

		memset(disk, 0, sizeof(disk));
		ab->id = DBLKID; ab->seqnr = 7;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 300 && writes == 1 && wid == ABLKID && !strcmp(fixed, "Anode block id restored"),
			  "anode block with only its id lost: id restored (error %d, block %u, writes %u, id %x)", e, nr, writes, wid);
		ab->seqnr = 8;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_remove && !writes, "anode block with a wrong seqnr: removed (error %d, writes %u)", e, writes);
		readerr = e_block_outside_reserved;
		nr = 300000; writes = 0;
		e = RepairAnodeBlock(&nr, 0);
		CHECK(e == e_remove && !writes, "anode block 0 outside the reserved area: removed, nothing written (error %d, writes %u)", e, writes);
		readerr = e_none;
		nr = 0; writes = 0;
		e = RepairAnodeBlock(&nr, 0);
		CHECK(e == e_remove && !writes, "empty slot of anode block 0, nothing found: not taken for a block (error %d, writes %u)", e, writes);

		/* an older copy of the block is on the disk (the rootblock's datestamp is 9) */
		backup = 14;
		ab->id = 0; ab->seqnr = 7; ab->datestamp = 4;
		nr = 300; writes = searches = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 300 && writes == 1 && !searches && wid == ABLKID,
			  "id lost, block of an update the rootblock knows: restored in place, no backup (block %u, writes %u, searches %u)", nr, writes, searches);
		ab->datestamp = 9;
		nr = 300; writes = searches = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 300 && writes == 1 && !searches,
			  "id lost, block of the last update: restored in place (block %u, writes %u, searches %u)", nr, writes, searches);
		ab->datestamp = 10;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 14 && !writes, "id lost, datestamp after the rootblock's: the backup (block %u, writes %u)", nr, writes);
		ab->datestamp = 0;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 14 && !writes, "id lost, no datestamp: the backup (block %u, writes %u)", nr, writes);
		ab->seqnr = 8; ab->datestamp = 4;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 14 && !writes, "wrong seqnr: the backup (block %u, writes %u)", nr, writes);
		ab->id = ABLKID;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 14 && !writes, "the seqnr of another anode block, maybe a copy of it: the backup (block %u, writes %u)", nr, writes);
		ab->seqnr = 500;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 14 && !writes, "a seqnr without a block now, maybe an old one: the backup (block %u, writes %u)", nr, writes);
		backup = 0;
		nr = 300;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_remove && !writes, "the same without a backup: removed, its anodes would lead to blocks of other files (error %d, writes %u)", e, writes);
		backup = 14;
		ab->seqnr = 0xffff;
		nr = 300;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 14 && !writes, "the last seqnr there is: the backup (block %u, writes %u)", nr, writes);
		ab->seqnr = 0x10000;
		nr = 300; searches = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 300 && writes == 1 && !searches && wid == ABLKID && wseq == 7,
			  "a seqnr no block can have had: restored in place (block %u, writes %u, seqnr %u)", nr, writes, wseq);

		/* a block with the right number can have old data in a part of it */
		ab->id = ABLKID; ab->seqnr = 7;
		nr = 300; filled.calls = 0;
		e = RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 300 && filled.calls == 1 && filled.block == 300 && filled.offset == ANODES_PER_BLOCK,
			  "a right block: looked at for lost parts (%d times, block %u, offset %u)", filled.calls, filled.block, filled.offset);
		mode = check;
		e = RepairAnodeBlock(&nr, 7);
		mode = repair;
		ab->seqnr = 8;
		RepairAnodeBlock(&nr, 7);
		CHECK(e == e_none && nr == 14 && filled.calls == 1, "not in CHECK, nor one that the backup replaces (%d times)", filled.calls);
		{
			static const uint16 ids[] = { DBLKID, IBLKID, BMBLKID, BMIBLKID, DELDIRID, EXTENSIONID, SBLKID };
			unsigned i;

			ab->seqnr = 7;
			for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
			{
				ab->id = ids[i];
				nr = 300; writes = 0;
				e = RepairAnodeBlock(&nr, 7);
				CHECK(e == e_none && nr == 14 && !writes, "the id %x of another kind of block: the backup (block %u, writes %u)", ids[i], nr, writes);
			}
		}

		/* the same for a superblock: its index is kept, nothing is searched or built.
		 * With the id of another kind of block it is searched (no backup here: the
		 * mock's would be found again for the block it names) and built anew */
		backup = 0;
		memset(disk, 0, sizeof(disk));
		sb->seqnr = 1; sb->datestamp = 4; sb->index[3] = 500;
		nr = 300; writes = searches = builds = 0;
		e = RepairIndexBlock(SBLKID, repairchild, &nr, 1);
		CHECK(e == e_none && nr == 300 && writes == 1 && !searches && !builds && wid == SBLKID && !strcmp(fixed, "Index block id restored"),
			  "superblock with only its id lost: restored in place (block %u, writes %u, searches %u, built %u, id %x)", nr, writes, searches, builds, wid);
		sb->seqnr = 2;
		nr = 300; writes = searches = builds = 0;
		e = RepairIndexBlock(SBLKID, repairchild, &nr, 1);
		CHECK(e == e_none && !writes && searches == 1 && builds == 1,
			  "superblock with its id lost and a wrong seqnr: searched and built (writes %u, searches %u, built %u)", writes, searches, builds);
		sb->seqnr = 1; sb->id = ABLKID;
		nr = 300; writes = searches = builds = 0;
		e = RepairIndexBlock(SBLKID, repairchild, &nr, 1);
		CHECK(e == e_none && !writes && searches == 1 && builds == 1,
			  "superblock with the id of an anode block: searched and built (writes %u, searches %u, built %u)", writes, searches, builds);
	}

	{	/* the older copy of index block 2 of each kind: its slots are looked up anew */
		static const uint16 kind[] = { SBLKID, IBLKID, BMIBLKID };
		static uint32 good[SIZEOF_RESBLOCK / 4];
		int i;

		memset(disk, 0, sizeof(disk));
		backup = 14;
		copy = (indexblock_t *)good; copy->seqnr = 2;
		for (i = 0; i < 3; i++)
		{
			copy->id = kind[i];
			memset(&renewed, 0, sizeof(renewed));
			nr = 300;
			e = RepairIndexBlock(kind[i], repairchild, &nr, 2);
			CHECK(e == e_none && nr == 14 && renewed.calls == 1 && renewed.id == kind[i] && renewed.block == 14 && renewed.seqnr == 2,
				  "backup of index block %x: taken, slots of block %u (%x, %u) looked up %d times", kind[i], renewed.block, renewed.id, renewed.seqnr, renewed.calls);
		}
		/* the slots are looked at first: slot 1 names another block by the time it is checked */
		copy = NULL;
		looked.newer = 600;
		for (i = 0; i < 3; i++)
		{
			static const uint16 child[] = { IBLKID, ABLKID, BMBLKID };

			((indexblock_t *)disk)->id = kind[i];
			((indexblock_t *)disk)->seqnr = 2;
			((indexblock_t *)disk)->index[1] = 500;
			nr = 300;
			e = RepairIndexBlock(kind[i], repairchild, &nr, 2);
			CHECK(e == e_none && looked.block == 300 && looked.id == child[i] && looked.n == 253 && looked.base == 2 * 253 && checked.block == 600 && checked.seqnr == 2 * 253 + 1,
				  "index block %x: %u slots of block %u looked at for blocks %x from %u on, then block %u checked as number %u", kind[i], looked.n, looked.block, looked.id, looked.base, checked.block, checked.seqnr);
		}
		rext.blocknr = 100;
		root.options = MODE_SUPERINDEX;
		rextdata.superindex[1] = 500;
		e = RepairAnodeTree();
		CHECK(e == e_none && looked.block == 100 && looked.id == SBLKID && looked.n == MAXSUPER + 1 && !looked.base && checked.block == 600 && checked.seqnr == 1,
			  "extension: %u slots of block %u looked at for blocks %x from %u on, then block %u checked as number %u", looked.n, looked.block, looked.id, looked.base, checked.block, checked.seqnr);
		root.options = 0;
		rextdata.superindex[1] = looked.newer = 0;
		copy = (indexblock_t *)good;

		/* the second sector of the block cannot be read, the first has the right id */
		readerr = e_read_error;
		for (i = 0; i < 3; i++)
		{
			((indexblock_t *)disk)->id = copy->id = kind[i];
			((indexblock_t *)disk)->seqnr = 2;
			nr = 300;
			e = RepairIndexBlock(kind[i], repairchild, &nr, 2);
			CHECK(e == e_none && nr == 14, "bad sector in index block %x: the backup (error %d, block %u)", kind[i], e, nr);
		}
		/* an anode block of 84: 41 of them end in front of the second sector */
		for (i = 0; i < 4; i++)
		{
			static const char *const what[] = { "with a backup", "without one", "the number of another block", "with a newer copy" };
			anodeblock_t *now = (anodeblock_t *)disk, *old = (anodeblock_t *)good;
			uint32 j;

			for (j = 0; j < 84; j++)
			{
				now->nodes[j].clustersize = now->nodes[j].blocknr = 1000 + j;
				old->nodes[j].clustersize = old->nodes[j].blocknr = 2000 + j;
			}
			now->id = old->id = ABLKID;
			now->seqnr = i == 2 ? 3 : 2;
			now->datestamp = 5; old->datestamp = i == 3 ? 6 : 4;
			backup = i == 1 ? 0 : 14;
			readerr = e_read_error;
			nr = 300; writes = 0;
			e = RepairAnodeBlock(&nr, 2);
			for (j = 0; i < 2 && j < 84 && wblock->nodes[j].blocknr == (j < 41 ? 1000 + j : i ? 0 : 2000 + j) &&
				 wblock->nodes[j].clustersize == wblock->nodes[j].blocknr; j++);
			CHECK(e == e_none && nr == (i == 1 ? 300 : 14) && writes == (i < 2) && (i >= 2 || (wnr == nr && wid == ABLKID && wseq == 2 && j == 84)),
				  "bad sector in an anode block, %s: error %d, block %u, writes %u to %u, right up to anode %u", what[i], e, nr, writes, wnr, j);
			CHECK(i == 1 ? clear.nr == 301 && clear.bytes == 512 : !clear.nr, "the same, %s: %u bytes cleared from block %u on", what[i], clear.bytes, clear.nr);
			clear.nr = 0;
		}
		backup = 0;
		clear.dead = 301;
		readerr = e_read_error;
		nr = 300; writes = 0;
		e = RepairAnodeBlock(&nr, 2);
		CHECK(e == e_remove && !writes, "the same, without one on a disk that does not take it back: removed (error %d, writes %u)", e, writes);
		backup = 14;
		readerr = e_read_error;
		((bitmapblock_t *)disk)->seqnr = 2;
		((bitmapblock_t *)disk)->id = copy->id = BMBLKID;
		nr = 300;
		e = RepairBitmapBlock(&nr, 2);
		CHECK(e == e_none && nr == 14, "bad sector in a bitmap block: the backup (error %d, block %u)", e, nr);
		backup = 0; copy = NULL;
		builds = 0;
		e = RepairBitmapBlock(&nr, 2);
		CHECK(e == e_none && builds == 1, "the same without a backup: built (error %d, built %u)", e, builds);
		mode = check;
		nr = 300;
		e = RepairIndexBlock(IBLKID, repairchild, &nr, 2);
		CHECK(e == e_read_error && nr == 300, "check: the error (%d, block %u)", e, nr);
		mode = repair;
		readerr = e_none;
	}

	root.options = MODE_SUPERINDEX;
	rextdata.superindex[0] = 100;
	memset(disk, 0, sizeof(disk));
	sb->id = SBLKID; sb->datestamp = 9;
	InitAnodeBitmap();
	CHECK(stop == INDEX_PER_BLOCK * ANODES_PER_BLOCK - 1,
		  "superblock without index blocks: anode bitmap of one index block (stop %u)", stop);
	sb->index[0] = sb->index[1] = sb->index[2] = 200;
	InitAnodeBitmap();
	CHECK(stop == 3 * INDEX_PER_BLOCK * ANODES_PER_BLOCK - 1, "superblock with 3 index blocks: 3 covered (stop %u)", stop);

	{
		c_bitmapblock_t bmb = { 0 };
		uint32 i, used = 0;

		/* data blocks behind lastreserved, one bitmap index block maps 253 * 253 * 32 */
		root.lastreserved = 1001;
		volume.firstblock = 5000;
		volume.lastblock = volume.firstblock + 1001 + 253 * 253 * 32;
		RepairBitmapTree();
		CHECK(bmindexes == 1, "one full bitmap index block: %u checked", bmindexes);
		volume.lastblock++;
		bmindexes = 0;
		RepairBitmapTree();
		CHECK(bmindexes == 2, "one data block more: %u checked", bmindexes);

		BuildBitmapBlock(&bmb, 7);
		for (i = 0; i < LONGS_PER_BMB; i++)
			used += !bmb.data->bitmap[i];
		CHECK(used == 253 && bmb.data->id == BMBLKID && bmb.data->seqnr == 7, "built bitmap block: %u of 253 longs in use", used);
	}

	{	/* the partition starts with block 5000, the free blocks are 10 + 1 * 2 and 10 + 33 * 2 */
		static bitmap_t bm = { 0, 0, 0, 2, { 0x40000000, 0x40000000 } };

		root.firstreserved = 10;
		volume.resbitmap = &bm;
		volume.rescluster = 2;
		clear.dead = 5012;
		nr = fs_AllocResBlock();
		CHECK(nr == 76 && clear.nr == 5076 && clear.bytes == SIZEOF_RESBLOCK && !bm.map[0] && !bm.map[1],
			  "a free block the disk does not take: the next one (%u, %u bytes cleared from block %u on)", nr, clear.bytes, clear.nr);
		nr = fs_AllocResBlock();
		CHECK(!nr, "and none after the last (%u)", nr);
	}

	if (fails) { printf("pfsdoctor_index_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor builds no anode tree block with nothing to index\n");
	return 0;
}
