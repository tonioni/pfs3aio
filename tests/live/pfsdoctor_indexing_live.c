/* LIVE @src pfsdoctor/standardscan.c @func NameHash @func CmpAnode @func LoadDirNode @func CheckIndex @func CountIndex
 * @func ShowIndexStats @func DirEntryFits
 *
 * CheckIndex on an indexed directory (PFS\3, a B+tree on the name hash)
 * built in memory: a first block, an index block or a root block over index
 * blocks, and leaves whose names are sorted by hash within the range of
 * their item. The real functions are lifted from pfsdoctor/standardscan.c;
 * anodes, blocks and the error reports are mocks.
 *  - a consistent directory, with one index block or under a root block: no
 *    report, nothing written, in check and repair;
 *  - a leaf out of hash order, a name outside the range of its item, items
 *    out of key order (the key of a first item is not used), an index block that starts below its root item
 *    or whose second key is, a
 *    block of the chain that is no leaf of the index, a leaf in the index
 *    twice, a first block with a tag: reported; repair drops the index (the
 *    first block no longer names it), every block gets tag 0, and a second
 *    pass is clean;
 *  - a full leaf whose last entry leads past the end of the block, or has a
 *    name that does: no valid index, and nothing outside the block is read
 *    (each buffer of CheckIndex ends at an unmapped page);
 *  - what the handler leaves and takes as valid: an empty block with tag 0
 *    in the chain of an index (a merged leaf or an index block it could not
 *    free), an empty leaf in the index, an index block without items, and
 *    without an index an index block a stopped drop left: accepted;
 *  - a directory without an index: blocks with tag 0, and leaves and meta
 *    blocks an unfinished reindex left, are allowed; a block with another
 *    tag is reported and repair gives it tag 0;
 *  - an index block written before index_epoch is not valid; at or after
 *    the epoch it is; without a rootblock extension none is;
 *  - the counts of the summary and the line VERBOSE prints: an index, one
 *    under a root block, an index error in check, a directory of more
 *    blocks without one or longer than the handler indexes, an index repair
 *    dropped; the summary lines for each mix of counts;
 *  - NameHash gives the same fixed values as the handler's.
 */
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>

typedef uint32_t ULONG; typedef int32_t LONG; typedef uint16_t UWORD; typedef int16_t WORD;
typedef uint8_t UBYTE; typedef int8_t BYTE; typedef uint32_t uint32; typedef uint8_t uint8;
#include <stdbool.h>
typedef enum { e_none = 0, e_remove = 3 } error_t;
enum mode {check = 0, info, build, repair};

#pragma pack(push, 2)
struct direntry {
	UBYTE next; BYTE type; ULONG anode; ULONG fsize;
	UWORD creationday, creationminute, creationtick;
	UBYTE protection; UBYTE nlength; UBYTE startofname; UBYTE pad;
};
typedef struct dirblock {
	UWORD id, not_used; ULONG datestamp; ULONG ownanode; ULONG anodenr, parent; UBYTE entries[0];
} dirblock_t;
struct ixnode {
	UWORD zero, count;
	struct ixitem { ULONG key, anodenr; } item[0];
};
#pragma pack(pop)

#define IXT_INDEX 0xffff
#define IXT_ROOT 0xfffe
#define IXT_LEAF 0xfffd
#define IXT_META(t) ((t) >= IXT_ROOT)
#define IX_INDEX(b) ((b)->ownanode)
#define IX_ISMETA(b) (IXT_META((b)->not_used) && !*(UWORD *)(b)->entries)
#define IX_MAXCHAIN(max) ((ULONG)(max) * (max) * 3 / 8)
#define NEXTENTRY(de) ((struct direntry*)((UBYTE*)(de) + (de)->next))
#define FIRSTENTRY(blok) ((struct direntry*)((blok)->data->entries))

typedef struct { uint32 blocknr; enum mode mode; void *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; dirblock_t *data; } c_dirblock_t;
typedef struct canode { ULONG clustersize, blocknr, next, nr; } canode_t;

