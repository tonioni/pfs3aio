/* LIVE @src pfsdoctor/standardscan.c @func NextOrphan @func SharedBlock @func dd_CheckBlock
 *
 * An entry of the deldir names the anodes of a deleted file, whose blocks are free. When an
 * older block of the deldir is back in its place (a write that the drive lost), it can name
 * an anode that a file of today has by now. Has that file its entry, the anode is in use and
 * the deldir entry goes. A file that lost its entry must not be taken for the deleted one,
 * its blocks would be free for the next file: an entry with a block that was in use at the
 * last write, and that nobody has, goes too, and what is in the anode gets a name in
 * Recovered. The same for a directory that lost its name.
 * The entry of a delete that was cut off stays, its blocks are in use still, and so does one
 * whose blocks another file has got since, also when that one lost its name, or its end, as
 * the handler was freeing that when the power went (SharedBlock).
 * CHECK tells and changes nothing.
 */
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint32_t uint32; typedef int32_t int32; typedef int error_t;
enum { e_none, e_read_error };
enum mode { check, info, build, repair };
enum { syntax, resbitmap, mainbitmap, anodebitmap };
enum nameless { LOST_NOTHING, LOST_BLOCK, LOST_DATA, LOST_DIR };
typedef struct { uint32 blocknr; enum mode mode; void *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; deldirblock_t *data; } c_deldirblock_t;
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
#define SIZEOF_RESBLOCK 1024
#define ANODES_PER_BLOCK 84
typedef struct { uint32 stop; } bitmap_t;
static bitmap_t anodemap = { 14 };
#define pfscalloc calloc
#define pfsfree free

static enum mode mode;
static struct { int stage; uint32 deleting; canode_t cut; } ss;
static struct { uint32 lastreserved; } root = { 99 }, *rbl = &root;
static char bericht[256];
static union { deldirblock_t b; char raw[SIZEOF_RESBLOCK]; } disk;
static int writes, errors, fixes;
static uint32 marked;		/* a bit for each anode in use */

static error_t getblock(cachedblock_t *b, uint32 nr) { memcpy(b->data, &disk, SIZEOF_RESBLOCK); return e_none; }
static error_t writeblock(cachedblock_t *b) { memcpy(&disk, b->data, SIZEOF_RESBLOCK); writes++; return e_none; }
static void progress(int level, long n) { }
static struct { error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); void (*progress)(int, long); bitmap_t *anodebitmap; } volume = { getblock, writeblock, progress, &anodemap };
static void adderror(const char *t, ...) { errors++; }
static void fixederror(const char *t, ...) { fixes++; }
static uint32 MaxAnodeChain(void) { return 100; }
static ULONG GetDDFileSize(struct deldirentry *dde, ULONG *high) { *high = 0; return dde->fsize; }
static bool FileSizeCheck(ULONG size, ULONG high, uint32 blocks) { return size == blocks; }

/* the anodes: 1 and 2 + 3 deleted files; 4 a file of today without a name, 5 goes on with 4; 6 a file
 * whose blocks another one has by now; 7 a directory without a name; 8 an empty file; 9 has an entry; 10 the bitmap does not tell;
 * 11 a directory that was deleted; 12 empty; 13 a deleted file whose blocks are some of those of 14, a file of today without a name */
static const struct { canode_t node; bool today, used; enum nameless kind; } an[] = { { { 0 } },
	{ { 3, 200, 0 }, false, false, LOST_NOTHING }, { { 1, 210, 3 }, false, false, LOST_NOTHING }, { { 1, 220, 0 }, false, false, LOST_NOTHING },
	{ { 2, 230, 0 }, true, false, LOST_DATA }, { { 1, 240, 4 }, false, false, LOST_NOTHING }, { { 4, 250, 0 }, true, false, LOST_NOTHING },
	{ { 1, 50, 0 }, false, false, LOST_DIR }, { { 0, 0xffffffff, 0 }, true, false, LOST_NOTHING }, { { 1, 260, 0 }, true, true, LOST_NOTHING },
	{ { 1, 270, 0 }, false, false, LOST_DATA }, { { 1, 60, 0 }, false, false, LOST_NOTHING }, { { 0, 0, 0 }, false, false, LOST_NOTHING },
	{ { 2, 304, 0 }, true, false, LOST_DATA }, { { 6, 300, 0 }, true, false, LOST_DATA } };
