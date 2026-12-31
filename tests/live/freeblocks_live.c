/* LIVE @src allocation.c @func RestoreAnodeChain @func FreeBlocksAC
 *
 * An allocation that fails halfway gives its blocks back while the last anode
 * is not saved yet. With the list of freed blocks nearly full that starts with
 * a commit, which carries the operation for the next mount to finish: free so
 * many blocks at the end of this file. The anodes of that commit have to hold
 * them all. Without the last one the mount would, if the power goes right
 * there, free blocks the file had before, and its end is gone. An anode that
 * cannot be saved leaves that commit out. A list with room needs none.
 *
 * With few reserved blocks left there is a commit after every step. It takes
 * one for each bitmap block, so a step frees no more than one of them maps,
 * also of a large file in one piece: else no commit succeeds, the file stays or,
 * with its entry gone already, every mount fails at the operation left to it.
 * After each of them the file has the blocks not freed yet, and the operation
 * says how many are freed (.DELDIR keeps the anodes).
 *
 * When one of these commits fails and later ones work again, the blocks freed so
 * far go to other files. The next mount may not free them once more: with the
 * anodes kept no operation stays, else it names only the blocks still there.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "live.h"

#define ENTER(x)
#define EXIT(x)
#define TBF_CACHE_SIZE 256
#define RTBF_POSTPONED_TH 48
#define IsUpdateNeeded(n) tight
#define min(a, b) ((a) < (b) ? (a) : (b))
#define PP_FREEBLOCKS_FREE 1
#define PP_FREEBLOCKS_KEEP 2
enum freeblocktype { keepanodes, freeanodes };
enum { TBF_BLOCKNR, TBF_SIZE };
struct canode { ULONG clustersize, blocknr, next, nr; };
struct anodechainnode { struct anodechainnode *next; struct canode an; };
struct anodechain { struct anodechainnode head; };
struct cachedblock;
struct crootblockextension { struct { struct { ULONG operation_id, argument1, argument2, argument3; } tobedone; } blk; };
struct volumedata { struct crootblockextension *rblkextension; };
typedef struct globaldata { struct volumedata *currentvolume; BOOL dirty; } globaldata;
static struct { ULONG longsperbmb, tobefreed[TBF_CACHE_SIZE][2], tobefreed_index, tbf_resneed, alloc_available; } alloc_data;

static struct crootblockextension ext, atcommit;
static struct canode disk[2];			/* anodes 10 and 11 as saved */
static ULONG committed;				/* blocks they have in the first commit */
static int commits;
static BOOL tight;				/* few reserved blocks left */
static ULONG total, gone, most, wrong;		/* blocks of the file, freed so far, by one commit at most; commits that do not add up */
static BOOL broken;				/* anode 11 cannot be saved */
static int failing;				/* this commit fails */
static BOOL SaveAnode(struct canode *a, ULONG nr, globaldata *g) { (void)g; if (broken && nr == 11) return FALSE; disk[nr - 10] = *a; return TRUE; }
static BOOL FreeAnode(ULONG nr, globaldata *g) { struct canode none = { 0 }; return SaveAnode(&none, nr, g); }
static BOOL MakeBlockDirty(struct cachedblock *b, globaldata *g) { (void)b; (void)g; return TRUE; }
static void FreeMemP(void *p, globaldata *g) { (void)p; (void)g; }
static BOOL UpdateDisk(globaldata *g)
{
	ULONG n = 0;

	(void)g;
	if (!commits++) { atcommit = ext; committed = disk[0].clustersize + disk[1].clustersize; }
	if (commits == failing) return FALSE;
	while (alloc_data.tobefreed_index)
		n += alloc_data.tobefreed[--alloc_data.tobefreed_index][TBF_SIZE];
	gone += n;
	if (n > most) most = n;
	if (ext.blk.tobedone.operation_id == PP_FREEBLOCKS_FREE ? disk[0].clustersize + gone != total || ext.blk.tobedone.argument2 != ~0u - gone :
		disk[0].clustersize != total || ext.blk.tobedone.argument3 != gone) wrong++;
	return TRUE;
}

#include "gen/RestoreAnodeChain.c"
#include "gen/FreeBlocksAC.c"

