/* LIVE @src pfsdoctor/standardscan.c @func SettleLinks @func ss_CheckDirTree @func mainStandardScan
 *
 * REPAIR goes over the volume until a pass fixes nothing. When something was
 * fixed it then raises the date of the rootblock, as its last write: the handler
 * of another machine that still has this volume in memory tells by another
 * rootblock that the volume changed (ChangedElsewhere in volume.c). Not before
 * the last pass: a block newer than the rootblock is of an update that never
 * committed.
 * A repair that does not come to an end is given up after six passes; each pass
 * at the end of which directories waited for a block (RestoreDirs) allows one
 * more, the directories below them can wait then. What came back can take them all:
 * when nothing more does, the end gets four, once. A new block of the main bitmap
 * needs three.
 * CHECK, and a REPAIR with nothing to fix, write nothing. REPAIR keeps the
 * reserved bitmap as it was before the first change: it tells the blocks of
 * today from older ones. Nothing is repaired on a partition that another filesystem has now.
 *
 * In a pass the deldir comes after the files and directories: a block of it that
 * is an older copy names anodes that some of them have got since, and whoever
 * comes first keeps them. The directories that lost a block come last: an older
 * copy of the block gives them only what nobody else has. Then the hard links that
 * their objects do not know get into their chains (ChainLinks).
 * The main bitmap is written behind the anodes, and not before all entries that can
 * come back are there: it tells which files were deleted. Nor does a reserved block get
 * free before that (pfsdoctor_reserved_live.c). When hard links wait for
 * something that did not come back, one more pass decides about them; it has the
 * bitmap of the anodes that all had in the pass before.
 */
#include <stdbool.h>
#include <string.h>
#include "live.h"

typedef uint32_t uint32; typedef uint8_t uint8; typedef int error_t;
enum { e_none, e_max_pass_exceeded, e_res_bitmap_fail, e_main_bitmap_fail, e_anode_bitmap_fail, e_rbl_not_found };
enum mode { check, info, build, repair };
enum { syntax, resbitmap, mainbitmap, anodebitmap, finished };
#define MAX_PASS 7
#define max(a, b) ((a) > (b) ? (a) : (b))
#define SSF_GEN_RESBITMAP 1
#define SSF_GEN_MAINBITMAP 2
#define SSF_GEN_ANODEBITMAP 4
#define SSF_VERBOSE 0x100
#define SSF_UNFORMAT 0x200
#define SSF_INFO 0x400
#define ROOTBLOCK 2
#define MAXRESBLOCKSIZE 16384
#define SIZEOF_RESBLOCK 1024

static enum mode mode;
static bool aborting;
static char bericht[256];
typedef struct { int x; } rootblock_t, bitmapblock_t, bitmap_t;
static struct { uint32 flags; int stage, pass, lastpass; bool verbose, unformat, info; bitmapblock_t *committed; uint32 nbits; bool links, settled; bitmap_t *owned; uint32 treedir; } ss;
static struct { int pass, numerrors, passfixed, errorsfixed; } stats;
static struct { ULONG datestamp; } root, *rbl;
static struct { void *data; enum mode mode; } rext;
static void showmsg(const char *t, ...) { }
static void status(int level, const char *t, long n) { }
static void progress(int level, long n) { }
static void updatestats(void) { }
static struct {
	void (*showmsg)(const char *, ...);
	void (*status)(int, const char *, long);
	void (*progress)(int, long);
	void (*updatestats)(void);
	uint32 firstblock, blocksize;
	bitmap_t *anodebitmap;
} volume = { showmsg, status, progress, updatestats, 100, 512 };
static void InitFullScan(void) { }
static bool other;				/* the partition is of another filesystem by now (pfsdoctor_othervolume_live.c) */
static bool OtherVolume(void) { return other; }
static void adderror(const char *t) { }
static void *pfscalloc(size_t a, size_t b) { return &root; }
static error_t BuildRootBlock_hub(void) { return e_none; }
static error_t GetRootBlock(void) { rbl = &root; return e_none; }
static error_t RepairBootBlock(void) { return e_none; }
static rootblock_t cluster[2];
static int clusters, rexts;			/* the reserved bitmap was read, before the extension */
static rootblock_t *ReadRootCluster(uint32 *nbits) { clusters += !rexts; *nbits = 5; return cluster; }
static error_t GetRext(void) { rexts++; return e_none; }
static void GetPFS2Revision(char *s) { *s = 0; }

