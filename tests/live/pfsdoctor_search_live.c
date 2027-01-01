/* LIVE @src pfsdoctor/fullscan.c @func SearchBlock @func SearchBlocks @func IsReservedId @func SearchLastReserved @src pfsdoctor/standardscan.c @func NewestOf @func FindNewest @func SlotsInUse @func RootSlots @func IsBefore @func FormattedOver @func LastRext
 *
 * Reserved blocks start at the rootblock, 2, and take rescluster blocks each:
 * 4 or 8 on a volume over 104 GB with 512 byte blocks. The search for a lost
 * block reads every one of them once from its start, wherever it begins, and
 * ends without a hit. Of the copies with one date it takes the one that was written
 * last: the first one in front of the place of the lost block, one in a free place
 * before one in use, those behind it last. The scans find the last reserved block too:
 * not a block of a file that starts with the letters of one, all files before it would
 * go. A bad sector does not end the scan, all directories behind it would go. It begins
 * where the area of a volume of any size still goes on, and goes to the end of the
 * volume: format with RESERVED can put directories there. The area ends with the 32
 * blocks that the last one is in, as format makes it: the handler does not mount a
 * volume with an area that ends inside of its last block. None takes a block newer than
 * the rootblock: the update it is of never committed. Only a rootblock that is built
 * itself takes the newest blocks there are.
 * Such a rootblock gets the extension that was in use at the last commit, and its date,
 * from the reserved bitmap behind it, and the index blocks that were in use: the newest
 * ones can be of an update that never committed, or of an older volume, a format starts
 * the dates at 1 again. Not when two blocks that were in use are newer: then the
 * extension of the last commit is lost, one alone has a damaged date.
 * With the bitmap lost too the first extension there is tells what is of an older
 * volume: where both the root directory and .DELDIR are from before those of it.
 * Without any, or when the clock was set back, the newest blocks count.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint16_t uint16; typedef uint32_t uint32; typedef int32_t int32; typedef int error_t;
enum { e_none, e_read_error };
#define ROOTBLOCK 2
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
typedef struct { uint32 blocknr, datestamp; } scanelement_t;
typedef union { UWORD id; indexblock_t indexblock; dirblock_t dirblock; extensionblock_t extensionblock; } reservedblock_t;	/* pfs3.h */
typedef struct { uint32 blocknr; int mode; reservedblock_t *data; } cachedblock_t;

static rootblock_t root, *rbl = &root;
#define SIZEOF_RESBLOCK (rbl->reserved_blksize)
static uint32 maxdatestamp;
static bool pfsblocks;
bool IsReservedId(void *data);
#define pfscalloc calloc
#define pfsfree free

#define N 2048			/* reserved blocks */
static struct { uint16 id, second; uint32 seqnr, datestamp; bool bad, isfree; int root, deldir, written; } area[N];
static int reads[N], wrong;

static void status(int l, char *t, long m) { (void)l; (void)t; (void)m; }
static void progress(int l, long p) { (void)l; (void)p; }
static error_t getblock(cachedblock_t *b, uint32 nr);
typedef struct {
	uint32 rescluster, disksize;
	void (*status)(int, char *, long); void (*progress)(int, long);
	error_t (*getblock)(cachedblock_t *, uint32);
	uint32 blocksize, fulldisksizenative;
} volume_t;
static volume_t volume = { 2, 0, status, progress, getblock, 512, 0 };

static void setdate(UWORD *date, int d)
{
	date[0] = d < 0 ? 40 : 6208 + d / 100;
	date[1] = d < 0 ? 9 : d / 10 % 10;
	date[2] = d < 0 ? 9 : d % 10;
}

