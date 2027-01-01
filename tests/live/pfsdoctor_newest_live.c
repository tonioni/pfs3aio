/* LIVE @src pfsdoctor/standardscan.c @func ResBitFree @func IsRextOf @func WrongRext @func ReadRootCluster @func WasFree @func NewestOf @func FindNewest @func NewestBlocks @func RenewIndex @func OnlyIdLost @func NewestChild @func RenewSlots
 *
 * The backup of an index block, a superblock or the extension is an older copy
 * and names older blocks: files would go back to what they were. Its slots get
 * the newest block with their number that the rootblock knows: in use in the
 * reserved bitmap behind the rootblock, and not newer than the rootblock. A block
 * of an update that never committed can carry the datestamp of a later one, and
 * is free there. So without that bitmap an index block stays as it is, while the
 * extension goes by the datestamps. A slot whose block nothing replaces stays.
 * The backup is written once, only when a slot changed, and is on the disk before
 * the caller names it: REPAIR can be cut off right there.
 * The backup of the extension can be of such an update itself, with the date of the
 * rootblock: then what is in use counts, though it is older.
 * When the index block is lost as well, the backup of the superblock names an
 * older copy of it, free in that bitmap: the slots of that copy are looked up
 * too (RenewIndex). So are those of each index block that a slot gets: when the drive
 * loses a write of many blocks the newest one left is an older copy, with places that
 * are all in use. A bitmap in which the extension of the rootblock in front of it
 * is free is of another commit, as after a torn root write, and counts for none. But
 * when no extension of the date of the rootblock is there and one in use has it, only
 * the number in the rootblock is damaged (WrongRext).
 *
 * An index block in its place can be an older copy too, whole or in one of its
 * sectors, when the disk lost a write, or hold something else (RenewSlots). It is
 * looked at only when a slot names no block of the reserved area, or one that was
 * free, or when a block in use that it should name is newer: an older copy can name
 * places that are all in use, and all behind the blocks of anodes made since would be lost.
 * The reserved area is read once for that. A block that is not older than the one found stays, though the bitmap has
 * it free: the write lost can be that of the bitmap. So does one that lost only its
 * id, one with a bad sector when there is no other, and any right one when the
 * bitmap is not known. Whatever else a slot names goes. Older blocks of the bitmap
 * are as good as those of today.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_read_error };
enum mode { check, info, build, repair };	/* doctor.h */
#define ROOTBLOCK 2
#define SIZEOF_RESBLOCK 1024
#define LONGS 253
#define LONGS_PER_BMB LONGS
#define MAXINDEXNR 260
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
typedef union { uint16 id; indexblock_t indexblock; extensionblock_t extensionblock; uint8 b[SIZEOF_RESBLOCK]; } reservedblock_t;
typedef struct { uint32 blocknr; enum mode mode; reservedblock_t *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; indexblock_t *data; } c_indexblock_t;

static rootblock_t root, *rbl = &root;
static enum mode mode = repair;
static struct { ULONG datestamp; } ext = { 8 };
static struct { __typeof__(ext) *data; } rext = { &ext };
static struct { int pass; bitmapblock_t *committed; uint32 nbits, *newest; } ss = { 1 };
static char bericht[256];
static uint8 disk[256 * 512];
static uint32 bad;		/* a block with a bad sector */
static int reads;
static error_t c_GetBlock(uint8 *d, uint32 nr, uint32 n) { memcpy(d, disk + nr * 512, n); return e_none; }
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	reads++;
	if (nr == bad)
		return e_read_error;
	b->blocknr = nr;
	memcpy(b->data, disk + nr * 512, SIZEOF_RESBLOCK);
	return e_none;
}
static cachedblock_t *written;
static int writes, flushed, reports, buffers;	/* flushed: so many writes are on the disk */
static error_t writeblock(cachedblock_t *b) { writes++; written = b; if (b->blocknr != 80) memcpy(disk + b->blocknr * 512, b->data, SIZEOF_RESBLOCK); return e_none; }
static void UpdateCache(void) { flushed = writes; }
static void progress(int level, long n) { }
static struct {
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); void (*progress)(int, long); uint32 blocksize, rescluster, firstblock;
} volume = { getblock, writeblock, progress, 512, 2, 0 };
static void fixederror(char *t, ...) { (void)t; reports++; }
static void *pfscalloc(size_t n, size_t s) { buffers++; return calloc(n, s); }
static void pfsfree(void *p) { buffers--; free(p); }

