/* LIVE @src directory.c @func GetFirstNonEmptyDE @func GetNextEntryBlock @func GetNextEntry @func DirChainEnds @func NextDirAnode @func NewFirstDirBlock @src anodes.c @func GetNextAnode
 *
 * Lists a directory of three blocks with the checkout's real ExNext code while
 * new entries make a new first block. The old first block then has another
 * anode: the listing goes on behind it and shows no entry twice. The position
 * in another directory and the slot number a lock on the deldir keeps in the
 * same field stay.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

#define PFS_ERROR_INCONSISTENT 213
#define NANODES 32
#define DIR 5

struct MinList { void *mlh_Head; };
#define HeadOf(list) ((void *)((list)->mlh_Head))
struct cdirblock { ULONG blocknr, used; struct { ULONG anodenr, parent; UBYTE entries[64]; } blk; };
struct canode { ULONG clustersize, blocknr, next, nr; };
struct anodewalk { ULONG mark, steps; };
struct fileinfo { struct direntry *direntry; struct cdirblock *dirblock; };
typedef struct listentry { struct listentry *next; ULONG anodenr; } listentry_t;
typedef struct lockentry {
	listentry_t le;
	ULONG nextanode;
	struct anodewalk nextwalk;
	struct fileinfo nextentry;
	SIPTR nexterror;
} lockentry_t;
struct volumedata { struct MinList fileentries; };
typedef struct globaldata { struct volumedata *currentvolume; ULONG locknr; } globaldata;

#define FIRSTENTRY(blok) ((struct direntry *)((blok)->blk.entries))
#define NEXTENTRY(de) ((struct direntry *)((UBYTE *)(de) + (de)->next))
#define LOCK(blk) ((blk)->used = g->locknr)

static struct canode tab[NANODES];
static struct cdirblock blocks[NANODES];		/* the block of blocknr n */
static ULONG nextfree;

static BOOL GetAnode(struct canode *a, ULONG nr, globaldata *g) { (void)g; *a = tab[nr]; a->nr = nr; return nr < NANODES; }
static BOOL SaveAnode(struct canode *a, ULONG nr, globaldata *g) { (void)g; tab[nr] = *a; return TRUE; }
static ULONG AllocAnode(ULONG c, globaldata *g) { (void)c; (void)g; return nextfree++; }
static ULONG AllocReservedBlock(globaldata *g) { (void)g; return nextfree++; }
static BOOL FreeAnode(ULONG nr, globaldata *g) { (void)nr; (void)g; return TRUE; }
static void FreeReservedBlock(ULONG nr, globaldata *g) { (void)nr; (void)g; }
static struct cdirblock *LoadDirBlock(ULONG nr, globaldata *g) { (void)g; return &blocks[nr]; }
static struct cdirblock *MakeDirBlock(ULONG nr, ULONG an, ULONG root, ULONG parent, globaldata *g)
{ (void)an; (void)root; (void)parent; (void)g; blocks[nr].blocknr = nr; return &blocks[nr]; }

static BOOL GetFirstNonEmptyDE(struct canode *anode, BOOL skip, lockentry_t *le, globaldata *g);
#include "gen/GetNextAnode.c"
#include "gen/DirChainEnds.c"
#include "gen/NextDirAnode.c"
#include "gen/GetFirstNonEmptyDE.c"
#include "gen/GetNextEntryBlock.c"
#include "gen/GetNextEntry.c"
#include "gen/NewFirstDirBlock.c"

static struct volumedata vol;
static globaldata G = { &vol, 1 };
static lockentry_t le, other, deldir;
static listentry_t tail;

/* two entries of 24 bytes in block nr, their anodes first and first + 1 */
static void fill(ULONG nr, ULONG first)
{
	struct direntry *de = FIRSTENTRY(&blocks[nr]);

	blocks[nr].blocknr = nr;
	de->next = 24; de->anode = first;
	de = NEXTENTRY(de);
	de->next = 24; de->anode = first + 1;
}

int main(void)
{
	struct canode anode;
	ULONG seen[16];
	int at, n;

	for (at = 0; at < 6; at++)			/* the entry shown when the new block is made */
	{
		memset(tab, 0, sizeof(tab)); memset(blocks, 0, sizeof(blocks));
		tab[DIR].blocknr = 20; tab[DIR].next = 6;
		tab[6].blocknr = 21; tab[6].next = 7;
		tab[7].blocknr = 22;
		fill(20, 100); fill(21, 102); fill(22, 104);
		nextfree = 10;
		memset(&le, 0, sizeof(le)); memset(&other, 0, sizeof(other)); memset(&deldir, 0, sizeof(deldir));
		le.le.anodenr = DIR; le.le.next = &other.le;
		other.le.anodenr = 9; other.nextanode = 9; other.le.next = &deldir.le;
		deldir.le.anodenr = 0; deldir.nextanode = DIR; deldir.le.next = &tail;
		vol.fileentries.mlh_Head = &le;

		le.nextwalk.mark = DIR;
		GetAnode(&anode, DIR, &G);
		GetFirstNonEmptyDE(&anode, FALSE, &le, &G);
		for (n = 0; le.nextentry.direntry && n < 16; n++)
		{
			seen[n] = le.nextentry.direntry->anode;
			if (n == at)
			{
				struct cdirblock *blk = NewFirstDirBlock(DIR, 1, &G);
				CHECK(blk && tab[DIR].blocknr == blk->blocknr, "the new block is the first one");
				fill(blk->blocknr, 98);
			}
			GetNextEntry(&le, &G);
		}
		CHECK(n == 6 && seen[0] == 100 && seen[1] == 101 && seen[2] == 102 && seen[5] == 105 && !le.nexterror,
			  "new first block at entry %d: each of the 6 entries listed once (%d listed)", at, n);
		CHECK(other.nextanode == 9 && deldir.nextanode == DIR, "other directory and deldir: position kept");
	}

	if (fails) { printf("dir_exnext_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a listing shows no entry twice when the directory gets a new first block\n");
	return 0;
}
