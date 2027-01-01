/* LIVE @src pfsdoctor/fullscan.c @func IsReservedId @func BitmapLastReserved @func FormatResblocksize @func BuildRootBlock @src pfsdoctor/standardscan.c @func BuildRootBlock_hub @func BitsSet @func RepairMainBitmap @func RepairAnodeBitmap @func LostBlock @func GetRext @func ResBitFree @func ReadRootCluster @func LastReservedBefore @func bg_IsItemUsed @func IsAnodeUsed
 *
 * A rootblock that is gone is built anew. The end of the reserved area comes
 * from the reserved bitmap behind the rootblock, not from a scan that stops
 * at the first stretch of free reserved blocks (the repair would take what
 * lies behind that stretch out of the volume), for 1K and larger
 * reserved blocks, with the block behind the cluster free or in use, and
 * also when the last blocks of the area are in use and only they tell of it. Some of
 * these can be damaged, and so can the block behind the cluster: that one is not read
 * as more bitmap, else all files would go. No bitmap, a read error behind the rootblock or
 * an area that format would give another cluster leave it to the scan. The new
 * rootblock gets the size of the bitmap, so what it has in use counts for the whole
 * repair as if the rootblock was not lost. For UNFORMAT that bitmap is of the new
 * volume, which can have an area of another size: the larger one of its end and that of
 * the scan counts, when no file of the old one had data in front of it. The rootblock
 * is not written, and nothing told as repaired, when the user cancels or an old disk
 * does not take its bad sector back. None is built on a partition without any block of
 * PFS: with NONINTERACTIVE every question is answered with yes.
 * The main bitmap check builds the bitmap blocks it misses; reading
 * the next one into a block just built, or freeing it, would break the build
 * list, so the built blocks are left alone and every buffer of its own is
 * freed once.
 * The extension found for the new rootblock tells that the volume has a
 * deldir; a rootblock that named an extension itself keeps its own options.
 * An extension number outside the reserved area is searched for like a lost one,
 * and so is an extension with a sector that cannot be read.
 * A main bitmap that fills its last block has no block behind it. What is behind the end
 * of the volume in its last block does not count and stays, whatever the block numbers are.
 * A bitmap lookup with a number straight off the disk stays inside the bitmap.
 * CTRL-C ends the check of both bitmaps at once, unless REPAIR has changed one.
 * Before REPAIR frees the first anode that nobody has it asks once whether older
 * copies of directories know what is behind them. When some got their entries
 * back, or after CTRL-C there, none is freed in this pass. Nor when one of them got a
 * name (Recover); what found no room for its name stays.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int32_t int32; typedef int error_t;
enum { e_none, e_fatal_error, e_out_of_memory, e_not_found, e_empty, e_options_error, e_block_outside_reserved, e_read_error, e_write_error, e_aborted, e_rbl_not_found };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define ROOTBLOCK 2
#define MAXDELDIRSEQNR 31
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
struct DateStamp { LONG ds_Days, ds_Minute, ds_Tick; };
static void DateStamp(struct DateStamp *d) { memset(d, 0, sizeof(*d)); }
typedef struct { uint32 blocknr, datestamp; } scanelement_t;
static uint32 maxdatestamp;
static bool pfsblocks, foreign;	/* foreign: the scan comes across no block of PFS */
typedef struct { uint32 blocknr; enum mode mode; void *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; bitmapblock_t *data; } c_bitmapblock_t;
typedef struct { uint32 blocknr; enum mode mode; extensionblock_t *data; } c_extensionblock_t;
typedef struct { uint32 blocknr; enum mode mode; anodeblock_t *data; } c_anodeblock_t;
typedef struct { uint32 start, stop, step, lwsize; uint32 *map; bool valid; } bitmap_t;
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;

static rootblock_t root, *rbl = &root;
#define SIZEOF_RESBLOCK (rbl->reserved_blksize)
#define INDEX_PER_BLOCK ((rbl->reserved_blksize - 3*4) / sizeof(LONG))
#define ANODES_PER_BLOCK ((rbl->reserved_blksize - 4*4) / sizeof(anode_t))
static enum mode mode = repair;
static char bericht[256];
static bool aborting;
static struct { bool verbose, unformat; enum { syntax } stage; uint32 deleting; bool shorter; } ss;

/* ---- the disk: sectors from the start of the partition */
#define SECTORS 10400
static uint8 disk[SECTORS * 512];
static uint32 badsector = ~0u;
static error_t c_GetBlock(uint8 *data, uint32 nr, uint32 bytes)
{
	if (nr * 512 + bytes > sizeof(disk) || (badsector >= nr && badsector < nr + bytes / 512))
		return e_fatal_error;
	memcpy(data, disk + nr * 512, bytes);
	return e_none;
}
static bool staysbad;			/* an old disk: a bad sector does not come back */
static bool c_ClearBlock(uint32 nr, uint32 bytes) { return nr != badsector || (bytes == 512 && !staysbad); }
static int rootwrites;
static error_t c_WriteBlock(uint8 *data, uint32 nr, uint32 bytes) { (void)data; (void)nr; (void)bytes; rootwrites++; return e_none; }