#include "gen/ResBitFree.c"
#include "gen/IsRextOf.c"
#include "gen/WrongRext.c"
#include "gen/ReadRootCluster.c"
#include "gen/WasFree.c"
#include "gen/OnlyIdLost.c"
static void RenewIndex(uint16 id, uint32 nr, uint32 seqnr);
#include "gen/NewestOf.c"
#include "gen/FindNewest.c"
#include "gen/NewestBlocks.c"
#include "gen/RenewIndex.c"
#include "gen/NewestChild.c"
#include "gen/RenewSlots.c"

static bitmapblock_t *const bitmap = (bitmapblock_t *)(disk + ROOTBLOCK * 512 + 512);
static void put(uint32 nr, uint16 id, uint32 seqnr, uint32 datestamp, bool inuse)
{
	indexblock_t *b = (indexblock_t *)(disk + nr * 512);
	uint32 pos = (nr - 2) / 2;

	b->id = id; b->seqnr = seqnr; b->datestamp = datestamp;
	if (inuse)
		bitmap->bitmap[pos / 32] &= ~(0x80000000u >> (pos % 32));
	else
		bitmap->bitmap[pos / 32] |= 0x80000000u >> (pos % 32);
}

/* what mainStandardScan does before the first repair */
static void start(void)
{
	ss.committed = (bitmapblock_t *)(ReadRootCluster(&ss.nbits) + 1);
	ss.newest = NULL;
	buffers = writes = reports = reads = 0;
}

