/* LIVE @src pfsdoctor/fullscan.c @func IsReservedId @func BitmapLastReserved @src pfsdoctor/standardscan.c @func ResBitFree @func ReadRootCluster @func SizeFits @func InitReservedBitmap @func BitsSet @func RepairReservedBitmap
 *
 * The end of the reserved area in the rootblock is right when it is that of a multiple of 32
 * blocks and a twentieth of the others is kept free, as format makes it. Else one of the two
 * is damaged, and the reserved bitmap behind the rootblock tells the end: with another one
 * REPAIR would remove every file. Only without a bitmap an area up to an eighth of the volume
 * counts as right, any other one is searched for on the disk. An area of any size that
 * pfsformat was asked for is right, also over a quarter of the partition, and also with the
 * twentieth that pfsdoctor sets. The size of the rootblock
 * cluster follows the end that was found: one of 2 blocks for an area that needs 8 would make
 * the reserved bitmap repair write past its buffer. One larger than format makes is damaged: no
 * 32 MB are asked for it, without them REPAIR would end before it sets the size right.
 * A sector of the bitmap that cannot be read is written anew by REPAIR, from what
 * it found in use, and told as repaired also when no bit of it is in use. An old disk
 * that does not take the sector back cannot be mounted: REPAIR ends with the error.
 * Blocks that nobody has get free at the end only: a directory can come back in a later
 * pass, and when REPAIR is cut off in between the next one would take its blocks for
 * older copies. What is in use and was free is marked in each pass, else the handler
 * would write over it.
 * A commit of 19.2 can be cut off between the extension and the rootblock. The bitmap behind
 * the rootblock is from before it then and tells nothing: files of that commit would count as
 * older copies. REPAIR makes the dates agree again, also when nothing else is wrong. CHECK tells it:
 * without a text its last line would be "All errors repaired".
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_fatal_error };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define ROOTBLOCK 2
#define CLUSTER 26
typedef struct { uint32 blocknr; enum mode mode; void *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; extensionblock_t *data; } c_extensionblock_t;
typedef struct { uint32 start, stop, step, lwsize, *map; } bitmap_t;

/* pfsdoctor allocates MAXRESBLOCKSIZE for the rootblock */
static union { rootblock_t r; uint8 b[4096]; } buf;
#define root buf.r
static rootblock_t *rbl = &buf.r;
#define SIZEOF_RESBLOCK (rbl->reserved_blksize)
#define min(a, b) ((a) < (b) ? (a) : (b))
static extensionblock_t rextdata;
static c_extensionblock_t rext = { 0, check, &rextdata };
static enum mode mode = repair;
static char bericht[256];
static uint8 cluster[(CLUSTER + 2) * 512];	/* rootblock and reserved bitmap, blocks 2..27, two other blocks */
static int scans;
static uint32 bad;			/* a sector of the cluster that cannot be read until it is written */
static struct { bool verbose; uint32 nbits; } ss;
static error_t writeblock(cachedblock_t *b) { (void)b; return e_none; }
static void status(int l, char *t, long m) { (void)l; (void)t; (void)m; }
static void progress(int l, long p) { (void)l; (void)p; }
static struct {
	uint32 blocksize, blockshift, rescluster, disksize, lastreserved, firstblock;
	bitmap_t *resbitmap; error_t (*writeblock)(cachedblock_t *);
	void (*status)(int, char *, long); void (*progress)(int, long); uint32 firstblocknative;
} volume = { 512, 9, 2, 11951104, 0, 0, NULL, writeblock, status, progress };
static size_t asked;		/* the most memory asked for at once */
static void *pfscalloc(size_t n, size_t s) { if (n * s > asked) asked = n * s; return calloc(n, s); }
#define pfsfree free
static error_t c_GetBlock(uint8 *data, uint32 nr, uint32 bytes)
{
	if (nr < ROOTBLOCK || nr >= ROOTBLOCK + CLUSTER + 2 || (bad && nr == bad))
		return e_fatal_error;
	memcpy(data, cluster + (nr - ROOTBLOCK) * 512, bytes);
	return e_none;
}
static bool staysbad;			/* an old disk: a bad sector does not come back */
static bool c_ClearBlock(uint32 nr, uint32 bytes) { return nr != bad || (bytes == 512 && !staysbad); }
static int writes;
static error_t c_WriteBlock(uint8 *data, uint32 nr, uint32 bytes)
{
	memcpy(cluster + (nr - ROOTBLOCK) * 512, data, bytes);
	if (nr == bad)
		bad = 0;
	writes++;
	return e_none;
}
static uint32 SearchLastReserved(void *v) { (void)v; scans++; return 46684; }
static void KillReservedBitmap(void) { }
static int errors, fixes;
static void adderror(char *t, ...) { (void)t; errors++; }
static bool silent;				/* one had no text */
static void fixederror(char *t) { silent |= !t; if (mode == check) errors++; else fixes++; }
static void ResBlockUsed(uint32 b) { (void)b; }
static bitmap_t *bg_InitBitmap(uint32 a, uint32 b, uint32 c) { static bitmap_t bm; bm.start = a; bm.stop = b; bm.step = c; return &bm; }