static bool GetAnode(canode_t *n, uint32 nr, bool fix) { if (nr >= sizeof(an) / sizeof(*an)) return false; *n = an[nr].node; n->nr = nr; return true; }
static bool IsAnodeUsed(uint32 nr) { return an[nr].used; }
static error_t AnodeUsed(uint32 nr) { marked |= 1 << nr; return e_none; }
static enum nameless Nameless(canode_t *n) { return an[n->nr].kind; }
static bool DataOfToday(uint32 blocknr)
{
	int i;

	CHECK(blocknr > root.lastreserved && blocknr != 0xffffffff, "block %u is not of the data area", blocknr);
	for (i = 1; an[i].node.blocknr != blocknr; i++);
	return an[i].today;
}

#include "gen/NextOrphan.c"
#include "gen/SharedBlock.c"
#include "gen/dd_CheckBlock.c"

/* a deldir with one entry, for anode [nr] with [size] blocks: does it stay? */
static bool stays(uint32 nr, uint32 size)
{
	memset(&disk, 0, sizeof(disk));
	disk.b.id = DELDIRID;
	disk.b.entries[3].anodenr = nr; disk.b.entries[3].fsize = size;
	writes = errors = fixes = 0; marked = 0;
	CHECK(dd_CheckBlock(10, 0), "anode %u: the block itself is right", nr);
	CHECK(writes == fixes && !(mode == check && writes), "anode %u: %d writes, %d fixed", nr, writes, fixes);
	return disk.b.entries[3].anodenr == nr;
}

int main(void)
{
	mode = repair;
	CHECK(stays(1, 3) && marked == 1 << 1 && !fixes, "a deleted file");
	CHECK(stays(2, 2) && marked == (1 << 2 | 1 << 3) && !fixes, "a deleted file with two anodes");
	CHECK(!stays(4, 2) && !marked && fixes == 1, "a file of today that lost its name: %x marked, %d fixed", marked, fixes);
	CHECK(!stays(5, 3) && !marked && fixes == 1, "one that goes on with it: %x marked, %d fixed", marked, fixes);
	CHECK(stays(6, 4) && marked == 1 << 6 && !fixes, "one whose blocks another file has by now");
	CHECK(!stays(7, 1) && !marked && fixes == 1, "a directory that lost its name");
	CHECK(stays(8, 0) && marked == 1 << 8 && !fixes, "an empty file");
	CHECK(!stays(9, 1) && !marked && fixes == 1, "an anode that has an entry");
	CHECK(stays(10, 1) && marked == 1 << 10 && !fixes, "the main bitmap is not known");
	CHECK(!stays(11, 1) && !marked && fixes == 1, "a block of the reserved area, that was free");
	CHECK(stays(12, 0) && marked == 1 << 12 && !fixes, "an anode without anything");
	CHECK(stays(13, 2) && marked == 1 << 13 && !fixes, "a file of today that lost its name has the blocks, with another anode");
	CHECK(!stays(14, 6) && fixes == 1, "that file itself, named by an older block of the deldir");
	for (int i = 0; i < 4; i++)		/* the anode of 4 is at 230 */
	{
		ss.cut.blocknr = i == 1 ? 231 : 228; ss.cut.clustersize = i == 0 ? 3 : i == 3 ? 0 : 2;
		CHECK(stays(4, 2) == !i && fixes == !!i, "blocks that a file lost with its end, or not (%d)", i);
	}
	volume.anodebitmap = NULL;
	CHECK(stays(4, 2) && !fixes, "without the bitmap of the anodes that is not known");
	volume.anodebitmap = &anodemap;
	CHECK(!stays(1, 2) && !marked && fixes == 1, "a wrong size");
	ss.deleting = 4;
	CHECK(stays(4, 2) && marked == 1 << 4 && !fixes, "a delete that was cut off");
	ss.deleting = 0;

	mode = check;
	CHECK(stays(4, 2) && errors, "CHECK does not tell");
	CHECK(stays(1, 3) && !errors, "CHECK, a deleted file: %d errors", errors);

	/* the later stages only mark */
	mode = repair; ss.stage = anodebitmap;
	CHECK(stays(4, 2) && marked == 1 << 4, "a later stage");

	if (fails) { printf("pfsdoctor_deldir_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor does not take a file of today that lost its name for the deleted one of an older deldir\n");
	return 0;
}