/* index block 1, for the anode blocks 253 to 505, in its place in block 40 */
static void inplace(void)
{
	static const struct { uint32 slot, want; const char *what; } t[] = {
		{ 10, 10, "the newest" },
		{ 12, 22, "an older copy" },
		{ 14, 14, "the newest, free only because the write of the bitmap got lost, in which an older one is in use" },
		{ 300000, 26, "outside the reserved area" },
		{ 0xffffffff, 0, "outside, and no such block" },
		{ 10, 28, "the block of another number" },
		{ 30, 0, "a directory block, and no such block" },
		{ 32, 32, "a bad sector, and no other" },
		{ 32, 34, "a bad sector, but another one is in use" },
		{ 36, 36, "only its id is lost" },
		{ 0, 38, "an anode block made since" },
		{ 0, 0, "one that went, an older copy of it is left" },
		{ 44, 44, "an older copy, and no other" },
		{ 50, 48, "in use, but another one in use is newer" },
		{ 52, 0, "an index block of that number, and no such anode block" },
	};
	enum { N = sizeof(t) / sizeof(t[0]) };
	static reservedblock_t place;
	cachedblock_t index = { 40, check, &place };
	uint32 *slot = (uint32 *)place.indexblock.index;
	unsigned i, changed = 0;

	memset(disk, 0, sizeof(disk));
	memset(bitmap, 0xff, 512);
	bitmap->id = BMBLKID;
	put(10, ABLKID, 253, 9, true);
	put(12, ABLKID, 254, 5, false); put(22, ABLKID, 254, 9, true);
	put(14, ABLKID, 255, 9, false); put(24, ABLKID, 255, 5, true);
	put(26, ABLKID, 256, 9, true);
	put(28, ABLKID, 258, 9, true);
	put(30, DBLKID, 0, 9, true);
	put(32, ABLKID, 260, 9, true);
	put(34, ABLKID, 261, 9, true);
	put(36, 0, 262, 9, true);
	put(38, ABLKID, 263, 9, true);
	put(42, ABLKID, 264, 5, false);
	put(44, ABLKID, 265, 5, false);
	put(48, ABLKID, 266, 9, true); put(50, ABLKID, 266, 5, true);
	put(52, IBLKID, 267, 11, true);
	put(46, ABLKID, 505, 9, true);
	put(62, ABLKID, 300, 21, true);		/* newer than the rootblock */
	put(64, ABLKID, 6, 15, true);		/* of index block 0 */
	bad = 32;
	start();

	/* nothing to look at: the area is read once, for the dates of what is in use */
	slot[0] = 10; slot[7] = 32; slot[252] = 46;
	place.indexblock.datestamp = 9;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	i = reads;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	CHECK(i == 16 && reads == 16 && !writes && slot[0] == 10 && !slot[1], "index block in its place, all its blocks in use, none newer: not looked at (%d reads, %d writes)", reads, writes);
	/* one that it should name is newer: an older copy, though all it names is in use */
	place.indexblock.datestamp = 8;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	CHECK(slot[0] == 10 && slot[1] == 22 && slot[7] == 32 && slot[252] == 46 && writes == 1, "an index block older than a block in use: its slots get those (%u, %u, %u)", slot[1], slot[7], slot[252]);
	memset(slot, 0, LONGS * 4);
	place.indexblock.datestamp = 10;
	RenewSlots(&index, IBLKID, slot, LONGS, LONGS);
	CHECK(slot[14] == 52, "a superblock older than an index block in use (%u)", slot[14]);
	memset(&place, 0, sizeof(place));
	slot[252] = 46;
	reads = writes = reports = buffers = 0;

	for (i = 0; i < N; i++)
		slot[i] = t[i].slot;
	mode = check;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	mode = repair; ss.pass = 2;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	ss.pass = 1; index.mode = build;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	index.mode = check;
	CHECK(!reads && !writes && slot[1] == 12, "CHECK, a later pass, a block REPAIR built: nothing done (%d reads, slot 1: %u)", reads, slot[1]);

	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	for (i = 0; i < N; i++)
	{
		CHECK(slot[i] == t[i].want, "index block in its place, %s: %u, not %u", t[i].what, slot[i], t[i].want);
		changed += t[i].slot != t[i].want;
	}
	CHECK(slot[252] == 46 && !slot[N], "the last slot stays, an empty one behind the others too (%u, %u)", slot[252], slot[N]);
	CHECK(writes == 1 && written == &index && reports == changed && !buffers, "written once, %d of %u changes reported, all memory back (%d, %d)", reports, changed, writes, buffers);

	/* a single older copy is enough to look; slot 2 has its newest block, which the bitmap has free */
	writes = 0;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	CHECK(!writes, "nothing to change: not written (%d)", writes);
	memset(slot, 0, LONGS * 4);
	slot[0] = 10; slot[1] = 12;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	CHECK(slot[0] == 10 && slot[1] == 22, "one slot with an older copy: it gets the newest (%u, %u)", slot[0], slot[1]);

	/* the newer one can be of an update that never committed then */
	bitmap->id = 0;
	start();
	slot[1] = 12; slot[3] = 300000;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	CHECK(slot[1] == 12 && slot[3] == 26, "no reserved bitmap: a right block stays, the slot outside gets one (%u, %u)", slot[1], slot[3]);
	bitmap->id = BMBLKID;

	/* bitmap blocks 253 on: 52 is an older copy of 54 */
	put(52, BMBLKID, 253, 5, false); put(54, BMBLKID, 253, 9, true); put(56, BMBLKID, 254, 9, true);
	start();
	memset(slot, 0, LONGS * 4);
	slot[0] = 52;
	RenewSlots(&index, BMBLKID, slot, LONGS, LONGS);
	CHECK(slot[0] == 52 && !reads, "bitmap index, an older copy: as good (%u, %d reads)", slot[0], reads);
	slot[1] = 300000;
	RenewSlots(&index, BMBLKID, slot, LONGS, LONGS);
	CHECK(slot[1] == 56, "bitmap index, a slot outside the reserved area: gets its block (%u)", slot[1]);
	/* The free places are read only when a block in use is older than the index block, which names another one */
	place.indexblock.datestamp = 6; slot[2] = 24; slot[7] = 32;
	put(58, ABLKID, 253, 7, false);
	start();
	slot[0] = 300000;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	CHECK(slot[0] == 10 && reads < 20, "in use, newer than the index block or named there: that is enough (%u, %d reads)", slot[0], reads);
	put(10, ABLKID, 253, 5, true);
	put(60, ABLKID, 260, 5, false);
	start();
	slot[0] = 300000;
	RenewSlots(&index, ABLKID, slot, LONGS, LONGS);
	CHECK(slot[0] == 58 && reads > 60 && !buffers, "in use, but older than the index block: a lost write, the newer free copy (%u, %d reads)", slot[0], reads);
	CHECK(slot[7] == 32, "one with a bad sector stays, what is in front of it is newer than the free copy (%u)", slot[7]);
	bad = 0;
}