#include "gen/IsReservedId.c"
#include "gen/BitmapLastReserved.c"
#include "gen/ResBitFree.c"
static bool WrongRext(rootblock_t *lrb, uint32 nbits) { (void)lrb; (void)nbits; return false; }	/* pfsdoctor_newest_live.c */
#include "gen/ReadRootCluster.c"
#include "gen/SizeFits.c"
#include "gen/InitReservedBitmap.c"
#include "gen/BitsSet.c"
#include "gen/RepairReservedBitmap.c"

/* an area of n * 32 clusters as format leaves it, some clusters in use */
static void area_of(int n, uint16 id)
{
	bitmapblock_t *bm = (bitmapblock_t *)(cluster + 512);
	int i;

	memset(cluster, 0, sizeof(cluster));
	memset(cluster + CLUSTER * 512, 0x5a, 2 * 512);
	bm->id = id;
	for (i = 0; i < n; i++)
		bm->bitmap[i] = ~0u;
	bm->bitmap[0] = 0x0fffffff;
	bm->bitmap[n - 1] = 0xfff0ff00;
	for (root.reserved_free = 0, i = 0; i < n; i++)
		root.reserved_free += __builtin_popcount(bm->bitmap[i]);
}
#define area(id) area_of(98560 / 32, id)

static void run(uint32 last, uint16 cl)
{
	root.firstreserved = 2;
	root.lastreserved = last;
	root.reserved_blksize = 1024;
	root.rblkcluster = cl;
	scans = 0;
	InitReservedBitmap();
}

