/* LIVE @src anodes.c @func LastIndex @func MakeAnodeBitmap @func big_GetAnodeBlock @func big_NewAnodeBlock
 *
 * Mount reads the anode index tree to size the anode bitmap: the last anode
 * block is the last entry of the last index block that can be read and is not
 * empty. An empty superblock or index block (left when allocating the block
 * below it failed, or built by pfsdoctor) and a superindex slot or index
 * block that cannot be read are passed over; only a tree without a single
 * anode block is refused.
 * An anode block found in the cache under another seqnr (two index entries
 * naming one block) is refused like a wrong block read from disk.
 * A new anode block is locked while its index block is made dirty: that can
 * read a superblock, which would take the place of the oldest unlocked block.
 * The anode block asked for last is returned again without its index block and
 * becomes the most recently used one, unless its buffer was wiped, holds
 * another block by now or is one of another volume.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include "live.h"
#include "pfs3disk.h"

#define IPB 64
#define DB(x)
#define DBERR(x)
#define RESCLUSTER 1
#define HASHM_ANODE 7
#define AFS_ERROR_ANODE_ERROR 1
#define AFS_ERROR_DNV_WRONG_ANID 2
#define ANBLK_RECENT 8
#define andata (g->glob_anodedata)
#define LOCK(blk) ((blk)->used = g->locknr)

struct cachedblock { int dummy; };
struct cindexblock { ULONG blocknr; UWORD used; struct { UWORD id, seqnr; LONG index[IPB]; } blk; };
struct canodeblock { struct volumedata *volume; ULONG blocknr; UWORD used; BOOL changeflag; struct { UWORD id, seqnr; } blk; };
struct crootblockextension { struct { ULONG superindex[MAXSUPER + 1]; } blk; };
struct volumedata { BOOL metadata_error; struct crootblockextension *rblkextension; void *anblks; };
typedef struct globaldata {
	BOOL supermode;
	UWORD locknr;
	struct volumedata *currentvolume;
	struct rootblock *rootblock;
	struct { ULONG *anblkbitmap, anblkbitmapsize, maxanseqnr, maxanodeseqnr; UWORD indexperblock; struct canodeblock *recent[ANBLK_RECENT]; } glob_anodedata;
} globaldata;

static int msgs, lastmsg, nindex;
static struct canodeblock *newest;
#define MakeLRU(blk) (newest = (blk))
static struct cindexblock sb[MAXSUPER + 1], ib[MAXSUPER + 1][IPB];
static int sbok[MAXSUPER + 1], badib = -1;
static struct canodeblock cached, fresh;
static BOOL incache;

static struct cindexblock *GetSuperBlock(UWORD nr, globaldata *g) { (void)g; return nr <= MAXSUPER && sbok[nr] ? &sb[nr] : NULL; }
static struct cindexblock *GetIndexBlock(UWORD nr, globaldata *g)
{
	struct cindexblock *s;

	nindex++;
	if (!g->supermode)
		return nr < IPB && g->rootblock->idx.small.indexblocks[nr] && nr != badib ? &ib[0][nr] : NULL;
	s = GetSuperBlock(nr / IPB, g);
	return s && s->blk.index[nr % IPB] && nr != badib ? &ib[nr / IPB][nr % IPB] : NULL;
}
static void *AllocMemP(ULONG n, globaldata *g) { (void)g; return malloc(n); }
static void FreeMemP(void *p, globaldata *g) { (void)g; free(p); }
static void ErrorMsg(int m, ULONG *a, globaldata *g) { (void)a; (void)g; msgs++; lastmsg = m; }
static ULONG divide(ULONG a, UWORD b) { return ((a % b) << 16) | (a / b); }
static struct cachedblock *CheckCache(void *l, int m, ULONG b, globaldata *g) { (void)l; (void)m; (void)g; return incache && b == cached.blocknr ? (struct cachedblock *)&cached : NULL; }
#define AllocLRURead AllocLRU
static struct cachedblock *AllocLRU(globaldata *g) { (void)g; return (struct cachedblock *)&fresh; }
static void FreeLRU(struct cachedblock *b) { (void)b; }
static ULONG RawRead(UBYTE *p, ULONG n, ULONG b, globaldata *g) { (void)n; (void)b; (void)g; memcpy(p, &cached.blk, sizeof(cached.blk)); return 0; }
static void Hash(struct canodeblock *b, void *l, int m) { (void)b; (void)l; (void)m; }
static BOOL ReallocAnodeBitmap(ULONG seqnr, globaldata *g) { (void)seqnr; (void)g; return TRUE; }
static struct cindexblock *NewIndexBlock(UWORD nr, globaldata *g) { (void)nr; (void)g; return NULL; }
static ULONG AllocReservedBlock(globaldata *g) { (void)g; return 900; }
static int lockedfresh;
static BOOL MakeBlockDirty(struct cachedblock *b, globaldata *g) { lockedfresh = b == (struct cachedblock *)&ib[0][1] && fresh.used == g->locknr; return TRUE; }

#include "gen/LastIndex.c"
#include "gen/MakeAnodeBitmap.c"
#include "gen/big_GetAnodeBlock.c"
#include "gen/big_NewAnodeBlock.c"

static struct crootblockextension rext;
static struct volumedata vol = { FALSE, &rext }, othervol;
static struct rootblock root;
static globaldata gd = { TRUE, 7, &vol, &root };

/* superblocks 0..ns-1, every index block full except the last one of the last superblock with last+1 entries */
static void tree(int ns, int nlast_ib, int last)
{
	int s, i, j;

	memset(sb, 0, sizeof(sb)); memset(ib, 0, sizeof(ib)); memset(sbok, 0, sizeof(sbok)); memset(&rext, 0, sizeof(rext));
	for (s = 0; s < ns; s++)
	{
		rext.blk.superindex[s] = 100 + s; sbok[s] = 1;
		for (i = 0; i < (s < ns - 1 ? IPB : nlast_ib); i++)
		{
			sb[s].blk.index[i] = 200 + s * IPB + i;
			for (j = 0; j < (s < ns - 1 || i < nlast_ib - 1 ? IPB : last + 1); j++)
				ib[s][i].blk.index[j] = 1000 + j;
		}
	}
}