/* the rootblock of date 20 names block 100, which is free in its bitmap; block 102 is another extension */
static void torn(cachedblock_t *backup, uint32 *slot)
{
	static const struct { uint32 named, date; bool inuse, use; const char *what; uint16 id, nr, last; } t[] = {
		{ 20, 19, true, false, "a torn root write" },
		{ 20, 20, true, false, "a torn root write, the first one of 19.2 after a mount has the date of the last one" },
		{ 0, 20, true, true, "a damaged number" },
		{ 19, 20, true, true, "a damaged number, of an older extension" },
		{ 20, 20, true, true, "a damaged number, of a block that is none", DBLKID },
		{ 0, 20, true, true, "a damaged number, the extension is in the last block of the area", 0, 102, 102 },
		{ 0, 20, true, false, "what looks like an extension in the middle of a block", 0, 103 },
		{ 0, 19, true, false, "a torn root write, its extension is lost, the last block of the area is an older one", 0, 102, 102 },
		{ 0, 20, false, false, "only a free one of that date" },
	};
	rootblock_t *disks = (rootblock_t *)(disk + ROOTBLOCK * 512), *lrb;
	uint32 i, n, nr;

	disks->datestamp = 20;
	for (i = 0; i < sizeof t / sizeof *t; i++)
	{
		nr = t[i].nr ? t[i].nr : 102;
		root.lastreserved = t[i].last ? t[i].last : 129;
		put(100, t[i].id ? t[i].id : EXTENSIONID, 0, 0, false);
		((extensionblock_t *)(disk + 100 * 512))->datestamp = t[i].named;
		put(102, 0, 0, 0, t[i].inuse);
		put(nr, EXTENSIONID, 0, 0, t[i].inuse);
		((extensionblock_t *)(disk + nr * 512))->datestamp = t[i].date;
		slot[0] = 10;
		start();
		NewestBlocks(backup, ABLKID, slot, LONGS, LONGS, NULL);
		CHECK(slot[0] == (t[i].use ? 20 : 10), "%s: that bitmap is %s", t[i].what, t[i].use ? "right" : "of another commit");
		buffers = reads = 0;
		lrb = ReadRootCluster(&n);
		CHECK(buffers == 1 && (t[i].named != 20 || t[i].id || reads == 1), "%s: %d buffers left, %d reads", t[i].what, buffers, reads);
		pfsfree(lrb);
	}
	put(102, 0, 0, 0, false);
	put(100, EXTENSIONID, 0, 20, true);
}