/* ---- buffers: which are the scan's own, which belong to the build list */
#define NBUF 256
static void *own[NBUF], *built[NBUF];
static int nown, nbuilt, freedbuilt, freedtwice, readintobuilt;
static bool isbuilt(void *p) { int i; for (i = 0; i < nbuilt; i++) if (built[i] == p) return true; return false; }
static void *pfscalloc(size_t n, size_t s) { void *p = calloc(n, s); own[nown++] = p; return p; }
static void pfsfree(void *p)
{
	int i;

	if (isbuilt(p)) { freedbuilt++; return; }
	for (i = 0; i < nown; i++)
		if (own[i] == p) { own[i] = NULL; free(p); return; }
	freedtwice++;
}

static void showmsg(char *t, ...) { (void)t; }
static void status(int l, char *t, long m) { (void)l; (void)t; (void)m; }
static int abortat;		/* CTRL-C comes with this call of progress() */
static void progress(int l, long p) { (void)l; (void)p; if (abortat && !--abortat) aborting = true; }
static int blockwrites;
static uint32 *ondisk;			/* the bitmap on the disk, for the case of any bitmap */
static error_t writeblock(cachedblock_t *b)
{
	bitmapblock_t *bm = b->data;

	blockwrites++;
	if (ondisk)
		memcpy(ondisk + bm->seqnr * INDEX_PER_BLOCK, bm->bitmap, INDEX_PER_BLOCK * 4);
	return e_none;
}
static uint32 extat, extsize, badext;	/* badext: its id can be read, the rest cannot */
static uint32 pending, op, toend;	/* the anode of a delete that was cut off, what the handler was doing, its blocks */
static uint32 anodesat, idsto; static struct anode filesanode;	/* a block of anodes, and what the last one of it holds; blocks of an area behind 197121, up to this one */
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	extensionblock_t *x = b->data;

	if (nr > root.lastreserved)
		return e_block_outside_reserved;
	memset(x, 0, sizeof(*x));
	if (badext && nr == badext) { x->id = EXTENSIONID; return e_read_error; }
	if (nr == extat) { x->id = EXTENSIONID; x->deldirsize = extsize; x->fnsize = 108; x->tobedone.argument1 = pending; x->tobedone.operation_id = op; x->tobedone.argument2 = toend; }
	if (nr > 197121 && nr <= idsto) x->id = DBLKID;
	if (nr == anodesat) { anodeblock_t *a = b->data; a->id = ABLKID; a->nodes[ANODES_PER_BLOCK - 1] = filesanode; }
	b->blocknr = nr;
	return e_none;
}
static bitmap_t gbm;
static int okuser;
static int askuser(char *t, char *o, char *c) { (void)t; (void)o; (void)c; return okuser; }
static struct {
	uint32 blocksize, rescluster, firstblock, disksize, fulldisksizenative, blocklogshift;
	bitmap_t *mainbitmap, *anodebitmap;
	void (*showmsg)(char *, ...); void (*status)(int, char *, long); void (*progress)(int, long);
	error_t (*writeblock)(cachedblock_t *); error_t (*getblock)(cachedblock_t *, uint32);
	int (*askuser)(char *, char *, char *);
} volume = { 512, 2, 0, 11951104, 11951104, 0, &gbm, NULL, showmsg, status, progress, writeblock, getblock, askuser };

static void adderror(char *t, ...) { (void)t; }
static int fixes;
static void fixederror(char *t, ...) { (void)t; fixes++; }
static void enterblock(uint32 b) { (void)b; }
static void exitblock(void) { }
static uint32 SearchBlock(uint16 t, uint32 s, uint32 l, uint32 d, uint32 a, uint32 p) { (void)t; (void)s; (void)l; (void)d; (void)a; (void)p; return 300; }
static int newestcalls;
static void NewestBlocks(cachedblock_t *b, uint16 id, ULONG *slots, uint32 n, uint32 base, const char *what) { newestcalls++; (void)b; (void)id; (void)slots; (void)n; (void)base; (void)what; }
static union { extensionblock_t b; uint8 raw[4096]; } rextblk;	/* a whole block, GetRext clears all of it */
#define rextdata rextblk.b
static c_extensionblock_t rext = { 0, check, &rextdata };
static error_t BuildRext(c_extensionblock_t *r) { (void)r; return e_none; }

/* bitmap blocks 0 and 1 are missing, 2 is on disk with everything free */
static uint32 missing = 2, lastseqnr;
static error_t GetResBlock(cachedblock_t *b, uint16 type, uint32 seqnr, bool fix)
{
	bitmapblock_t *bm = b->data;

	lastseqnr = seqnr;
	(void)type; (void)fix;
	if (seqnr < missing)
		return e_not_found;
	if (isbuilt(b->data))
		readintobuilt++;
	memset(bm, 0xff, SIZEOF_RESBLOCK);
	bm->id = BMBLKID; bm->seqnr = seqnr;
	if (ondisk)
		memcpy(bm->bitmap, ondisk + seqnr * INDEX_PER_BLOCK, INDEX_PER_BLOCK * 4);
	b->mode = check;
	return e_none;
}
static error_t BuildBitmapBlock(c_bitmapblock_t *b, uint32 seqnr)
{
	b->data = built[nbuilt++] = malloc(SIZEOF_RESBLOCK);
	memset(b->data, 0xff, SIZEOF_RESBLOCK);
	b->data->id = BMBLKID; b->data->seqnr = seqnr;
	b->mode = build;
	return e_none;
}