static int mount(void)
{
	msgs = 0; vol.metadata_error = FALSE;
	MakeAnodeBitmap(FALSE, &gd);
	return !vol.metadata_error;
}

int main(void)
{
	globaldata *g = &gd;

	andata.indexperblock = IPB;
	andata.maxanodeseqnr = (MAXSUPER + 1) * IPB * IPB - 1;

	tree(1, 2, 5);
	CHECK(mount() && andata.maxanseqnr == IPB + 5 && !msgs, "healthy tree (max %u)", andata.maxanseqnr);

	tree(1, 2, -1);
	CHECK(mount() && andata.maxanseqnr == IPB - 1, "empty last index block: up to the one before it (max %u)", andata.maxanseqnr);

	tree(2, 0, 0); rext.blk.superindex[1] = 101; sbok[1] = 1;
	CHECK(mount() && andata.maxanseqnr == IPB * IPB - 1, "empty last superblock: up to the one before it (max %u)", andata.maxanseqnr);

	tree(1, 2, 5); rext.blk.superindex[1] = 101; sbok[1] = 1;
	CHECK(mount() && andata.maxanseqnr == IPB + 5, "empty superblock behind one with 2 index blocks (pfsdoctor): skipped (max %u)", andata.maxanseqnr);

	tree(1, 1, 9); sb[0].blk.index[1] = 201;
	CHECK(mount() && andata.maxanseqnr == 9, "empty index block behind one with 10 entries: up to its last entry (max %u)", andata.maxanseqnr);

	tree(1, 3, 5); badib = 2;
	CHECK(mount() && andata.maxanseqnr == 2 * IPB - 1, "last index block unreadable: up to the one before it (max %u)", andata.maxanseqnr);
	badib = -1;

	tree(1, 2, 5); rext.blk.superindex[9] = 0xb65bff;
	CHECK(mount() && andata.maxanseqnr == IPB + 5, "unreadable slot behind the last superblock: skipped (max %u)", andata.maxanseqnr);

	tree(1, 0, 0);
	CHECK(!mount() && msgs == 1, "superblock without an index block: refused");

	tree(1, 1, -1);
	CHECK(!mount(), "only index block empty: refused");

	tree(0, 0, 0);
	CHECK(!mount(), "no superindex at all: refused");

	tree(1, 2, 5); sbok[0] = 0;
	CHECK(!mount(), "the only superblock unreadable: refused");

	/* without supermode the rootblock names the index blocks */
	gd.supermode = FALSE;
	tree(1, 2, 5); root.idx.small.indexblocks[0] = 200; root.idx.small.indexblocks[1] = 201;
	CHECK(mount() && andata.maxanseqnr == IPB + 5 && !msgs, "small index: healthy (max %u)", andata.maxanseqnr);
	tree(1, 2, -1);
	CHECK(mount() && andata.maxanseqnr == IPB - 1, "small index: empty last index block: up to the one before it (max %u)", andata.maxanseqnr);
	tree(1, 2, 5); badib = 1;
	CHECK(mount() && andata.maxanseqnr == IPB - 1, "small index: last index block unreadable: up to the one before it (max %u)", andata.maxanseqnr);
	badib = -1; gd.supermode = TRUE;

	/* anode blocks: seqnr 70 = index block 1 entry 6 */
	tree(1, 2, 63);
	ib[0][1].blk.index[6] = 500;
	cached.volume = &vol; cached.blocknr = 500; cached.blk.id = ABLKID; cached.blk.seqnr = 70; incache = TRUE; msgs = 0;
	CHECK(big_GetAnodeBlock(70, &gd) == &cached && !msgs, "cached block of the same seqnr returned");

	nindex = 0; newest = NULL;
	CHECK(big_GetAnodeBlock(70, &gd) == &cached && !nindex && newest == &cached && !msgs,
		  "the same one again: without its index block (%d), as the most recently used one", nindex);
	/* from here the index names no block for 70: only the remembered buffer could still give one */
	ib[0][1].blk.index[6] = 0;
	CHECK(!big_GetAnodeBlock(78, &gd), "another seqnr of the same slot: not the remembered one");
	cached.blk.id = IBLKID;
	CHECK(!big_GetAnodeBlock(70, &gd), "buffer in use for an index block of that number: not taken");
	cached.blk.id = ABLKID; cached.volume = NULL;
	CHECK(!big_GetAnodeBlock(70, &gd), "wiped buffer or one just handed out: not taken");
	cached.volume = &othervol;
	CHECK(!big_GetAnodeBlock(70, &gd), "block of another volume: not taken");
	cached.volume = &vol;
	CHECK(big_GetAnodeBlock(70, &gd) == &cached, "nothing else keeps it from being taken");
	ib[0][1].blk.index[6] = 500; msgs = 0;

	ib[0][1].blk.index[7] = 500;
	CHECK(!big_GetAnodeBlock(71, &gd) && msgs == 1 && lastmsg == AFS_ERROR_DNV_WRONG_ANID,
		  "cached block named by a second index entry: refused (msgs=%d)", msgs);
	incache = FALSE; msgs = 0;
	CHECK(!big_GetAnodeBlock(71, &gd) && msgs == 1, "the same block read from disk: refused too");

	ib[0][1].blk.index[8] = 0;
	CHECK(big_NewAnodeBlock(72, &gd) == &fresh && ib[0][1].blk.index[8] == 900 && lockedfresh && !fresh.used && !ib[0][1].used,
		  "new anode block: locked while its index block is made dirty (%d), then both as before", lockedfresh);

	if (fails) { printf("anode_index_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: empty or unreadable index blocks do not stop the mount, a block is never taken for another one, a new one is locked\n");
	return 0;
}