static error_t getblock(cachedblock_t *b, uint32 nr)
{
	uint32 k = (nr - ROOTBLOCK) / volume.rescluster;

	memset(b->data, 0, sizeof(indexblock_t));
	if (nr < ROOTBLOCK || (nr - ROOTBLOCK) % volume.rescluster || k >= N)
	{
		wrong++;
		return e_read_error;
	}
	reads[k]++;
	if (area[k].bad)
		return e_read_error;
	b->data->id = area[k].id;
	((uint16 *)b->data)[1] = area[k].second;
	b->data->indexblock.seqnr = area[k].seqnr;
	b->data->indexblock.datestamp = area[k].datestamp;
	if (area[k].id == EXTENSIONID)	/* its date is not where the other blocks have theirs */
	{
		b->data->extensionblock.ext_options = 0x130002;
		b->data->extensionblock.datestamp = area[k].datestamp;
		setdate(b->data->extensionblock.root_date, area[k].root);
		setdate(&b->data->extensionblock.dd_creationday, area[k].deldir);
		setdate(b->data->extensionblock.volume_date, area[k].written ? area[k].written : max(area[k].root, area[k].deldir));
	}
	return e_none;
}

static struct { uint32 nbits; bool unformat; } ss = { N, false };
static bool WasFree(uint32 nr) { return ss.nbits && area[(nr - ROOTBLOCK) / volume.rescluster].isfree; }
#include "gen/SearchBlock.c"
#include "gen/SearchBlocks.c"
#include "gen/IsReservedId.c"
#include "gen/SearchLastReserved.c"
#include "gen/NewestOf.c"
#include "gen/FindNewest.c"
#include "gen/SlotsInUse.c"
#include "gen/RootSlots.c"
#include "gen/IsBefore.c"
#include "gen/FormattedOver.c"
#include "gen/LastRext.c"

#define NR(k) (ROOTBLOCK + (k) * volume.rescluster)

static void put(int k, uint16 id, uint32 seqnr, uint32 ds)
{
	area[k].id = id;
	area[k].seqnr = seqnr;
	area[k].datestamp = ds;
}