/* the first anodes on the disk are of files, all others are empty; or, with a key, any of them */
static uint32 fileanodes, key;
static uint32 noblocks, badblocks;		/* anode blocks that the index does not have or that cannot be read, a bit for each */
static int anodereads, anodewrites, lookups;
static uint32 written[8 * 340];
static bool filled(uint32 nr) { return key ? (nr * 2654435761u ^ key) >> 13 & 1 : nr < fileanodes; }
static bool GetAnode(canode_t *a, uint32 nr, bool fix)
{
	(void)fix;
	anodereads++;
	if ((noblocks | badblocks) >> (nr >> 16) & 1)
		return false;
	memset(a, 0, sizeof(*a)); a->nr = nr; a->clustersize = filled(nr);
	return true;
}
static int restores;			/* calls of RestoreDirs(); what it does: 0 nothing, 1 gives entries back, 2 meets CTRL-C, 3 loses the bitmap; 4 links wait */
static int restoring;
static bool RestoreDirs(bool orphans)
{
	restores += orphans;
	aborting = restoring == 2;
	if (restoring == 3)
		volume.anodebitmap = NULL;
	return restoring == 1;
}
static int settles;				/* calls of SettleLinks() */
static bool SettleLinks(void) { settles++; return restoring == 4; }
static int recovers;				/* calls of Recover() (pfsdoctor_recover_live.c): 5 something gets a name, 6 no room, the anodes 1 and 2 stay */
static bool Recover(void)
{
	recovers++;
	if (restoring == 6)
		volume.anodebitmap->map[0] &= ~0x60000000;
	return restoring == 5;
}
static bool SaveAnode(canode_t *a, uint32 nr) { (void)a; if (anodewrites < 8 * 340) written[anodewrites] = nr; anodewrites++; return true; }
static bool AnodeBlockMissing(uint32 seqnr) { if (!(noblocks >> seqnr & 1)) return false; lookups++; return true; }

static int scans;
static uint32 scanend = 46684;
static uint32 SearchLastReserved(void *v) { (void)v; scans++; return scanend; }
static void SearchBlocks(scanelement_t el[], uint32 lo, uint32 hi, uint32 start, uint32 stop, uint16 type)
{ (void)el; (void)lo; (void)hi; (void)start; (void)stop; (void)type; pfsblocks = !foreign; }
static uint32 lastrext;		/* the extension of the last commit (pfsdoctor_search_live.c) */
static uint32 LastRext(void) { return lastrext; }

#include "gen/IsReservedId.c"
#include "gen/BitmapLastReserved.c"
#include "gen/FormatResblocksize.c"
#include "gen/ResBitFree.c"
static bool WrongRext(rootblock_t *lrb, uint32 nbits) { (void)lrb; (void)nbits; return false; }	/* pfsdoctor_newest_live.c */
#include "gen/ReadRootCluster.c"
#include "gen/LastReservedBefore.c"
#include "gen/BuildRootBlock.c"
#include "gen/BuildRootBlock_hub.c"
#include "gen/bg_IsItemUsed.c"
#include "gen/IsAnodeUsed.c"
#include "gen/BitsSet.c"
#include "gen/RepairMainBitmap.c"
#include "gen/RepairAnodeBitmap.c"
#include "gen/LostBlock.c"
#include "gen/GetRext.c"

/* the rootblock cluster as format.c makes it for [n] reserved blocks of [resbytes],
 * its own blocks in use; [after]: the block behind it is free (0) or in use with this id */
static uint32 format(uint32 n, uint32 resbytes, uint16 after)
{
	uint32 i, k = 1, *l = (uint32 *)(disk + ROOTBLOCK * 512 + 512 + 12);

	memset(disk, 0, sizeof(disk));
	badsector = ~0u;
	volume.rescluster = resbytes / 512;
	for (i = 125; i < n / 32; i += 256)
		k++;
	k = (1024 * k + resbytes - 1) / resbytes;
	((bitmapblock_t *)(disk + ROOTBLOCK * 512 + 512))->id = BMBLKID;
	for (i = 0; i < n / 32; i++)
		l[i] = ~0u;
	for (i = 0; i < k + (after != 0); i++)
		l[i / 32] &= ~(0x80000000u >> (i % 32));
	*(uint16 *)(disk + (ROOTBLOCK + k * volume.rescluster) * 512) = after;
	return ROOTBLOCK + n * volume.rescluster - 1;
}
#define LONGAT(i) (((uint32 *)(disk + ROOTBLOCK * 512 + 512 + 12))[i])

/* told: the end of the area in the rootblock, 0 when that is lost; the free twentieth is that of pfsdoctor, or formats */
static bool formats;
static uint32 lastres(uint32 resbytes, uint32 told, uint32 *cluster)
{
	rootblock_t r = { 0 };

	r.reserved_blksize = resbytes;
	r.lastreserved = told;
	r.alwaysfree = volume.disksize / 20 - formats;
	return BitmapLastReserved(&r, cluster);
}