int main(void)
{
	{
		enum { BIG = 11951104, SMALL = 600000, LAST = 197121 };		/* the area is a third of the small volume */
#define FREE(size) (((size) - LAST - 1) / 20)
		static const struct { uint32 last, free, size; uint16 cl, id; uint32 want; bool told; const char *what; } t[] = {
			{ LAST, FREE(BIG), BIG, CLUSTER, BMBLKID, LAST, false, "as format leaves it" },
			{ LAST, FREE(SMALL), SMALL, CLUSTER, BMBLKID, LAST, false, "an area of a third" },
			{ LAST, SMALL / 20, SMALL, CLUSTER, BMBLKID, LAST, false, "an area of a third, the twentieth of pfsdoctor" },
			{ LAST, 0, SMALL, CLUSTER, BMBLKID, LAST, false, "a damaged twentieth" },
			{ 2, FREE(BIG), BIG, CLUSTER, BMBLKID, LAST, true, "2" },
			{ 1, BIG / 20, BIG, CLUSTER, BMBLKID, LAST, true, "1, with the twentieth of pfsdoctor" },
			{ 0, BIG / 20, BIG, CLUSTER, BMBLKID, LAST, true, "0, with the twentieth of pfsdoctor" },
			{ 2 * LAST + 1, FREE(BIG), BIG, CLUSTER, BMBLKID, LAST, true, "twice as much" },
			{ 2 * LAST - 1, BIG / 20, BIG, CLUSTER, BMBLKID, LAST, true, "twice as much, with the twentieth of pfsdoctor" },
			{ LAST / 2 | 1, FREE(BIG), BIG, CLUSTER, BMBLKID, LAST, true, "half of it" },
			{ LAST - 8, FREE(BIG), BIG, CLUSTER, BMBLKID, LAST, true, "8 blocks less, the same twentieth" },
			{ LAST + 4096, FREE(BIG), BIG, CLUSTER, BMBLKID, LAST, true, "one bit, 4096 blocks" },
			{ 2, FREE(BIG), BIG, 8, BMBLKID, LAST, true, "2, and the cluster cut" },
			{ 2, FREE(BIG), BIG, CLUSTER + 2, BMBLKID, LAST, true, "2, and the cluster too large" },
			{ 2, FREE(BIG), BIG, CLUSTER, 0, 46684, true, "2 without a bitmap: the scan decides" },
			{ 0, BIG / 20, BIG, CLUSTER, 0, 46684, true, "0 without a bitmap: the scan decides" },
			{ LAST, FREE(SMALL), SMALL, CLUSTER, 0, LAST, false, "an area of a third without a bitmap" },
			{ LAST, SMALL / 20, SMALL, CLUSTER, 0, LAST, false, "an area of a third without a bitmap, the twentieth of pfsdoctor" },
			{ LAST, 0, BIG, CLUSTER, 0, LAST, false, "a damaged twentieth without a bitmap" },
			{ LAST, 0, SMALL, CLUSTER, 0, 46684, true, "an area of a third without a bitmap, a damaged twentieth: the scan decides" } };
		uint32 n;

		for (unsigned i = 0; i < sizeof(t) / sizeof(*t); i++)
		{
			volume.disksize = t[i].size;
			root.alwaysfree = t[i].free;
			errors = fixes = 0;
			area(t[i].id);
			((bitmapblock_t *)(cluster + 512))->bitmap[0] = 0x0007ffff;	/* the 13 of the rootblock cluster in use */
			run(t[i].last, t[i].cl);
			CHECK(root.lastreserved == t[i].want && volume.lastreserved == t[i].want && volume.resbitmap->stop == t[i].want && scans == (t[i].want != LAST) &&
				errors == t[i].told && root.rblkcluster == (t[i].want == LAST ? CLUSTER : 8),
				"last reserved %s: got %u, scans %d, cluster %u, %d errors", t[i].what, root.lastreserved, scans, root.rblkcluster, errors);
		}
		volume.disksize = BIG;
		root.alwaysfree = FREE(BIG);

		asked = 0;
		root.rblkcluster = 528;		/* 264K, the most format can make */
		pfsfree(ReadRootCluster(&n));
		CHECK(asked == 528 * 512, "the largest cluster is read (%u bytes)", (unsigned)asked);
		root.rblkcluster = 0xffff;
		CHECK(!ReadRootCluster(&n) && asked == 528 * 512, "impossible cluster size: not read (%u bytes)", (unsigned)asked);
		area(BMBLKID);
	}

	{
		int i;

		for (i = 0; i < 4; i++)		/* a new name writes only the rootblock; as after a commit; cut off, REPAIR and CHECK */
		{
			root.datestamp = 7;
			rextdata.datestamp = i < 3 ? 6 + i : 8;
			ss.nbits = 98560;
			silent = false;
			errors = fixes = 0;
			mode = i == 3 ? check : repair;
			run(197121, CLUSTER);
			CHECK(i < 2 ? !(errors + fixes) && root.datestamp == 7 && ss.nbits == 98560 :
				(i == 2 ? fixes : errors) == 1 && errors + fixes == 1 && !silent && root.datestamp == 8 && !ss.nbits,
				"extension of %u, rootblock of 7: now %u, %u bits, %d errors, %d fixes", rextdata.datestamp, root.datestamp, ss.nbits, errors, fixes);
		}
		mode = repair;
	}

	/* one sector unreadable: that of the id, one in the middle, and in a smaller area one behind the bits */
	{
		static uint32 map[98560 / 32];
		static uint8 whole[CLUSTER * 512];
		static const uint32 sector[] = { ROOTBLOCK + 1, ROOTBLOCK + 12, ROOTBLOCK + CLUSTER - 1 };
		error_t e;
		int i;

		/* REPAIR, CHECK, REPAIR of an old disk */
		for (i = 0; i < 9; i++)
		{
			int n = i % 3 == 2 ? 2900 : 98560 / 32;
			bitmap_t used = { 2, 2 + n * 64 - 1, 2, n, map };

			volume.resbitmap = &used;
			area_of(n, BMBLKID);
			memcpy(map, ((bitmapblock_t *)(cluster + 512))->bitmap, n * 4);
			root.rblkcluster = CLUSTER;
			memcpy(cluster, &root, sizeof(root));
			memcpy(whole, cluster, sizeof(whole));
			mode = i / 3 == 1 ? check : repair;
			staysbad = i / 3 == 2;
			bad = sector[i % 3];
			memset(cluster + (bad - ROOTBLOCK) * 512, 0xe5, 512);
			errors = fixes = writes = 0;
			e = RepairReservedBitmap(true);
			if (i < 3)
				CHECK(!e && !bad && !errors && fixes && !memcmp(cluster, whole, sizeof(whole)) && !memcmp(rbl, whole, sizeof(root)),
					  "sector %u of the bitmap unreadable, REPAIR: %s, error %d, %d errors, %d fixes", sector[i], memcmp(cluster, whole, sizeof(whole)) ? "not as it was" : "as it was", e, errors, fixes);
			else
				CHECK(e && bad && errors + fixes == 1, "sector %u of the bitmap unreadable, %s: error %d, %d errors",
					  sector[i % 3], staysbad ? "REPAIR of an old disk" : "CHECK", e, errors + fixes);
		}

		/* found: the free cluster 40 in use, and nobody has clusters 0 and 1. These two stay in use until all that can come back has */
		mode = repair; staysbad = false; bad = 0;
		for (i = 0; i < 2; i++)
		{
			ULONG free;

			bitmap_t used = { 2, 2 + 98560 * 2 - 1, 2, 98560 / 32, map };
			ULONG *disk = ((bitmapblock_t *)(cluster + 512))->bitmap;

			volume.resbitmap = &used;
			area(BMBLKID);
			memcpy(cluster, &root, sizeof(root));
			memcpy(map, disk, sizeof(map));
			map[0] |= 0xc0000000; map[1] &= ~0x00800000;
			free = root.reserved_free;
			e = RepairReservedBitmap(i);
			CHECK(!e && disk[0] == (i ? 0xcfffffff : 0x0fffffff) && disk[1] == 0xff7fffff && root.reserved_free == free - 1 + 2 * i,
				"blocks of nobody %s: %08x %08x, %u free, %u before (error %d)", i ? "at the end" : "in a pass", disk[0], disk[1], root.reserved_free, free, e);
		}
	}

	/* any reserved bitmap against any other on the disk, for areas that end anywhere: afterwards it has the bits of the area, without [all] only those of blocks in use, all others stay */
	{
		enum { LONGS = 200 };
		static uint32 map[LONGS], was[LONGS];
		uint32 *disk = ((bitmapblock_t *)(cluster + 512))->bitmap, i, n, o = 0;

		for (i = 1; i <= 2000; i++)
		{
			uint32 r = i * 2654435761u, count = 1 + (r >> 8) % (LONGS * 32), had = 0, free = 0, nobody = 0, lost = 0;
			bitmap_t used = { 2, 2 + count * 2 - 1, 2, (count + 31) / 32, map };
			bool all = i & 1, told = i % 5 == 0, other = false;
			error_t e;

			for (n = 0; n < LONGS; n++)
			{
				r = r * 1103515245 + 12345;
				map[n] = r >> 31 ? 0u - (r >> 30 & 1) : r ^ r << 13;
				disk[n] = was[n] = r >> 26 & 3 ? map[n] : r >> 25 & 1 ? ~map[n] : r ^ r << 7;
			}
			for (n = 0; n < count; n++)
				had += was[n / 32] << n % 32 >> 31;
			root.reserved_free = had + told;
			volume.resbitmap = &used;
			errors = fixes = 0;
			e = RepairReservedBitmap(all);
			for (n = 0; n < LONGS * 32; n++)
			{
				bool on = was[n / 32] << n % 32 >> 31, want = map[n / 32] << n % 32 >> 31;

				if (n >= count || (want && !all))
					want = on;
				other |= want != disk[n / 32] << n % 32 >> 31;
				nobody += want && !on; lost += !want && on; free += n < count && want;
			}
			o += e || errors || other || root.reserved_free != free || fixes != !!nobody + !!lost + told;
		}
		CHECK(!o, "any reserved bitmap: %u of 2000 areas with other bits, messages or free blocks", o);
	}

	if (fails) { printf("pfsdoctor_reserved_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor takes a broken last reserved block from the reserved bitmap\n");
	return 0;
}