int main(void)
{
	static const uint32 at[] = { 0, 1, 500, N - 1 };
	/* the date is DAYS since the last day of 1994, MINUTE, TICK as DMT; -1: 1978; written: 0 is the later one of the two. The place found, its datestamp, the place of the bitmap index block 0 */
	static const struct { struct { int k; uint32 ds; int root, deldir, written; } ext[5]; int found; uint32 date; int index; const char *what; } over[] = {
		{ { { 100, 1, 555, 555 }, { 104, 40, 600, 700 }, { 108, 41, 555, 710 }, { 112, 612, 554, 554 }, { 116, 13, 554, 554 } }, 108, 41, 101, "an older volume, a tick before" },
		{ { { 100, 1, 555, 555 }, { 112, 612, 549, 499 } }, 100, 1, 0, "a minute, a day before, nothing changed since" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 112, 612, 555, 554 } }, 0, 0, 0, "the root directory as old as the volume" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 112, 612, 554, 555 } }, 0, 0, 0, ".DELDIR as old as the volume" },
		{ { { 100, 5, 555, 560 }, { 104, 40, 560, 700 }, { 112, 612, 554, 554 } }, 104, 40, 101, "the format is gone" },
		{ { { 100, 5, 555, 560 }, { 104, 40, 560, 700 }, { 112, 612, 557, 557 } }, 0, 0, 0, "not before both dates of the first" },
		{ { { 100, 5, 560, 555 }, { 104, 40, 560, 700 }, { 112, 612, 557, 557 } }, 0, 0, 0, "not before both dates of the first, .DELDIR the earlier" },
		{ { { 100, 612, 150, 150 }, { 104, 1, 555, 555 }, { 108, 40, 560, 700 } }, 0, 0, 0, "the first one is of the older volume" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 700, 700 }, { 112, 1, 150, 150 }, { 116, 612, 350, 350 } }, 104, 40, 101, "the format of the older one is there too" },
		{ { { 100, 1, -1, -1 }, { 104, 40, 700, 700 }, { 112, 612, 554, 554 } }, 0, 0, 0, "formatted without a clock" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 108, 45, -1, -1 } }, 0, 0, 0, "without a clock since" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 112, 39, 554, 554 } }, 0, 0, 0, "an older volume with lower numbers" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 112, 40, 554, 554 } }, 104, 40, 101, "with the same number" },
		{ { { 100, 1, 555, 555 }, { 104, 612, 150, 150 }, { 108, 39, 555, 700 }, { 112, 40, 555, 700 }, { 116, 700, 150, 150 } }, 112, 40, 114, "an old one in between" },
		{ { { 100, 1, 555, 555 }, { 104, 612, 150, 150 }, { 108, 39, 555, 700 } }, 108, 39, 114, "an old one in between, none behind" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 108, 38, 560, 700 }, { 112, 612, 554, 554 } }, 104, 40, 101, "not the last place, the highest number" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 108, 60, 300, 700, 300 }, { 112, 63, 300, 300 } }, 0, 0, 0, "the clock set back" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 108, 41, 300, 300 }, { 112, 42, 300, 300 } }, 0, 0, 0, "the clock set back, both dates with the next commit" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 560, 700 }, { 108, 612, 150, 150 }, { 112, 41, 150, 150 } }, 104, 40, 101, "an older volume that has the next number too" },
		{ { { 0 } }, 0, 0, 0, "no extension" },
		{ { { 100, 1, 555, 555 }, { 104, 40, 600, 700 }, { 112, 612, 554, 554 } }, 0, 0, 0, "UNFORMAT" },
	};
	scanelement_t el[4];
	uint32 rc, got, start;
	int i, j, once;

	for (rc = 1; rc <= 8; rc *= 2)
	{
		volume.rescluster = rc;
		root.firstreserved = ROOTBLOCK;
		root.lastreserved = ROOTBLOCK + N * rc - 1;
		root.reserved_blksize = max(1024, rc * 512);
		root.datestamp = 10000;
		ss.nbits = N;
		for (i = 0; i < 4; i++)
			for (j = 0; j < 4; j++)
			{
				start = j == 3 ? 0xfffffff0 : at[j] ? NR(at[j]) : 0;
				memset(area, 0, sizeof(area));
				put(at[i], ABLKID, 7, 500);
				put(300, ABLKID, 8, 600);
				got = SearchBlock(ABLKID, 7, start, 0, 0, 0);
				CHECK(got == NR(at[i]), "%u blocks each, backup %u, search from %u: %u, want %u", rc, at[i], start, got, NR(at[i]));
			}

		memset(reads, 0, sizeof(reads));
		wrong = 0;
		got = SearchBlock(ABLKID, 9, NR(N - 1), 0, 0, 0);
		for (once = i = 0; i < N; i++)
			once += reads[i] == 1;
		CHECK(!got && once == N && !wrong, "%u blocks each, no backup: ends (%u), %d of %d blocks read once, %d others", rc, got, once, N, wrong);

		/* the newest one that is not newer than the rootblock */
		put(40, ABLKID, 9, 700);
		put(800, ABLKID, 9, 900);
		put(900, ABLKID, 9, 10001);
		got = SearchBlock(ABLKID, 9, NR(40), 0, 0, 0);
		CHECK(got == NR(800), "%u blocks each: the newest backup (%u)", rc, got);
		/* one commit wrote it to 780, 800 and 820, which is lost, an older volume had one of that date in 823; then to 1, behind the end of the area, and 5 is lost */
		put(780, ABLKID, 9, 900); put(823, ABLKID, 9, 900);
		got = SearchBlock(ABLKID, 9, NR(820), 0, 0, 0);
		CHECK(got == NR(800), "%u blocks each: of two with one date the later one (%u)", rc, got);
		area[823].isfree = true;
		got = SearchBlock(ABLKID, 9, NR(820), 0, 0, 0);
		CHECK(got == NR(800), "%u blocks each: one behind it does not count, free or not (%u)", rc, got);
		area[780].isfree = true;
		got = SearchBlock(ABLKID, 9, NR(820), 0, 0, 0);
		CHECK(got == NR(780), "%u blocks each: the one of these in a free place, in front of it (%u)", rc, got);
		area[800].isfree = true;
		got = SearchBlock(ABLKID, 9, NR(820), 0, 0, 0);
		CHECK(got == NR(800), "%u blocks each: all in free places, the later one (%u)", rc, got);
		area[780].isfree = area[800].isfree = area[823].isfree = false;
		got = SearchBlock(ABLKID, 9, NR(5), 0, 0, 0);
		CHECK(got == NR(823), "%u blocks each: none in front of it, the last one of the area (%u)", rc, got);
		put(1, ABLKID, 9, 900);
		got = SearchBlock(ABLKID, 9, NR(5), 0, 0, 0);
		CHECK(got == NR(1), "%u blocks each: the later one at the start of the area (%u)", rc, got);
		put(780, 0, 0, 0); put(823, 0, 0, 0); put(1, 0, 0, 0);
		put(850, ABLKID, 8, 0);
		put(300, 0, 0, 0);
		got = SearchBlock(ABLKID, 8, NR(900), 0, 0, 0);
		CHECK(got == NR(850), "%u blocks each: one without a date (%u)", rc, got);
		put(850, 0, 0, 0);
		/* it goes on for 512 blocks behind the last copy that can be the one, taken or not */
		put(1400, ABLKID, 6, 9950); put(1000, ABLKID, 6, 9950); put(600, ABLKID, 6, 9960); put(80, ABLKID, 6, 9970);
		got = SearchBlock(ABLKID, 6, NR(1450), 0, 0, 0);
		CHECK(got == NR(600), "%u blocks each: a newer one behind two with one date (%u)", rc, got);
		/* without a place to start from the newest one can be anywhere */
		got = SearchBlock(ABLKID, 6, 0, 0, 0, 0);
		CHECK(got == NR(80), "%u blocks each: no place known, the newest of all (%u)", rc, got);
		put(1400, 0, 0, 0); put(1000, 0, 0, 0); put(600, 0, 0, 0); put(80, 0, 0, 0);
		/* the date of an extension is not where the other blocks have theirs */
		put(1300, EXTENSIONID, 0, 10001); put(1200, EXTENSIONID, 0, 9990);
		got = SearchBlock(EXTENSIONID, 0, NR(1310), 0, 0, 0);
		CHECK(got == NR(1200), "%u blocks each: the extension not newer than the rootblock (%u)", rc, got);
		put(1300, 0, 0, 0); put(1200, 0, 0, 0);

		memset(el, 0, sizeof(el));
		put(N - 1, BMBLKID, 2, 5);
		SearchBlocks(el, 0, 3, root.firstreserved, root.lastreserved, BMBLKID);
		CHECK(el[2].blocknr == NR(N - 1), "%u blocks each: the scan reads the last reserved block (%u)", rc, el[2].blocknr);

		/* of a lost index block's children the newest that committed */
		put(10, ABLKID, 1, 9000);
		put(20, ABLKID, 1, 10000);
		put(30, ABLKID, 1, 10001);
		memset(el, 0, sizeof(el));
		SearchBlocks(el, 0, 3, root.firstreserved, root.lastreserved, ABLKID);
		CHECK(el[1].blocknr == NR(20), "%u blocks each: the newest child not newer than the rootblock (%u)", rc, el[1].blocknr);
		root.datestamp = ~0;
		memset(el, 0, sizeof(el));
		SearchBlocks(el, 0, 3, root.firstreserved, root.lastreserved, ABLKID);
		CHECK(el[1].blocknr == NR(30) && maxdatestamp == 10001, "%u blocks each: a new rootblock takes the newest (%u, date %u)", rc, el[1].blocknr, maxdatestamp);

		memset(area, 0, sizeof(area));
		for (i = 0; i < 8; i++)
		{
			static const uint16 ids[] = { DBLKID, ABLKID, IBLKID, BMBLKID, BMIBLKID, DELDIRID, EXTENSIONID, SBLKID };

			put(710 + i, ids[i], 0, 0);
			area[710 + i].second = 1 + i;
		}
		pfsblocks = false;
		SearchBlocks(el, 0, 3, root.firstreserved, root.lastreserved, BMIBLKID);
		CHECK(!pfsblocks, "%u blocks each: files that start like a block of the area do not make it one of PFS", rc);
		put(700, DBLKID, 0, 0);
		SearchBlocks(el, 0, 3, root.firstreserved, root.lastreserved, BMIBLKID);
		CHECK(pfsblocks, "%u blocks each: one block of any type does", rc);
		area[600].bad = true;
		volume.blocksize = 512;
		volume.disksize = volume.fulldisksizenative = NR(N + 32);	/* the area can be all but the last 32 blocks */
		wrong = 0;
		got = SearchLastReserved(&volume);
		CHECK(got == NR(704) - 1 && !wrong, "%u blocks each: the area ends at %u, want %u (%d others read)", rc, got, NR(704) - 1, wrong);
		put(703, ABLKID, 0, 0);
		start = SearchLastReserved(&volume);
		put(704, ABLKID, 0, 0);
		got = SearchLastReserved(&volume);
		CHECK(start == NR(704) - 1 && got == NR(736) - 1, "%u blocks each: the last of 32 in use, the first of the next (%u, %u)", rc, start, got);
		put(1400, DBLKID, 0, 0);
		put(N - 3, DBLKID, 0, 0);
		got = SearchLastReserved(&volume);
		CHECK(got == NR(N) - 1 && !wrong, "%u blocks each: an area of nearly all of the volume (%u, %d others read)", rc, got, wrong);
		/* 1025 blocks that are not reserved end the scan, one less does not */
		memset(area, 0, sizeof(area));
		put(100, DBLKID, 0, 0);
		put(1124, DBLKID, 0, 0);
		start = SearchLastReserved(&volume);
		put(1125, DBLKID, 0, 0);
		area[1124].id = 0;
		got = SearchLastReserved(&volume);
		CHECK(start == NR(1152) - 1 && got == NR(1152) - 1, "%u blocks each: 1023 or 1024 free ones between (%u, %u)", rc, start, got);
		area[1125].id = 0;
		put(1126, DBLKID, 0, 0);
		got = SearchLastReserved(&volume);
		CHECK(got == NR(128) - 1, "%u blocks each: 1025 free ones between (%u)", rc, got);
		/* partitions of 2^i sectors: where the scan begins is still in the area format makes (CalcNumReserved; older volumes with larger sectors have a smaller one) */
		memset(area, 0, sizeof(area));
		for (i = 20; i < 32; i++)
			for (volume.blocksize = 512; volume.blocksize <= rc * 512; volume.blocksize *= 2)
			{
				volume.disksize = volume.fulldisksizenative = 1UL << i;
				volume.rescluster = rc * 512 / volume.blocksize;
				for (start = 32, j = 11; j <= i; j++)
					start += start * (j >= 20 ? 10 : 14) / 16;
				got = SearchLastReserved(&volume);
				CHECK((got - 32 * volume.rescluster) / 1024 * volume.blocksize < start, "2^%d sectors of %u: without a block of the area it ends at %u, that of format has %u KiB", i, volume.blocksize, got, start);
			}
		volume.rescluster = rc;

		/* the last commit has the date 40, that of the extension alone (0). Then with a lost extension (1) or an older one in its place (3),
		 * and with the damaged date of another block (1, 4); nothing known of what was in use (2), nothing in use (5) */
		for (i = 0; i < 6; i++)
		{
			bool known = i != 2 && i != 5, found = i == 0 || i == 4;

			memset(area, 0, sizeof(area));
			put(100, EXTENSIONID, 0, 30);	/* the commit before */
			put(101, DBLKID, 0, i == 1 ? 4000 : i ? 40 : 39);
			put(102, EXTENSIONID, 0, i == 3 ? 36 : 40);
			put(103, ABLKID, 0, i == 4 ? 4000 : i ? 40 : 39);
			put(104, DBLKID, 0, 41);		/* an update that never committed */
			put(105, EXTENSIONID, 0, 41);
			put(106, EXTENSIONID, 0, 612);	/* the older volume */
			put(107, ABLKID, 0, 612);
			for (j = 0; j < 2; j++)
			{
				put(110 + 10 * j, j ? BMIBLKID : IBLKID, 0, 38);
				put(111 + 10 * j, j ? BMIBLKID : IBLKID, 0, 39);
				put(112 + 10 * j, j ? BMIBLKID : IBLKID, 0, 20);
				put(113 + 10 * j, j ? BMIBLKID : IBLKID, 0, 30);	/* the older volume */
				put(114 + 10 * j, j ? BMIBLKID : IBLKID, j ? MAXSMALLBITMAPINDEX : MAXSMALLINDEXNR, 31);
				put(115 + 10 * j, j ? BMIBLKID : IBLKID, 50, 32);	/* no such one of the main bitmap on a small volume */
				area[113 + 10 * j].isfree = area[111 + 10 * j].isfree = true;
			}
			root.options = rc == 8 ? MODE_SUPERINDEX : 0;
			for (j = 0; j <= MAXBITMAPINDEX; j++)
				root.idx.large.bitmapindex[j] = 7;
			put(109, DBLKID, 0, 700);		/* a file that starts like a block of the area */
			area[109].second = 1;
			area[104].isfree = area[105].isfree = area[106].isfree = area[107].isfree = true;
			area[102].bad = i == 1;
			for (j = 0; i == 5 && j < N; j++)
				area[j].isfree = true;
			ss.nbits = i == 2 ? 0 : N;
			root.datestamp = 5000;
			wrong = 0;
			got = LastRext();
			CHECK(got == (found ? NR(102) : 0) && root.datestamp == (known ? 40 : 5000) && !wrong, "%u blocks each: the extension of the last commit (%d): %u, date %u (%d others read)",
				rc, i, got, root.datestamp, wrong);
			for (j = got = 0; j <= MAXBITMAPINDEX; j++)
				got += root.idx.large.bitmapindex[j] == 7;
			CHECK(root.idx.large.bitmapindex[0] == (known ? NR(120) : 7) && root.idx.large.bitmapindex[MAXSMALLBITMAPINDEX] == (known ? NR(124) : 7) &&
				(rc == 8 || (root.idx.small.indexblocks[0] == (known ? NR(110) : 7) && root.idx.small.indexblocks[MAXSMALLINDEXNR] == (known ? NR(114) : 7))) &&
				got == MAXBITMAPINDEX + 1 - (!known ? 0 : rc == 8 ? 3 : 5), "%u blocks each: the index blocks in use (%d), %u of the others stay", rc, i, got);
		}

		/* nothing known of what was in use: extensions by datestamp, date of the root directory and of .DELDIR */
		for (i = 0; i < (int)(sizeof(over) / sizeof(over[0])); i++)
		{
			memset(area, 0, sizeof(area));
			for (j = 0; j < 5 && over[i].ext[j].k; j++)
			{
				put(over[i].ext[j].k, EXTENSIONID, 0, over[i].ext[j].ds);
				area[over[i].ext[j].k].root = over[i].ext[j].root;
				area[over[i].ext[j].k].deldir = over[i].ext[j].deldir;
				area[over[i].ext[j].k].written = over[i].ext[j].written;
			}
			put(101, BMIBLKID, 0, 30);
			put(114, BMIBLKID, 0, 37);	/* the older volume */
			put(115, BMIBLKID, 1, 37);
			root.idx.large.bitmapindex[0] = root.idx.large.bitmapindex[1] = 7;
			root.datestamp = 5000;
			ss.nbits = 0;
			ss.unformat = !strcmp(over[i].what, "UNFORMAT");
			got = LastRext();
			CHECK(got == (over[i].found ? NR(over[i].found) : 0) && root.datestamp == (over[i].found ? over[i].date : 5000) &&
				root.idx.large.bitmapindex[0] == (over[i].index ? NR(over[i].index) : over[i].found ? 0 : 7) &&
				root.idx.large.bitmapindex[1] == (over[i].index == 114 ? NR(115) : over[i].found ? 0 : 7) && root.lastreserved == NR(N) - 1,
				"%u blocks each: %s: %u, date %u, bitmap index %u %u, the area ends at %u", rc, over[i].what, got, root.datestamp,
				root.idx.large.bitmapindex[0], root.idx.large.bitmapindex[1], root.lastreserved);
		}
		ss.unformat = false;
	}

	if (fails) { printf("pfsdoctor_search_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor finds lost blocks with reserved blocks of any size\n");
	return 0;
}