int main(void)
{
	static reservedblock_t copy;		/* the backup of index block 1: anode blocks 253 to 505 */
	cachedblock_t backup = { 80, check, &copy };
	uint32 *slot = (uint32 *)copy.indexblock.index, super[16] = { 60 };

	root.firstreserved = 2; root.lastreserved = 129; root.rblkcluster = 2; root.datestamp = 20;
	memset(bitmap, 0xff, 512);
	bitmap->id = BMBLKID;

	put(10, ABLKID, 253, 5, false); put(20, ABLKID, 253, 9, true); slot[0] = 10;
	put(12, ABLKID, 254, 5, true); slot[1] = 12;
	put(22, ABLKID, 255, 10, true);
	put(14, ABLKID, 256, 5, false); put(24, ABLKID, 256, 15, false); put(26, ABLKID, 256, 12, true); slot[3] = 14;
	put(16, ABLKID, 257, 5, true); put(28, ABLKID, 257, 21, true); slot[4] = 16;
	put(18, ABLKID, 258, 5, false); slot[5] = 18;
	put(36, ABLKID, 260, 15, false); put(40, ABLKID, 260, 12, true); slot[7] = 36;
	put(38, ABLKID, 505, 20, true);
	copy.indexblock.datestamp = 8;
	put(74, ABLKID, 261, 8, false); put(76, ABLKID, 261, 4, true); slot[8] = 74;
	put(78, ABLKID, 262, 9, false); put(82, ABLKID, 262, 4, true); slot[9] = 78;
	put(84, ABLKID, 263, 7, false); put(86, ABLKID, 263, 7, true); slot[10] = 84;
	put(88, ABLKID, 264, 7, true); put(90, ABLKID, 264, 7, true); slot[11] = 88;
	put(92, ABLKID, 265, 20, false); put(94, ABLKID, 265, 20, true);
	/* the places of these are lost, now there is a directory block; behind the one in use the free copies */
	put(96, DBLKID, 0, 20, true); slot[13] = slot[14] = slot[15] = 96;
	put(98, ABLKID, 266, 4, true); put(102, ABLKID, 266, 7, false); put(104, ABLKID, 266, 6, false);
	put(106, ABLKID, 267, 8, true); put(108, ABLKID, 267, 9, false);
	put(110, ABLKID, 268, 4, true); put(112, ABLKID, 268, 3, false);
	put(114, ABLKID, 269, 4, true); put(116, ABLKID, 269, 7, false); slot[16] = 114;
	put(118, ABLKID, 270, 4, true); put(120, ABLKID, 270, 7, false);
	put(122, ABLKID, 271, 7, false); slot[18] = 96;
	put(124, ABLKID, 272, 5, false); put(126, ABLKID, 272, 4, true); put(128, ABLKID, 272, 7, false); slot[19] = 124;
	put(42, ABLKID, 273, 20, true); put(44, ABLKID, 273, 7, false); slot[20] = bad = 42;
	put(30, ABLKID, 6, 9, true); put(32, ABLKID, 506, 9, true); put(34, IBLKID, 259, 9, true);

	bitmap->id = 0;
	start();
	NewestBlocks(&backup, ABLKID, slot, LONGS, LONGS, NULL);
	CHECK(slot[0] == 10 && !slot[2] && slot[3] == 14 && !writes && !buffers, "index block, no reserved bitmap: stays as it is (slot 0: %u, writes %d)", slot[0], writes);
	bitmap->id = BMBLKID;
	start();

	NewestBlocks(&backup, ABLKID, slot, LONGS, LONGS, NULL);
	CHECK(slot[0] == 20, "a newer anode block: named (%u)", slot[0]);
	CHECK(slot[1] == 12, "the backup's own is the newest: stays (%u)", slot[1]);
	CHECK(slot[2] == 22, "an anode block made since: named (%u)", slot[2]);
	CHECK(slot[3] == 26, "the newest one never committed: the one before it (%u)", slot[3]);
	CHECK(slot[4] == 16, "one newer than the rootblock: not taken (%u)", slot[4]);
	CHECK(slot[5] == 18, "the backup's own is free, nothing newer: stays (%u)", slot[5]);
	CHECK(slot[7] == 40, "the backup's own never committed: the older one in use (%u)", slot[7]);
	CHECK(slot[8] == 74 && slot[9] == 78, "the backup's own is free, what is in use is older than the backup, which does not name it: stays (%u), also when it is newer than the backup (%u)", slot[8], slot[9]);
	CHECK(slot[10] == 84 && slot[11] == 88, "two of the same date: the backup's own (%u, %u)", slot[10], slot[11]);
	CHECK(slot[13] == 102, "in use, but older than the backup, which names another place: a lost write, the newest free copy (%u)", slot[13]);
	CHECK(slot[14] == 106 && slot[15] == 110, "not older than the backup (%u), or without a newer copy (%u): the one in use", slot[14], slot[15]);
	CHECK(slot[16] == 114 && slot[17] == 118, "older than the backup, which names it (%u), or none there (%u): the one in use", slot[16], slot[17]);
	CHECK(slot[18] == 122 && slot[19] == 124, "none in use: the free copy (%u), but the backup's own one stays when it is right (%u)", slot[18], slot[19]);
	CHECK(slot[20] == 42, "the backup's own one has a bad sector: stays, what is in front of it is newer (%u)", slot[20]);
	CHECK(slot[252] == 38 && !slot[6], "the last slot is filled, numbers outside the block and other kinds are not taken (%u, %u)", slot[252], slot[6]);
	CHECK(writes == 1 && written == &backup && !reports && !buffers, "the backup written once, nothing reported, all memory back (%d, %d, %d)", writes, reports, buffers);
	CHECK(flushed == 1, "it is on the disk at the return (%d)", flushed);
	NewestBlocks(&backup, ABLKID, slot, LONGS, LONGS, NULL);
	CHECK(writes == 1, "nothing to change: not written (%d)", writes);
	/* the backup is of the last commit: what it left is in use, a free block with its date was given up before its end or is from before a format */
	copy.indexblock.datestamp = 20; slot[12] = 92;
	start();
	NewestBlocks(&backup, ABLKID, slot, LONGS, LONGS, NULL);
	CHECK(slot[12] == 94 && slot[10] == 84 && writes == 1, "two with the date of the last commit: the one that was in use (%u), of an older commit the backup's own (%u)", slot[12], slot[10]);
	/* with a full cache the last commit can write an index block twice, and the block that the first one names is newer than an old one where a write got lost */
	put(50, ABLKID, 274, 20, false); put(52, ABLKID, 274, 4, true); slot[21] = 50;
	start();
	NewestBlocks(&backup, ABLKID, slot, LONGS, LONGS, NULL);
	CHECK(slot[21] == 50 && !writes, "of the last commit, and the block in use is older: the backup's own (%u)", slot[21]);
	put(50, 0, 0, 0, false); put(52, 0, 0, 0, false); slot[21] = 0;
	copy.indexblock.datestamp = 8;

	/* the extension: superblock 0 */
	put(60, SBLKID, 0, 5, false); put(62, SBLKID, 0, 9, true); put(64, SBLKID, 0, 9, false);
	start();
	NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
	CHECK(super[0] == 62 && writes == 1 && reports == 1, "extension: the committed superblock, reported (%u, %d)", super[0], reports);
	for (ext.datestamp = 8; ext.datestamp < 10; ext.datestamp++)
	{
		super[0] = 64;
		start();
		NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
		CHECK(super[0] == (ext.datestamp < 9 ? 62 : 64), "extension of date %u, a superblock of date 9 that was free: %u", ext.datestamp, super[0]);
	}
	/* the extension of an update that never committed, and a later commit with its date */
	ext.datestamp = 20;
	put(56, SBLKID, 0, 20, false);
	for (int inuse = 0; inuse < 2; inuse++)
	{
		super[0] = 56;
		put(80, EXTENSIONID, 0, 20, inuse);
		start();
		NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
		CHECK(super[0] == (inuse ? 56 : 62), "extension with the date of the rootblock, in use: %d, that names a free superblock of that date: %u", inuse, super[0]);
	}
	put(80, EXTENSIONID, 0, 20, false); put(62, SBLKID, 0, 9, false); super[0] = 96;
	start();
	NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
	CHECK(super[0] == 56, "one that never committed, and no superblock in use: the free copy (%u)", super[0]);
	put(56, 0, 0, 0, false); put(62, SBLKID, 0, 9, true);
	/* one that did, a commit before: superblock 3 is an old block in use, where a write got lost */
	ext.datestamp = 19;
	put(46, SBLKID, 3, 4, true); put(48, SBLKID, 3, 7, false); super[3] = 96;
	start();
	NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
	CHECK(super[3] == 48, "extension of an older commit, the block in use is older: the newer free copy (%u)", super[3]);
	put(46, 0, 0, 0, false); put(48, 0, 0, 0, false); super[3] = 0; ext.datestamp = 8;
	bitmap->id = 0; super[0] = 60;
	start();
	NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
	CHECK(super[0] == 64 && writes == 1 && reports == 1 && !buffers, "extension, no reserved bitmap: by the datestamps (%u)", super[0]);
	bitmap->id = BMBLKID;

	/* superblock 0 and index block 1 lost: the backup of the superblock (block 66) names a copy of the index block (68) that names old anode blocks */
	put(66, SBLKID, 0, 4, false); put(68, IBLKID, 1, 4, false);
	((indexblock_t *)(disk + 66 * 512))->index[1] = 68;
	((indexblock_t *)(disk + 68 * 512))->index[0] = 10; ((indexblock_t *)(disk + 68 * 512))->index[1] = 12;
	start();
	RenewIndex(SBLKID, 66, 0);
	CHECK(((indexblock_t *)(disk + 66 * 512))->index[1] == 68 && ((indexblock_t *)(disk + 68 * 512))->index[0] == 20 && ((indexblock_t *)(disk + 68 * 512))->index[1] == 12 && writes == 1 && !buffers,
		  "index block lost as well: the slots of its older copy looked up (%d, %d, writes %d)", ((indexblock_t *)(disk + 68 * 512))->index[0], ((indexblock_t *)(disk + 68 * 512))->index[1], writes);
	writes = 0;
	RenewIndex(IBLKID, 68, 2); RenewIndex(BMIBLKID, 68, 1); RenewIndex(DELDIRID, 68, 1);
	CHECK(!writes && !buffers, "another number or another kind of block: nothing done");

	/* The extension, the superblock and the index block lost with a write of many blocks: their old ones are there again, all in use. The newest superblock
	 * left (62) names an index block (70) that is older than another one (72), and that names an old anode block
	 */
	put(70, IBLKID, 1, 6, true); put(72, IBLKID, 1, 8, true);
	((indexblock_t *)(disk + 62 * 512))->index[1] = 70;
	((indexblock_t *)(disk + 72 * 512))->index[0] = 16;
	super[0] = 60;
	start();
	NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
	CHECK(super[0] == 62 && ((indexblock_t *)(disk + 62 * 512))->index[1] == 72 && ((indexblock_t *)(disk + 72 * 512))->index[0] == 20,
		"the newest superblock is an older copy: its index block %u, anode block %u", ((indexblock_t *)(disk + 62 * 512))->index[1], ((indexblock_t *)(disk + 72 * 512))->index[0]);
	CHECK(writes == 3 && written == &backup && flushed == 3 && reports == 1 && !buffers, "each before the one that names it (%d writes, %d reports)", writes, reports);
	/* the superblock names the newest index block left, and the extension that superblock: they stay, what the index block names is old all the same */
	for (int same = 0; same < 2; same++)
	{
		((indexblock_t *)(disk + 72 * 512))->index[0] = 16;
		super[0] = same ? 62 : 60;
		start();
		NewestBlocks(&backup, SBLKID, super, 16, 0, "Superindex");
		CHECK(super[0] == 62 && ((indexblock_t *)(disk + 62 * 512))->index[1] == 72 && ((indexblock_t *)(disk + 72 * 512))->index[0] == 20 && writes == 2 - same && !buffers,
			"an older copy that is the newest left (%d): anode block %u, %d writes", same, ((indexblock_t *)(disk + 72 * 512))->index[0], writes);
	}
	put(70, IBLKID, 1, 6, false); put(72, IBLKID, 1, 8, false);

	/* a torn root write: its extension, block 100, is free in the bitmap */
	slot[0] = 10;
	((rootblock_t *)(disk + ROOTBLOCK * 512))->extension = 100;
	start();
	NewestBlocks(&backup, ABLKID, slot, LONGS, LONGS, NULL);
	CHECK(slot[0] == 10 && !writes, "torn root: that bitmap is not used (%u)", slot[0]);
	put(100, EXTENSIONID, 0, 20, true);
	start();
	NewestBlocks(&backup, ABLKID, slot, LONGS, LONGS, NULL);
	CHECK(slot[0] == 20 && writes == 1, "extension in use there: used (%u)", slot[0]);
	torn(&backup, slot);

	bad = 0;
	inplace();

	if (fails) { printf("pfsdoctor_newest_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: the slots of an index block name the newest committed blocks\n");
	return 0;
}