/* a real pass, a letter for each step */
static char steps[64];
static error_t step(char c) { steps[strlen(steps)] = c; return e_none; }
static bool redosyntax, cameback, linkswait;
#define clearstats()
#define InitReservedBitmap() e_none
#define ResBlockUsed(nr) e_none
#define InitMainBitmap()
#define InitAnodeBitmap()
#define IsBitmapValid(bitmap) 1
#define IsMinListEmpty(list) 1
#define RepairAnodeTree() step('a')
#define RepairBitmapTree() step('b')
static uint32 stale;			/* what the pass before remembered */
#define RepairDirTree() (stale |= ss.treedir, ss.treedir = 7, ss.links |= linkswait, step('t'))
#define CutLongFiles() step('l')
#define RepairDeldir() step('d')
static bool late;				/* a copy for something that waits, without an anode that nobody has */
#define RestoreDirs(orphans) (step('s'), orphans && late)
#define ChainLinks() step('k')
#define AllocBuildBlocks() step('n')
#define RepairReservedBitmap(all) step(all ? 'R' : 'r')
#define RepairMainBitmap() step('m')
#define RepairAnodeBitmap() (redosyntax = cameback, step('e'))
#define ss_CheckDirTree onepass
static void ShowVolumeInfo(void) { }
static void ShowIndexStats(void) { }
#include "gen/SettleLinks.c"
#include "gen/ss_CheckDirTree.c"
#undef ss_CheckDirTree

static int left, passes, writes, atexit_, levels, endless;
/* a pass that finds one thing less than the one before */
static error_t ss_CheckDirTree(void)
{
	passes++;
	CHECK(root.datestamp == 50, "pass %d: the rootblock has the date %u", passes, root.datestamp);
	if (levels || endless)
	{
		if (levels)
			levels--, ss.lastpass++;
		stats.passfixed = stats.errorsfixed = 1;
		ss.stage = syntax;
		return e_none;
	}
	stats.passfixed = mode == repair && left ? left-- : 0;
	stats.errorsfixed += stats.passfixed;
	ss.stage = finished;
	return e_none;
}
static error_t c_WriteBlock(uint8 *data, uint32 nr, uint32 bytes)
{
	CHECK(data == (uint8 *)&root && nr == 102 && bytes == 512, "block %u written, not the rootblock", nr);
	writes++;
	return e_none;
}
static error_t exitStandardScan(error_t error) { atexit_ = writes; return error; }

#include "gen/mainStandardScan.c"

static void scan(enum mode m, int damage, int wantpasses, ULONG date)
{
	mode = m; left = damage; root.datestamp = 50;
	passes = writes = atexit_ = clusters = rexts = 0;
	memset(&stats, 0, sizeof(stats));
	memset(&ss, 0, sizeof(ss));
	CHECK(mainStandardScan(0) == e_none && passes == wantpasses, "mode %d, damage %d: %d passes", m, damage, passes);
	CHECK(clusters == (m == repair) && ss.nbits == (m == repair ? 5 : 0) && ss.committed == (m == repair ? cluster + 1 : NULL),
		"mode %d: the reserved bitmap of the disk is kept from before the first change (%d, %u bits)", m, clusters, ss.nbits);
	CHECK(root.datestamp == date && writes == (date != 50) && atexit_ == writes,
		"mode %d, damage %d: the date is %u, %d writes, %d before the end", m, damage, root.datestamp, writes, atexit_);
}