int main(void)
{
	uint32 want, got, i, cluster;
	int o;

	want = format(98560, 1024, 0);
	got = lastres(1024, 0, &cluster);
	CHECK(want == 197121 && got == want, "98560 cluster area, block behind the cluster free: %u, want %u", got, want);
	want = format(98560, 1024, ABLKID);
	got = lastres(1024, 0, &cluster);
	CHECK(got == want, "block behind the cluster in use: %u, want %u", got, want);
	want = format(5120, 1024, 0);
	for (i = 20; i < 159; i++)
		LONGAT(i) = 0;
	LONGAT(159) = 1;
	for (i = 20 * 32; i < 5119; i++)
		*(uint16 *)(disk + (ROOTBLOCK + i * 2) * 512) = ABLKID;
	got = lastres(1024, 0, &cluster);
	CHECK(got == want, "area nearly full, one free bit in its last long: %u, want %u", got, want);
	for (i = 0; i < 4; i++)
	{
		static const uint32 n[] = { 32, 320, 4000, 4032 };

		want = format(n[i], 1024, i & 1 ? DBLKID : 0);
		got = lastres(1024, 0, &cluster);
		CHECK(got == want, "%u cluster area: %u, want %u", n[i], got, want);
	}
	/* an area of n clusters, [nfull] longs of its bitmap from [full] on in use; from there to [like] the clusters start as blocks of the area,
	 * but for [nbad] from [bad] on; [behind]: the block behind the cluster is in use and damaged, and full of ones */
	{
		static const uint16 ids[] = { DBLKID, ABLKID, IBLKID, BMBLKID, BMIBLKID, DELDIRID, EXTENSIONID, SBLKID };
		static const struct { uint32 n, full, nfull, like, bad, nbad; bool behind; uint32 told, want; const char *what; } t[] = {
			{ 320, 8, 2, 320, 0, 0, false, 0, 320, "full at its end" },
			{ 320, 8, 2, 320, 270, 8, false, 0, 320, "full at its end, 8 of 32 damaged" },
			{ 320, 8, 2, 320, 279, 9, false, 0, 256, "9 of 32 are no blocks of the area" },
			{ 320, 8, 2, 320, 300, 9, false, 0, 288, "9 of the last 32 are no blocks of the area" },
			{ 320, 8, 2, 4090, 0, 0, false, 0, 4000, "all behind it are like it: no more than the bitmap has bits for" },
			{ 320, 8, 2, 4090, 0, 0, false, 641, 320, "all behind it are like it, the rootblock tells the end" },
			{ 320, 8, 2, 320, 0, 0, false, 633, 320, "the end in the rootblock is not one of 32 blocks" },
			{ 320, 8, 2, 320, 0, 0, false, 513, 320, "a wrong end in the rootblock, the last long with a free bit is there" },
			{ 320, 0, 0, 0, 0, 0, true, 0, 320, "a damaged block behind the cluster" },
			{ 320, 0, 0, 0, 0, 0, true, 641, 320, "a damaged block behind the cluster, the rootblock tells the end" },
			{ 4000, 0, 0, 0, 0, 0, true, 8001, 4000, "a damaged block behind a bitmap that is used up, the rootblock tells the end" },
			{ 5120, 124, 1, 4000, 3970, 9, false, 10241, 5120, "9 of 32 damaged at the end of the first block of the bitmap, the rootblock tells of more" } };
		uint32 j;

		for (i = 0; i < sizeof(t) / sizeof(*t); i++)
		{
			format(t[i].n, 1024, t[i].behind ? DBLKID : 0);
			if (t[i].behind)
				memset(disk + (ROOTBLOCK + 2) * 512 + 2, 0xff, 1022);
			memset(&LONGAT(t[i].full), 0, t[i].nfull * 4);
			for (j = t[i].full * 32; j < t[i].like; j++)
				((uint16 *)(disk + (ROOTBLOCK + j * 2) * 512))[0] = ids[j % 8];
			for (j = t[i].bad; j < t[i].bad + t[i].nbad; j++)
				((uint16 *)(disk + (ROOTBLOCK + j * 2) * 512))[j % 2] = 1;
			formats = t[i].told == 513;
			got = lastres(1024, t[i].told, &cluster);
			CHECK(got == ROOTBLOCK + t[i].want * 2 - 1, "%s: %u, want %u", t[i].what, got, ROOTBLOCK + t[i].want * 2 - 1);
		}
	}
	want = format(16384, 2048, 0);
	got = lastres(2048, 0, &cluster);
	CHECK(got == want, "2K reserved blocks: %u, want %u", got, want);
	want = format(16384, 2048, SBLKID);
	got = lastres(2048, 0, &cluster);
	CHECK(got == want, "2K reserved blocks, block behind in use: %u, want %u", got, want);
	want = format(32768, 4096, EXTENSIONID);
	got = lastres(4096, 0, &cluster);
	CHECK(got == want, "4K reserved blocks: %u, want %u", got, want);

	format(98560, 1024, 0);
	((bitmapblock_t *)(disk + ROOTBLOCK * 512 + 512))->id = 0;
	got = lastres(1024, 0, &cluster);
	CHECK(!got, "no reserved bitmap behind the rootblock: left to the scan (%u)", got);
	format(98560, 1024, 0);
	badsector = ROOTBLOCK + 7;
	got = lastres(1024, 0, &cluster);
	CHECK(!got, "read error in the cluster: left to the scan (%u)", got);
	for (i = 0; i < 4; i++)
	{	/* of the rootblock itself (0), of what is behind it (1), and with both in a block of 1024 bytes (2), such a block without one (3) */
		want = format(98560, 1024, 0);
		if (i < 3)
			badsector = ROOTBLOCK + (i == 1);
		volume.blocksize = i > 1 ? 1024 : 512;
		got = lastres(1024, 0, &cluster);
		CHECK(got == (i % 3 ? 0 : want), "read error at the start of the cluster (%u): %u", i, got);
		volume.blocksize = 512;
	}
	format(4032, 1024, 0);
	LONGAT(125) = 0;
	got = lastres(1024, 0, &cluster);
	CHECK(!got, "area that would not need the second cluster block: left to the scan (%u)", got);
	format(98560, 1024, 0);
	LONGAT(0) = 0;
	got = lastres(1024, 0, &cluster);
	CHECK(got == want, "blocks behind the cluster without an id: %u, want %u", got, want);
	format(98560, 1024, 0);
	memset(&LONGAT(0), 0, 32);
	memset(disk + (ROOTBLOCK + 2) * 512, 0, sizeof(disk) - (ROOTBLOCK + 2) * 512);
	got = lastres(1024, 0, &cluster);
	CHECK(!got, "bitmap without anything behind its first block: left to the scan (%u)", got);
	format(320, 1024, 0);
	memset(&LONGAT(0), 0, 10 * 4);
	for (i = 1; i < 64; i++)
		*(uint16 *)(disk + (ROOTBLOCK + i * 2) * 512) = DBLKID;
	got = lastres(1024, 641, &cluster);
	CHECK(!got, "bitmap without a free block: left to the scan (%u)", got);

	/* the new rootblock takes the end from the bitmap, and from the scan only without one */
	{
		static union { rootblock_t r; uint8 b[2048]; } nb;

		/* UNFORMAT: the bitmap tells the end of the area of today, 197121, the scan [end] for the volume before. An anode in the reserved block [at] has [size] blocks from [block] on. 2002 is in use since the format, behind 197121 the blocks up to [ids] look like those of an area */
		static const struct { uint32 end, at, size, block, want, ids; const char *what; } t2[] = {
			{ 200001, 0, 0, 0, 200001, 200001, "the old area was larger" }, { 200001, 0, 0, 0, 199041, 199002, "its last blocks were never used" }, { 46657, 0, 0, 0, 197121, 0, "nothing tells that it was smaller" },
			{ 46657, 2202, 1, 46658, 46657, 0, "it was smaller: a file right behind it" }, { 46657, 46656, 1, 197121, 197057, 0, "a file in the last blocks of that of today" },
			{ 46657, 2202, 1, 46657, 197121, 0, "one block where the scan found the area" }, { 46657, 2202, 2, 46657, 46593, 0, "a file there" },
			{ 200001, 2202, 9, 300000, 200001, 209000, "a file behind both" }, { 46657, 2202, 0, 50000, 197121, 0, "an empty anode" }, { 46657, 46658, 9, 50000, 49985, 0, "anodes behind the end of the scan" },
			{ 46657, 2002, 9, 50000, 197121, 0, "a file of today" }, { 46657, 1802, 9, 50000, 197121, 0, "a file of today, an older block" },
			{ 200001, 2202, 2, 197122, 197121, 200001, "the scan went into a file" }, { 200001, 2202, 2, 199100, 199041, 199002, "and there is more of the old area" }, { 200001, 2202, 2, 199100, 197121, 0, "and small files are in front of that" }, { 200001, 2202, 1, 197122, 200001, 200001, "a directory in the larger area" },
			{ 200001, 100002, 9, 99999, 200001, 200001, "data in front of its anode: of another volume" }, { 200001, 100002, 9, 100002, 200001, 200001, "the block of the anode itself" }, { 200001, 100002, 9, 100020, 99969, 200001, "data in the 32 blocks with the anode: left by another partition, the area ends in front of them" },
			{ 197121, 2202, 9, 197121, 197057, 0, "both ends behind the right one" }, { 210049, 2202, 2, 197122, 197121, 210049, "the scan went behind the end of the bitmap" } };

		format(98560, 1024, 0);
		LONGAT(1000 / 32) &= ~(0x80000000u >> 1000 % 32);
		rbl = &nb.r;
		o = root.lastreserved; root.lastreserved = 210049;
		for (i = 0; i < sizeof(t2) / sizeof(t2[0]); i++)
		{
			scanend = t2[i].end; anodesat = t2[i].at; filesanode.clustersize = t2[i].size; filesanode.blocknr = t2[i].block; idsto = t2[i].ids;
			BuildRootBlock(rbl, true);
			CHECK(rbl->lastreserved == t2[i].want && !rbl->rblkcluster, "UNFORMAT, %s: the area ends at %u, want %u, cluster %u", t2[i].what, rbl->lastreserved, t2[i].want, rbl->rblkcluster);
		}
		scanend = 46684; anodesat = idsto = 0; root.lastreserved = o; rbl = &root;

		format(98560, 1024, 0);
		scans = 0;
		BuildRootBlock(&nb.r, false);
		CHECK(nb.r.lastreserved == 197121 && !scans && nb.r.rblkcluster == 26, "new rootblock: last reserved block %u from the bitmap of %u blocks, %d scans", nb.r.lastreserved, nb.r.rblkcluster, scans);
		((bitmapblock_t *)(disk + ROOTBLOCK * 512 + 512))->id = 0;
		BuildRootBlock(&nb.r, false);
		CHECK(nb.r.lastreserved == 46684 && scans == 1 && !nb.r.rblkcluster, "new rootblock without a bitmap: %u from the scan (%d scans, cluster %u)", nb.r.lastreserved, scans, nb.r.rblkcluster);

		/* the reserved blocks have the size format gives them: by the sectors of the partition, not by its blocks */
		for (i = 0; i < 7; i++)
		{
			static const struct { uint32 sectors; int shift; uint32 want; } t[] = {
				{ MAXDISKSIZE1K, 0, 1024 }, { MAXDISKSIZE1K + 1, 0, 2048 }, { MAXDISKSIZE2K, 0, 2048 }, { MAXDISKSIZE2K + 1, 0, 4096 },
				{ MAXDISKSIZE1K + 8, 1, 2048 }, { MAXDISKSIZE2K + 8, 2, 4096 }, { 100000, 2, 2048 } };

			volume.fulldisksizenative = t[i].sectors; volume.blocklogshift = t[i].shift; volume.blocksize = 512 << t[i].shift;
			volume.disksize = t[i].sectors >> t[i].shift;
			got = BuildRootBlock(&nb.r, false);
			CHECK(!got && nb.r.reserved_blksize == t[i].want && volume.rescluster == t[i].want / volume.blocksize && (nb.r.disktype == ID_PFS2_DISK) == !!i,
				  "%u sectors, blocks of %u bytes: reserved blocks of %u bytes, format makes them %u", t[i].sectors, volume.blocksize, nb.r.reserved_blksize, t[i].want);
		}
		volume.fulldisksizenative = volume.disksize = 11951104; volume.blocklogshift = 0; volume.blocksize = 512;

		rbl = &nb.r;
		for (i = 0; i < 3; i++)
		{
			format(98560, 1024, 0);
			badsector = ROOTBLOCK; staysbad = i == 1; okuser = i < 2;
			rootwrites = fixes = 0;
			o = BuildRootBlock_hub();
			CHECK(!o == !i && rootwrites == !i && fixes == !i, "its sector bad, %s: error %d, %d writes, %d fixes",
				  i == 2 ? "Cancel" : i ? "an old disk" : "Ok", o, rootwrites, fixes);
		}
		badsector = ~0u; foreign = true; okuser = true; rootwrites = fixes = 0;
		CHECK(BuildRootBlock_hub() == e_rbl_not_found && !rootwrites && !fixes, "no block of PFS on the partition: nothing is written (%d writes)", rootwrites);
		foreign = false;
		rbl = &root;
		badsector = ~0u;
		volume.rescluster = 2;
	}

	/* a lookup outside the bitmap, or without one, finds nothing in use */
	{
		uint32 map[2] = { 0x7fffffff, 0 };		/* item 10 in use; the long behind the bitmap reads as in use */
		bitmap_t b = { 10, 41, 1, 1, map, true };

		CHECK(bg_IsItemUsed(&b, 10) && !bg_IsItemUsed(&b, 11) && !bg_IsItemUsed(&b, 41), "lookup inside the bitmap");
		CHECK(!bg_IsItemUsed(&b, 42) && !bg_IsItemUsed(&b, 9) && !bg_IsItemUsed(&b, 0xffffffff) && !bg_IsItemUsed(NULL, 10),
			  "lookup outside the bitmap, or without one: not in use");
	}

	/* RepairMainBitmap over three bitmap blocks, the first two missing */
	root.reserved_blksize = 1024;
	gbm.start = 1002; gbm.lwsize = 3 * INDEX_PER_BLOCK - 1; gbm.stop = gbm.start + gbm.lwsize * 32 - 1;
	gbm.map = malloc(gbm.lwsize * 4 + 4);
	memset(gbm.map, 0xff, gbm.lwsize * 4 + 4);
	root.blocksfree = gbm.lwsize * 32;
	RepairMainBitmap();
	for (o = 0, i = 0; i < NBUF; i++)
		o += own[i] != NULL;
	CHECK(nbuilt == 2 && !freedbuilt && !readintobuilt && !freedtwice && !o,
		  "missing bitmap blocks: %d built, %d of them freed, %d overwritten by the next block; own buffers freed twice %d, not freed %d",
		  nbuilt, freedbuilt, readintobuilt, freedtwice, o);
	CHECK(nbuilt == 2 && built[0] && ((bitmapblock_t *)built[0])->seqnr == 0 && ((bitmapblock_t *)built[1])->seqnr == 1,
		  "the built blocks keep their sequence numbers");
	nown = nbuilt = 0; missing = 0;
	RepairMainBitmap();
	for (o = 0, i = 0; i < NBUF; i++)
		o += own[i] != NULL;
	CHECK(!nbuilt && !freedtwice && !o, "no bitmap block missing: nothing built, buffer freed once (twice %d, not freed %d)", freedtwice, o);
	CHECK(lastseqnr == 2, "the last of three bitmap blocks not full: block %u is the last one read", lastseqnr);
	gbm.lwsize++; gbm.stop += 32;
	RepairMainBitmap();
	CHECK(lastseqnr == 2, "three full bitmap blocks: block %u is the last one read", lastseqnr);
	CHECK(!blockwrites, "bitmap blocks without a difference are not written (%d)", blockwrites);
	gbm.map[0] = gbm.map[2 * INDEX_PER_BLOCK] = 0;
	RepairMainBitmap();
	CHECK(blockwrites == 2 && root.blocksfree == (gbm.lwsize - 2) * 32,
		  "32 differences in two of three bitmap blocks: %d blocks written, %u blocks free", blockwrites, root.blocksfree);

	/* CTRL-C before the second bitmap block, with a difference in the first or without one; the same over 700 anodes */
	for (i = 0; i < 4; i++)
	{
		static const char *const what[] = { "CHECK, nothing found", "CHECK, a difference found", "REPAIR, nothing changed", "REPAIR, a change made" };
		uint32 map[22], wantseq = i == 3 ? 2 : 0;
		bitmap_t anodes = { 0, 699, 1, 22, map, true };

		mode = i < 2 ? check : repair;
		gbm.map[0] = i & 1 ? 0 : ~0u;
		nown = 0; abortat = 2; lastseqnr = ~0u;
		RepairMainBitmap();
		CHECK(lastseqnr == wantseq && !own[0] && !freedtwice, "CTRL-C in the main bitmap (%s): block %u is the last one read, want %u", what[i], lastseqnr, wantseq);
		aborting = false;

		memset(map, 0xff, sizeof(map));
		if (i & 1)
			map[0] = ~4u;		/* anode 29 is in use */
		volume.anodebitmap = &anodes;
		anodereads = anodewrites = 0; abortat = 5;		/* one call for 9 anodes */
		RepairAnodeBitmap();
		CHECK(anodereads == (i == 3 ? 700 : 36) && anodewrites == (i == 3), "CTRL-C in the anode bitmap (%s): %d anodes read, %d written", what[i], anodereads, anodewrites);
		aborting = false;
	}

	/* three anodes that nobody has: CHECK, then REPAIR when nothing comes back, entries do, CTRL-C, an index block built on the way took the bitmap, links wait, one gets a name, no room for that */
	fileanodes = 3;
	for (i = 0; i < 8; i++)
	{
		uint32 map[22];
		bitmap_t anodes = { 0, 699, 1, 22, map, true };

		memset(map, 0xff, sizeof(map));
		if (i == 7)
			map[0] = 0x7fffffff;	/* anode 0 is in use, 1 is the first that nobody has */
		volume.anodebitmap = &anodes;
		mode = i ? repair : check;
		restoring = i ? i - 1 : 1;
		restores = settles = recovers = anodewrites = anodereads = 0;
		RepairAnodeBitmap();
		CHECK(restores == !!i && settles == (i == 1 || i >= 5) && recovers == (i == 1 || i >= 6) && anodewrites == (i == 1 ? 3 : 0) && anodereads == (i < 2 || i == 7 ? 700 : 1),
			"anodes that nobody has (%u): asked %d times for their entries, %d freed, %d read", i, restores, anodewrites, anodereads);
		aborting = false;
	}
	fileanodes = 0;

	/* any main bitmap against any other on the disk, for volumes that end anywhere, also right in front of block 2^32: afterwards it has the bits of the volume, all others stay */
	mode = repair;
	for (o = 0, i = 1; i <= 2000; i++)
	{
		static uint32 map[3 * 253], disk0[3 * 253], disk[3 * 253];
		uint32 n, blocks, count, longs, r = i * 2654435761u, had = 0, has = 0, nobody = 0, lost = 0, writes = 0, wrote = ~0u;
		bool bad = false, told = i % 5 == 0;

		root.reserved_blksize = 512 << i % 2;
		blocks = 1 + (r >> 8) % 3;
		count = ((blocks - 1) * INDEX_PER_BLOCK + (r >> 12) % INDEX_PER_BLOCK) * 32 + 1 + (r >> 20) % 32;
		longs = blocks * INDEX_PER_BLOCK;
		for (n = 0; n < longs; n++)
		{
			r = r * 1103515245 + 12345;
			map[n] = r >> 31 ? 0u - (r >> 30 & 1) : r ^ r << 13;
			disk0[n] = disk[n] = r >> 26 & 3 ? map[n] : r >> 25 & 1 ? ~map[n] : r ^ r << 7;
		}
		gbm.start = i % 3 ? 1002 : 0u - count - 1 - i % 50; gbm.stop = gbm.start + count - 1;
		gbm.lwsize = (count + 31) / 32; free(gbm.map); gbm.map = memcpy(malloc(longs * 4), map, longs * 4);
		for (n = 0; n < count; n++)
			had += disk0[n / 32] << n % 32 >> 31;
		root.blocksfree = had + told;
		ondisk = disk; nown = blockwrites = fixes = 0;
		RepairMainBitmap();
		for (n = 0; n < longs * 32; n++)
		{
			bool was = disk0[n / 32] << n % 32 >> 31, is = disk[n / 32] << n % 32 >> 31, want = n < count ? map[n / 32] << n % 32 >> 31 : was;

			bad |= is != want;
			nobody += want && !was; lost += !want && was; has += n < count && want;
			if (want != was && wrote != n / 32 / INDEX_PER_BLOCK)
			{
				wrote = n / 32 / INDEX_PER_BLOCK;
				writes++;
			}
		}
		o += bad || writes != blockwrites || root.blocksfree != has || fixes != !!nobody + !!lost + told;
	}
	CHECK(!o, "any main bitmap: %u of 2000 volumes with other bits, writes, messages or free blocks", o);
	ondisk = NULL; root.reserved_blksize = 1024;

	/* any anodes in up to eight blocks, some missing, some not readable: REPAIR writes those where the disk and the bitmap differ, in their order */
	restoring = 0; mode = repair;
	for (o = 0, i = 1; i <= 4000; i++)
	{
		static uint32 map[8 * 340 / 32 + 1];
		uint32 n, perblock, count, nr, r = i * 2654435761u, writes = 0, missingblocks = 0;
		bool bad = false;

		root.reserved_blksize = 512 << i % 4;
		perblock = ANODES_PER_BLOCK;
		count = (1 + (r >> 8) % 8) * perblock;
		key = r | 1; noblocks = r >> 11 & r >> 17 & 0xff; badblocks = r >> 14 & r >> 21 & ~noblocks & 0xff;
		for (n = 0; n < sizeof(map) / 4; n++)
		{
			r = r * 1103515245 + 12345;
			map[n] = r >> 30 ? ~0u : r ^ r << 13;
		}
		bitmap_t anodes = { 0, count - 1, 1, (count + 31) / 32, map, true };
		volume.anodebitmap = &anodes;
		anodewrites = lookups = 0;
		RepairAnodeBitmap();
		for (n = 0; n < count; n++)
		{
			nr = (n / perblock << 16) + n % perblock;
			if ((filled(nr) && !((noblocks | badblocks) >> n / perblock & 1)) != !(map[n / 32] << n % 32 >> 31))
				bad |= written[writes++] != nr;
			missingblocks += !(n % perblock) && noblocks >> n / perblock & 1;
		}
		o += bad || writes != anodewrites || lookups != missingblocks;
	}
	CHECK(!o, "any anodes: %u of 4000 volumes with other ones written, or a missing block looked up again", o);
	key = noblocks = badblocks = 0; root.reserved_blksize = 1024;

	/* the extension found for a rootblock that names none */
	root.options = MODE_HARDDISK | MODE_SPLITTED_ANODES | MODE_DIR_EXTENSION | MODE_EXTENSION | MODE_LONGFN;
	root.lastreserved = 9729;
	root.extension = 0; extat = 300; extsize = 2;
	GetRext();
	CHECK(root.extension == 300 && (root.options & (MODE_DELDIR | MODE_SUPERDELDIR)) == (MODE_DELDIR | MODE_SUPERDELDIR),
		  "new rootblock, extension with a deldir: deldir bits set (options %#x)", root.options);
	root.options &= ~(MODE_DELDIR | MODE_SUPERDELDIR);
	root.extension = 0; extsize = 0;
	GetRext();
	CHECK(!(root.options & (MODE_DELDIR | MODE_SUPERDELDIR)), "extension without a deldir: bits stay off (options %#x)", root.options);
	root.extension = 200; extsize = 2;
	GetRext();
	CHECK(root.extension == 300 && !(root.options & (MODE_DELDIR | MODE_SUPERDELDIR)),
		  "rootblock that named an extension: keeps its own options (options %#x)", root.options);

	/* that of the last commit is known: a new rootblock gets it, one that named an extension a copy */
	lastrext = 500;
	extat = 500; extsize = 2; root.extension = 0; rextdata.id = 0; newestcalls = 0;
	GetRext();
	CHECK(root.extension == 500 && (root.options & MODE_SUPERDELDIR) && !newestcalls, "new rootblock: the extension of the last commit (%u), as it is (%d)", root.extension, newestcalls);
	extat = 300; root.extension = 200; rextdata.id = 0;
	GetRext();
	CHECK(root.extension == 300 && newestcalls == 1, "rootblock that named an extension: a copy of it (%u), with the newest blocks (%d)", root.extension, newestcalls);
	lastrext = 0;

	/* an extension number behind the reserved area */
	{
		error_t e;

		memset(&rextdata, 0, sizeof(rextdata));
		root.extension = 0x7fffff00;
		e = GetRext();
		CHECK(!e && root.extension == 300, "extension outside the reserved area: REPAIR takes the backup (error %d, extension %u)", e, root.extension);
		memset(&rextdata, 0, sizeof(rextdata));
		root.extension = 0x7fffff00; mode = check;
		e = GetRext();
		CHECK(e == e_block_outside_reserved && root.extension == 0x7fffff00, "CHECK ends with the error (%d)", e);
		root.extension = badext = 200;
		e = GetRext();
		CHECK(e == e_read_error && root.extension == 200, "bad sector in the extension: CHECK ends with the error (%d)", e);
		mode = repair;
		e = GetRext();
		CHECK(!e && root.extension == 300, "bad sector in the extension: REPAIR takes the backup (error %d, extension %u)", e, root.extension);
		CHECK(!ss.deleting, "no delete was cut off (%u)", ss.deleting);
		pending = 77;
		GetRext();
		CHECK(ss.deleting == 77 && !rext.data->tobedone.argument1, "a delete that was cut off: taken out of the extension, its anode is known (%u)", ss.deleting);
		for (int i = 0; i < 5; i++)
		{
			op = i < 3 ? 1 : i - 1; toend = i == 0 ? ~0u - 100 : i == 1 ? volume.disksize : i == 2 ? volume.disksize - 1 : 0;
			GetRext();
			CHECK(ss.deleting == 77 && ss.shorter == (i == 2) && !rext.data->tobedone.operation_id && !rext.data->tobedone.argument2, "operation %u with %u blocks: %s", op, toend, ss.shorter ? "a file was getting shorter" : "a delete");
		}
	}

	if (fails) { printf("pfsdoctor_rebuild_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor rebuilds a lost rootblock with the reserved area, bitmap blocks and deldir of the volume\n");
	return 0;
}