#define BLKSIZE 1024
#define MODE_INDEXING 8192
static struct { UWORD reserved_blksize; ULONG datestamp, options; } rootblock = { BLKSIZE, 0, MODE_INDEXING };
static typeof(rootblock) *rbl = &rootblock;
#define SIZEOF_RESBLOCK (rbl->reserved_blksize)
static enum mode mode;

/* ---- mocks: anode nr i -> block i, chain in 'next' ---- */
#define NBLK 16
static UBYTE disk[NBLK][BLKSIZE];
static ULONG nextof[NBLK];
static int reports, fixes, writes;
static char last[120];

static bool GetAnode(canode_t *an, uint32 nr, bool fix)
{
	(void)fix;
	if (nr >= NBLK)
		return false;
	an->clustersize = 1; an->blocknr = nr; an->next = nextof[nr]; an->nr = nr;
	return true;
}
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	memcpy(b->data, disk[nr], SIZEOF_RESBLOCK); b->blocknr = nr; b->mode = check; return e_none;
}
static error_t writeblock(cachedblock_t *b) { memcpy(disk[b->blocknr], b->data, SIZEOF_RESBLOCK); writes++; return e_none; }
/* what showmsg printed since the last run */
static char out[1024];
static void showmsg(char *f, ...)
{
	va_list ap;
	size_t n = strlen(out);

	va_start(ap, f);
	vsnprintf(out + n, sizeof out - n, f, ap);
	va_end(ap);
}
static struct {
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); void (*showmsg)(char *, ...);
} volume = { getblock, writeblock, showmsg };
static struct { bool verbose; } ss = { true };
static struct { ULONG numdirs; } stats;
static char objectname[64];
static void GetObjectName(void) { strcpy(objectname, "/d"); }
static uint32 MaxAnodeChain(void) { return 1000; }
/* buffers that end at an unmapped page: a read behind one faults */
#define NBUF 16
#define BUFROOM 0x10000
static UBYTE *bufs;
static void *bufof[NBUF];
static sigjmp_buf fault;
static void on_fault(int sig) { (void)sig; siglongjmp(fault, 1); }
static void *pfscalloc(size_t n, size_t s)
{
	int i;

	for (i = 0; i < NBUF && bufof[i]; i++)
		;
	if (i == NBUF || n * s > BUFROOM)
		return NULL;
	bufof[i] = bufs + (2 * i + 1) * BUFROOM - n * s;
	return memset(bufof[i], 0, n * s);
}
static void pfsfree(void *p)
{
	int i;

	for (i = 0; p && i < NBUF; i++)
		if (bufof[i] == p)
			bufof[i] = NULL;
}
static bool make_bufs(void)
{
	int i;

	bufs = mmap(NULL, 2 * NBUF * BUFROOM, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (bufs == MAP_FAILED)
		return false;
	for (i = 0; i < NBUF; i++)
		if (mprotect(bufs + (2 * i + 1) * BUFROOM, BUFROOM, PROT_NONE))
			return false;
	signal(SIGSEGV, on_fault);
	signal(SIGBUS, on_fault);
	return true;
}
static void addfileerror(char *t, ...) { reports++; snprintf(last, sizeof last, "%s", t); }
static void fixedfileerror(char *t, ...) { fixes++; snprintf(last, sizeof last, "%s", t); }
static struct { ULONG index_epoch; } rextblk;
static struct { typeof(rextblk) *data; } rext = { &rextblk };
#define IXS_INDEXED 0
#define IXS_NONE 1
#define IXS_TOOLARGE 2
#define IXS_ERROR 3
static struct
{
	bool done;
	uint32 multi, indexed, toolarge, errors;
} ixstats;

static void CountIndex(uint32 blocks, int state);
#include "gen/NameHash.c"
#include "gen/CmpAnode.c"
#include "gen/LoadDirNode.c"
#include "gen/DirEntryFits.c"
#include "gen/CheckIndex.c"
#include "gen/CountIndex.c"
#include "gen/ShowIndexStats.c"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static dirblock_t *blk(int nr) { return (dirblock_t *)disk[nr]; }
static struct ixnode *nd(int nr) { return (struct ixnode *)blk(nr)->entries; }

static ULONG hashof(const char *name)
{
	UBYTE d[32];

	d[0] = strlen(name);
	memcpy(d + 1, name, d[0]);
	return NameHash(d);
}

static void put(int nr, const char *name)
{
	struct direntry *de = (struct direntry *)blk(nr)->entries;
	while (de->next)
		de = NEXTENTRY(de);
	memset(de, 0, 40);
	de->next = (sizeof(struct direntry) + strlen(name) + 2) & ~1;
	de->nlength = strlen(name);
	memcpy(&de->startofname, name, strlen(name));
}

static void newblock(int nr, UWORD tag)
{
	blk(nr)->id = 0x4442;
	blk(nr)->anodenr = 5;
	blk(nr)->not_used = tag;
}

static char names[16][16];
static ULONG keys[16];

/* 16 names sorted by hash */
static void make_names(void)
{
	int i, j;
	char t[16];
	ULONG k;

	for (i = 0; i < 16; i++)
	{
		snprintf(names[i], sizeof names[i], "file%02d", i);
		keys[i] = hashof(names[i]);
	}
	for (i = 0; i < 16; i++)
		for (j = i + 1; j < 16; j++)
			if (keys[j] < keys[i])
			{
				k = keys[i]; keys[i] = keys[j]; keys[j] = k;
				strcpy(t, names[i]); strcpy(names[i], names[j]); strcpy(names[j], t);
			}
}

static void additem(int nr, ULONG key, ULONG an)
{
	nd(nr)->item[nd(nr)->count].key = key;
	nd(nr)->item[nd(nr)->count++].anodenr = an;
}

/* anode 5: first block, 2: index block, 6..9: leaves of 4 names each */
static void build_dir(void)
{
	int i, j;

	memset(disk, 0, sizeof disk);
	memset(nextof, 0, sizeof nextof);
	newblock(5, 0);
	IX_INDEX(blk(5)) = 2;
	put(5, "head1"); put(5, "HEAD2");
	nextof[5] = 2;
	newblock(2, IXT_INDEX);
	nextof[2] = 6;
	for (i = 0; i < 4; i++)
	{
		newblock(6 + i, IXT_LEAF);
		nextof[6 + i] = i < 3 ? 7 + i : 0;
		for (j = 0; j < 4; j++)
			put(6 + i, names[i * 4 + j]);
		additem(2, i ? keys[i * 4] : 0, 6 + i);
	}
}

/* anode 5: first block, 1: root over 2 (leaves 6, 7) and 3 (leaves 8, 9) */
static void build_root(void)
{
	build_dir();
	memset(blk(2)->entries, 0, 8 + 4 * 8);
	newblock(1, IXT_ROOT);
	newblock(3, IXT_INDEX);
	IX_INDEX(blk(5)) = 1;
	nextof[5] = 1; nextof[1] = 2; nextof[2] = 3; nextof[3] = 6;
	additem(1, 0, 2);
	additem(1, keys[8], 3);
	additem(2, 0, 6);
	additem(2, keys[4], 7);
	additem(3, keys[8], 8);
	additem(3, keys[12], 9);
}

/* blocks of the directory chain */
static ULONG chainlen(void)
{
	ULONG n, nr;

	for (n = 0, nr = 5; nr; nr = nextof[nr])
		n++;
	return n;
}

/* the line VERBOSE prints for the directory */
static bool said(const char *state)
{
	char want[80];

	snprintf(want, sizeof want, "/d: %lu blocks, %s\n", (unsigned long)chainlen(), state);
	return !strcmp(out, want);
}

/* the summary of the given counts */
static const char *summary(bool done, ULONG options, uint32 multi, uint32 indexed, uint32 toolarge, uint32 errors)
{
	memset(&ixstats, 0, sizeof ixstats);
	ixstats.done = done;
	ixstats.multi = multi;
	ixstats.indexed = indexed;
	ixstats.toolarge = toolarge;
	ixstats.errors = errors;
	rootblock.options = options;
	stats.numdirs = 10;
	out[0] = 0;
	ShowIndexStats();
	rootblock.options = MODE_INDEXING;
	return out;
}

/* false if CheckIndex read outside a buffer */
static bool run(enum mode m)
{
	mode = m;
	reports = fixes = writes = 0;
	memset(&ixstats, 0, sizeof ixstats);
	out[0] = 0;
	if (sigsetjmp(fault, 1))
	{
		memset(bufof, 0, sizeof bufof);
		return false;
	}
	CheckIndex(5);
	return true;
}

/* fills leaf 9 with its last name; the last entry */
static struct direntry *fill_leaf(void)
{
	struct direntry *de = (struct direntry *)blk(9)->entries, *prev = de;
	UBYTE *end = disk[9] + BLKSIZE;

	for (; de->next; de = NEXTENTRY(de))
		prev = de;
	while ((UBYTE *)de + prev->next < end)
	{
		memcpy(de, prev, prev->next);
		prev = de;
		de = NEXTENTRY(de);
	}
	return prev;
}

/* reported in check, dropped by repair, then quiet */
static void expect_drop(const char *what)
{
	int i, tagged = 0;

	if (!run(check))
	{
		CHECK(0, "%s: check reads outside the block", what);
		return;
	}
	CHECK(reports == 1 && writes == 0, "%s: check reports %d, writes %d, want 1, 0", what, reports, writes);
	CHECK(ixstats.multi == 1 && ixstats.errors == 1 && !ixstats.indexed && said("index error"),
		"%s: check counts %lu errors of %lu, says %s", what, (unsigned long)ixstats.errors,
		(unsigned long)ixstats.multi, out);
	run(repair);
	CHECK(fixes == 1, "%s: repair fixes %d, want 1", what, fixes);
	CHECK(ixstats.multi == 1 && !ixstats.indexed && !ixstats.toolarge && !ixstats.errors,
		"%s: repair does not count it as a directory without an index", what);
	CHECK(IX_INDEX(blk(5)) == 0, "%s: repair leaves the index in the first block", what);
	for (i = 0; i < NBLK; i++)
		if (blk(i)->id == 0x4442 && blk(i)->anodenr == 5 && blk(i)->not_used)
			tagged++;
	CHECK(!tagged, "%s: repair leaves %d blocks with a tag", what, tagged);
	run(check);
	CHECK(reports == 0, "%s: second pass reports %d", what, reports);
}

int main(void)
{
	static const struct { const char *name; ULONG h; } vec[] = {
		{ "File00000.dat", 0x5dd03f77 }, { "readme", 0xc44c6e6e }, { "MiXeD.CaSe", 0x06c27c61 },
		{ "\xe4rger.txt", 0xdc9e0582 }, { "\xc4RGER.TXT", 0xdc9e0582 }, { "IMG_0001.JPG", 0x9a3070cc },
		{ "a", 0x00000041 }, { "\xf7\xff\xdf\xe0\xfe\xf8", 0x52ae328b },
	};
	struct direntry *de;
	unsigned i;

	if (!make_bufs())
	{
		printf("  FAIL: no memory for the buffers\n");
		return 1;
	}
	for (i = 0; i < sizeof vec / sizeof vec[0]; i++)
		CHECK(hashof(vec[i].name) == vec[i].h, "NameHash of name %u is %08lx", i, (unsigned long)hashof(vec[i].name));
	make_names();

	build_dir();
	run(check);
	CHECK(reports == 0 && writes == 0, "consistent: check reports %d, writes %d", reports, writes);
	CHECK(ixstats.multi == 1 && ixstats.indexed == 1 && said("indexed"),
		"consistent: counts %lu of %lu indexed, says %s", (unsigned long)ixstats.indexed,
		(unsigned long)ixstats.multi, out);
	run(repair);
	CHECK(fixes == 0 && writes == 0, "consistent: repair fixes %d, writes %d", fixes, writes);

	build_root();
	run(check);
	CHECK(reports == 0 && writes == 0, "under a root: check reports %d, writes %d", reports, writes);
	CHECK(ixstats.multi == 1 && ixstats.indexed == 1 && said("indexed"),
		"under a root: counts %lu of %lu indexed, says %s", (unsigned long)ixstats.indexed,
		(unsigned long)ixstats.multi, out);

	/* the second name of leaf 6 swapped with the first: out of order */
	build_dir();
	de = (struct direntry *)blk(6)->entries;
	memset(blk(6)->entries, 0, 200);
	put(6, names[1]); put(6, names[0]); put(6, names[2]); put(6, names[3]);
	expect_drop("leaf out of order");

	build_dir();
	put(6, names[15]);
	expect_drop("name outside its item");

	/* a full leaf, then its last entry damaged */
	build_dir();
	fill_leaf();
	CHECK(run(check) && reports == 0, "full leaf: check reports %d", reports);
	fill_leaf()->next = 254;
	expect_drop("leaf whose entries run past the block");
	build_dir();
	fill_leaf()->nlength = 255;
	expect_drop("leaf with a name past the block");

	build_dir();
	nd(2)->item[2].key = keys[1];
	nd(2)->item[1].key = keys[9];
	expect_drop("items out of key order");

	build_root();
	nd(3)->item[0].key = keys[7];
	expect_drop("index block below its root item");

	build_root();
	nd(3)->item[1].key = keys[7];
	expect_drop("second key of an index block below its root item");

	/* the key of a first item is not used: above the second key after the
	 * first root item went */
	build_dir();
	nd(2)->item[0].key = keys[6];
	run(check);
	CHECK(reports == 0, "first key above the second: check reports %d", reports);
	build_root();
	nd(2)->item[0].key = keys[6];
	run(check);
	CHECK(reports == 0, "under a root, first key above the second: check reports %d", reports);

	build_dir();
	blk(9)->not_used = 0;
	expect_drop("block that is no leaf");

	/* an empty block with tag 0 that the handler could not free */
	build_dir();
	newblock(10, 0);
	nextof[9] = 10;
	run(check);
	CHECK(reports == 0, "empty block with tag 0: check reports %d", reports);

	/* a leaf emptied while a lock pointed into it, or that could not be freed */
	build_dir();
	memset(blk(7)->entries, 0, 200);
	run(check);
	CHECK(reports == 0, "empty leaf in the index: check reports %d", reports);

	/* every entry in the first block: an index block without items */
	build_dir();
	memset(blk(2)->entries, 0, 8 + 4 * 8);
	nextof[2] = 0;
	for (i = 6; i < 10; i++)
		memset(blk(i), 0, sizeof(dirblock_t) + 200);
	run(check);
	CHECK(reports == 0, "index block without items: check reports %d", reports);

	build_dir();
	nd(2)->item[3].anodenr = 8;
	expect_drop("leaf in the index twice");

	build_dir();
	blk(5)->not_used = 0x0001;
	expect_drop("first block with a tag");

	/* no index */
	build_dir();
	IX_INDEX(blk(5)) = 0;
	for (i = 1; i < NBLK; i++)
		blk(i)->not_used = 0;
	run(check);
	CHECK(reports == 0, "no index: check reports %d", reports);
	CHECK(ixstats.multi == 1 && !ixstats.indexed && !ixstats.toolarge && said("no index yet"),
		"no index: counts %lu of %lu indexed, %lu too large, says %s", (unsigned long)ixstats.indexed,
		(unsigned long)ixstats.multi, (unsigned long)ixstats.toolarge, out);
	blk(7)->not_used = IXT_LEAF;
	run(check);
	CHECK(reports == 0, "no index, a leaf an unfinished reindex left: check reports %d", reports);
	CHECK(ixstats.multi == 1 && !ixstats.indexed, "no index, a leaf left: counts %lu indexed", (unsigned long)ixstats.indexed);
	blk(7)->not_used = 0;
	blk(2)->not_used = IXT_INDEX;
	run(check);
	CHECK(reports == 0, "no index, an index block a stopped drop left: check reports %d", reports);
	CHECK(ixstats.multi == 1 && !ixstats.indexed,
		"no index, an index block left: counts %lu indexed", (unsigned long)ixstats.indexed);
	blk(2)->not_used = 0;
	blk(7)->not_used = 0x1234;
	expect_drop("no index, a block with another tag");

	/* a directory of one block is not counted */
	build_dir();
	IX_INDEX(blk(5)) = 0;
	nextof[5] = 0;
	run(check);
	CHECK(!ixstats.multi && !out[0], "one block: counted");

	/* the handler gives up on a chain behind the first block longer than
	 * max * max * 3 / 8 blocks; small blocks make that 9 */
	{
		ULONG limit, n;

		rootblock.reserved_blksize = 64;
		limit = (64 - offsetof(dirblock_t, entries) - sizeof(struct ixnode)) / sizeof(struct ixitem);
		limit = limit * limit * 3 / 8;
		CHECK(limit == 9, "limit of 64 byte blocks is %lu, want 9", (unsigned long)limit);
		for (n = limit; n <= limit + 1; n++)
		{
			memset(disk, 0, sizeof disk);
			memset(nextof, 0, sizeof nextof);
			for (i = 5; i <= 5 + n; i++)
			{
				newblock(i, 0);
				nextof[i] = i < 5 + n ? i + 1 : 0;
			}
			run(check);
			CHECK(reports == 0 && ixstats.multi == 1 && !ixstats.indexed && ixstats.toolarge == (n > limit) &&
				said(n > limit ? "too large for an index" : "no index yet"),
				"chain of %lu behind the first block, limit %lu: too large %lu", (unsigned long)n,
				(unsigned long)limit, (unsigned long)ixstats.toolarge);
		}
		rootblock.reserved_blksize = BLKSIZE;
	}

	/* the summary */
	CHECK(!*summary(false, MODE_INDEXING, 1, 1, 0, 0), "summary of a check that did not finish: %s", out);
	CHECK(!*summary(true, 0, 1, 0, 0, 0), "summary with indexing off: %s", out);
	CHECK(!strcmp(summary(true, MODE_INDEXING, 0, 0, 0, 0),
		"Directories: 10, all in one block, none needs an index\n"), "summary of none: %s", out);
	CHECK(!strcmp(summary(true, MODE_INDEXING, 3, 3, 0, 0),
		"Directories: 10, 3 of more blocks, all 3 indexed\n"), "summary of all: %s", out);
	CHECK(!strcmp(summary(true, MODE_INDEXING, 5, 1, 1, 1),
		"Directories: 10, 5 of more blocks, 1 indexed\n"
		"Without an index: 2, the handler indexes them after a lookup in them\n"
		"Too large for an index: 1\n"
		"Index errors: 1, REPAIR drops these indexes\n"), "summary of a mix: %s", out);
	CHECK(!strcmp(summary(true, MODE_INDEXING, 1, 0, 0, 1),
		"Directories: 10, 1 of more blocks, 0 indexed\n"
		"Index errors: 1, REPAIR drops these indexes\n"), "summary of an error: %s", out);

	/* epoch */
	build_dir();
	blk(2)->datestamp = 10;
	rextblk.index_epoch = 11;
	run(check);
	CHECK(reports == 1, "index before the epoch: check reports %d, want 1", reports);
	rextblk.index_epoch = 10;
	run(check);
	CHECK(reports == 0, "index at the epoch: check reports %d, want 0", reports);
	rextblk.index_epoch = 0;

	/* without the extension that holds the epoch no index is valid */
	build_dir();
	rootblock.datestamp = 20;
	rext.data = NULL;
	run(check);
	CHECK(reports == 1, "no rootblock extension: check reports %d, want 1", reports);
	rext.data = &rextblk;
	rootblock.datestamp = 0;
	(void)de;

	if (failures)
		return 1;
	printf("  PASS: CheckIndex accepts a consistent B+tree index and drops one that is out of order,\n"
		"        out of range, incomplete or older than the epoch, and counts indexed directories and\n"
		"        those without an index; NameHash agrees with the handler\n");
	return 0;
}