int main(void)
{
	scan(repair, 0, 1, 50);
	scan(repair, 1, 2, 51);
	scan(repair, 3, 4, 51);
	scan(check, 3, 1, 50);
	levels = 10;
	scan(repair, 1, 12, 51);
	mode = repair; endless = 1; passes = 0; root.datestamp = 50;
	CHECK(mainStandardScan(0) == e_max_pass_exceeded && passes == MAX_PASS - 1, "a repair without end: given up after %d passes", passes);
	endless = 0;

	other = true; passes = rexts = 0; rbl = NULL;
	CHECK(mainStandardScan(0) == e_rbl_not_found && !rbl && !rexts && !passes, "REPAIR of a partition with another filesystem ends before it looks for the volume");
	mode = check;
	CHECK(mainStandardScan(0) == e_none && passes, "CHECK looks at it");
	other = false; mode = repair;

	ss.stage = syntax; ss.settled = false; ss.pass = 8; ss.lastpass = 9;
	cameback = true;
	onepass();
	CHECK(!ss.settled && ss.lastpass == 9, "entries came back: the end is not reached, no more passes for it (%d)", ss.lastpass);
	cameback = false;
	memset(steps, 0, sizeof(steps));
	ss.stage = syntax;
	CHECK(onepass() == e_none && ss.stage == finished && !strcmp(steps, "abtldsknreRm"), "a pass: tree, long files, then the deldir, then lost directories, then the links of all (%s)", steps);
	CHECK(ss.lastpass == 13, "nothing more came back: up to pass %d now", ss.lastpass - 1);
	ss.pass = 12;
	ss.stage = syntax;
	onepass();
	CHECK(ss.lastpass == 13, "only once (%d)", ss.lastpass);
	ss.settled = false; ss.lastpass = 20;
	ss.stage = syntax;
	onepass();
	CHECK(ss.lastpass == 20, "nor are there less than before (%d)", ss.lastpass);
	memset(steps, 0, sizeof(steps));
	mode = check;
	ss.stage = syntax;
	CHECK(onepass() == e_none && !strcmp(steps, "abtldsknRem"), "CHECK looks at the reserved bitmap once (%s)", steps);
	mode = repair;
	memset(steps, 0, sizeof(steps));
	ss.stage = syntax; ss.nbits = 0;
	CHECK(onepass() == e_none && !strcmp(steps, "abtldsknReRm"), "a reserved bitmap that tells nothing is written at once (%s)", steps);
	ss.nbits = 5;
	memset(steps, 0, sizeof(steps));
	cameback = true;
	ss.stage = syntax;
	CHECK(onepass() == e_none && ss.stage == syntax && !strcmp(steps, "abtldsknre"), "entries came back at its end: the main bitmap stays as it is, one more pass (%s)", steps);

	/* a pass with entries that came back and links that wait: they have all they need in the next one. The same, and one with these links only; the one that decides; the last one.
	 * Before that the older copies are looked at once more
	 */
	{
		static bitmap_t map[4];

		volume.anodebitmap = &map[0];
		linkswait = late = true;
		cameback = false;
		ss.stage = syntax;
		memset(steps, 0, sizeof(steps));
		CHECK(onepass() == e_none && ss.stage == syntax && !ss.owned && !strcmp(steps, "abtldsknres"), "links that wait, and a copy for them: nothing is decided (%s)", steps);
		late = false;

		cameback = true;
		ss.stage = syntax;
		memset(steps, 0, sizeof(steps));
		onepass();
		linkswait = cameback = false;
		ss.stage = syntax;
		memset(steps, 0, sizeof(steps));
		CHECK(onepass() == e_none && ss.stage == finished && !ss.owned, "links that found what they waited for: no more pass");
		ss.lastpass = 7;
		for (int i = 0; i < 4; i++)
		{
			memset(steps, 0, sizeof(steps));
			volume.anodebitmap = &map[i];
			cameback = !i;
			linkswait = i < 2;
			ss.stage = syntax;
			CHECK(onepass() == e_none && ss.stage == (i < 2 ? syntax : finished) && !strcmp(steps, !i ? "abtldsknre" : i == 1 ? "abtldsknres" : "abtldsknreRm") && ss.owned == (i ? &map[1] : NULL) &&
				volume.anodebitmap == (i == 1 ? NULL : &map[i]) && ss.lastpass == 7 + !!i && redosyntax == (i < 2),
				"links that wait, pass %d: steps %s, up to pass %d", i, steps, ss.lastpass);
		}
	}

	CHECK(ss.treedir == 7 && !stale, "a pass looks for the directories of links anew (%u)", stale);

	if (fails) { printf("pfsdoctor_passes_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a REPAIR that fixed something raises the date of the rootblock at its end; the deldir comes after the tree\n");
	return 0;
}