/* a file of 6 blocks got 2 behind them and 3 in a new anode, not saved yet; the 5 go back with [used] blocks in the list */
static BOOL takeback(ULONG used, BOOL bad)
{
	static struct anodechainnode last;
	struct volumedata vol = { &ext };
	globaldata g = { &vol, FALSE };
	struct anodechain chain = { { &last, { 8, 5000, 11, 10 } } };

	last.next = NULL;
	last.an = (struct canode){ 3, 6000, 0, 11 };
	disk[0] = chain.head.an;
	disk[1] = (struct canode){ 0, ~0u, 0, 11 };	/* as AllocAnode makes it */
	memset(&ext, 0, sizeof(ext));
	alloc_data.longsperbmb = 253;
	alloc_data.tobefreed_index = used;
	commits = 0; committed = 0; broken = bad;
	return FreeBlocksAC(&chain, 5, freeanodes, &g);
}

/* a file of 20000 blocks in one piece is deleted, one bitmap block maps 8096 */
static BOOL deletefile(enum freeblocktype how)
{
	struct volumedata vol = { &ext };
	globaldata g = { &vol, FALSE };
	struct anodechain chain = { { NULL, { total = 20000, 5000, 0, 10 } } };

	disk[0] = chain.head.an;
	memset(&ext, 0, sizeof(ext));
	alloc_data.tobefreed_index = gone = most = wrong = commits = 0;
	return FreeBlocksAC(&chain, ~0u, how, &g);
}

int main(void)
{
	BOOL r;

	r = takeback(254, FALSE);
	CHECK(commits == 1 && atcommit.blk.tobedone.operation_id == PP_FREEBLOCKS_FREE && atcommit.blk.tobedone.argument1 == 10 &&
		  atcommit.blk.tobedone.argument2 == 5 && committed == 6 + 5,
		  "list nearly full: the commit says free %u, its anodes have %u blocks, 6 are the file's", atcommit.blk.tobedone.argument2, committed);
	CHECK(r == TRUE && disk[0].clustersize == 6 && !disk[0].next && !disk[1].clustersize && !ext.blk.tobedone.operation_id && alloc_data.tobefreed_index == 2,
		  "then the 5 are freed: the file has its 6 (%u), no operation left", disk[0].clustersize);
	r = takeback(253, FALSE);
	CHECK(r == TRUE && !commits && disk[0].clustersize == 6 && alloc_data.tobefreed_index == 255, "list with room: no commit (%d)", commits);
	r = takeback(254, TRUE);
	CHECK(!r && !commits, "the last anode cannot be saved: no commit without it (%d)", commits);

	tight = TRUE; broken = FALSE;
	r = deletefile(freeanodes);
	CHECK(r && commits == 3 && gone == total && most == 8096 && !wrong && !disk[0].clustersize && !ext.blk.tobedone.operation_id,
		  "few reserved blocks: %d commits, %u blocks freed, at most %u at once, %u do not add up", commits, gone, most, wrong);
	r = deletefile(keepanodes);
	CHECK(r && commits == 3 && gone == total && most == 8096 && !wrong && disk[0].clustersize == total,
		  "the same into .DELDIR: %d commits, %u blocks freed, at most %u at once, %u do not add up", commits, gone, most, wrong);
	failing = 2;
	r = deletefile(freeanodes);
	CHECK(!r && commits == 2 && alloc_data.tobefreed_index == 1 && disk[0].clustersize == total - 2 * 8096 &&
		  ext.blk.tobedone.operation_id == PP_FREEBLOCKS_FREE && ext.blk.tobedone.argument2 == ~0u - 2 * 8096,
		  "the second commit fails: the file and the operation have the last %u blocks", disk[0].clustersize);
	r = deletefile(keepanodes);
	CHECK(!r && commits == 2 && alloc_data.tobefreed_index == 1 && disk[0].clustersize == total && !ext.blk.tobedone.operation_id,
		  "the same into .DELDIR: no operation (%u), it would name all %u", ext.blk.tobedone.operation_id, disk[0].clustersize);
	failing = 0;
	tight = FALSE;
	r = deletefile(freeanodes);
	CHECK(r && !commits && alloc_data.tobefreed_index == 3 && alloc_data.tobefreed[0][TBF_BLOCKNR] == 5000 + 20000 - 8096 && alloc_data.tobefreed[2][TBF_BLOCKNR] == 5000 &&
		  alloc_data.tobefreed[2][TBF_SIZE] == 20000 - 2 * 8096, "enough of them: no commit, the file is freed in three pieces from its end");

	if (fails) { printf("freeblocks_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a commit while blocks are freed or an allocation is taken back can be finished by the next mount\n");
	return 0;
}
