/* LIVE @src directory.c @func NameHash @func IxMax @func IxItem @func IxInsertItem @func IxRemoveItem @func IxShiftRefs @func IxMoveRefs @func IxShiftLeaf @func IxSplitLeaf @func IxSplitIndex @func IxMergeLeaf
 *
 * Lifts the checkout's real splits of an indexed directory (PFS\3, a B+tree
 * on the name hash). IxNewBlock is mocked and can fail at a given call, as it
 * does when no reserved block or anode is free.
 *  - a full leaf moves its entries from about half its bytes on to a new
 *    leaf, never inside a run of one hash, and the index gets an item with
 *    the lowest hash of the new leaf behind the item of the old one; a lock
 *    and a listing on a moved entry, and the entry a rename tracks, follow
 *    it, references to the entries that stay do not move;
 *  - a key above every hash of the leaf, as ascending names give, gets a
 *    new empty leaf with that key, and the full leaf stays as it is;
 *  - a leaf whose entries all have one hash cannot be split;
 *  - no block for the new leaf: nothing changes;
 *  - a full leaf moves its upper entries to the next leaf, when that is the
 *    next block of the chain and has the room: whole runs of one hash, to
 *    the start of the next leaf, whose item takes the new lowest hash; a
 *    listing in the next leaf keeps its entry, a lock on a moved entry
 *    follows it; a next leaf elsewhere in the chain takes nothing;
 *  - a leaf under a third full after a delete moves its entries to the start
 *    of the next leaf, which takes its range, and goes; references follow,
 *    the entry a rename tracks too; a leaf that cannot be freed stays out
 *    of the index as an empty block with tag 0; an empty leaf, a leaf over a
 *    third full, a next leaf without a third of its room left, or one
 *    elsewhere in the chain change nothing;
 *  - removing the first item keeps its key, so the keys stay rising for
 *    the items a later split adds behind it;
 *  - the first split of an index block makes the root block over it, then
 *    moves the upper half of the items to a new index block; without a block
 *    for the root nothing changes, and without one for the new index block
 *    the root names the old index block alone, a valid index, and the next
 *    split goes on from there.
 */
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t ULONG; typedef int32_t LONG; typedef uint16_t UWORD; typedef int16_t WORD;
typedef uint8_t UBYTE; typedef int BOOL;
#define TRUE 1
#define FALSE 0

#define BLKSIZE 1024
struct dirblock { UWORD id, not_used; ULONG datestamp, ownanode, anodenr, parent; UBYTE entries[BLKSIZE - 20]; };
struct cdirblock { ULONG blocknr; UWORD used; struct dirblock blk; };
struct direntry { UBYTE next; UBYTE type; ULONG anode, fsize; UWORD cday, cmin, ctick; UBYTE protection, nlength; UBYTE startofname; } __attribute__((packed));
struct ixnode { UWORD zero, count; struct ixitem { ULONG key, anodenr; } item[0]; };
struct fileinfo { struct direntry *direntry; struct cdirblock *dirblock; };
typedef struct listentry { struct listentry *next; struct { struct { int dir; } flags; } type;
	union { struct fileinfo file; } info; } listentry_t;
typedef struct lockentry { listentry_t le; struct fileinfo nextentry; ULONG nextanode; } lockentry_t;
struct volumedata { struct { listentry_t *head; } fileentries; };
struct cachedblock;
typedef struct globaldata { UWORD locknr; struct volumedata *currentvolume; struct fileinfo *ixtrack; } globaldata;

#define DB_ENTRYSPACE (BLKSIZE - 20)
#define IXT_INDEX 0xffff
#define IXT_ROOT 0xfffe
#define IXT_LEAF 0xfffd
#define IX_INDEX(b) ((b)->ownanode)
#define LOCK(blk) ((blk)->used = g->locknr)
#define FIRSTENTRY(b) ((struct direntry *)((b)->blk.entries))
#define NEXTENTRY(e) ((struct direntry *)((UBYTE *)(e) + (e)->next))
#define HeadOf(l) ((l)->head)
#define IX_KEY(e) NameHash(&(e)->nlength)

/* ---- mocks ---- */
static struct cdirblock pool[4];
static ULONG pool_nr[4];
static int made, fail_at;	/* fail_at: 1-based call of IxNewBlock that fails, 0 none */

static struct cdirblock *IxNewBlock(ULONG diranodenr, ULONG after, UWORD tag, ULONG parent,
	ULONG *nr, globaldata *g)
{
	struct cdirblock *blk;

	(void)after; (void)g;
	if (++made == fail_at || made > 4)
		return NULL;
	blk = &pool[made - 1];
	memset(blk, 0, sizeof *blk);
	blk->blk.not_used = tag;
	blk->blk.anodenr = diranodenr;
	blk->blk.parent = parent;
	*nr = pool_nr[made - 1] = 100 + made;
	return blk;
}
static BOOL MakeBlockDirty(struct cachedblock *blk, globaldata *g) { (void)blk; (void)g; return TRUE; }
static void IxSetAnchor(struct cdirblock *head, ULONG nr, globaldata *g)
{ IX_INDEX(&head->blk) = nr; MakeBlockDirty((struct cachedblock *)head, g); }
struct canode { ULONG clustersize, blocknr, next, nr; };
static ULONG chain_next;	/* anode behind the leaf in the chain */
static struct cdirblock *next_leaf;
static BOOL GetAnode(struct canode *a, ULONG nr, globaldata *g)
{ (void)g; a->clustersize = 1; a->blocknr = nr; a->nr = nr; a->next = chain_next; return TRUE; }
static WORD IxLoadLeaf(ULONG nr, ULONG diranodenr, struct cdirblock **blk, globaldata *g)
{ (void)nr; (void)diranodenr; (void)g; *blk = next_leaf; return 1; }
/* IxMergeLeaf: the first block, its index block, and the free of the leaf */
static struct cdirblock *mhead, *midx;
static int freed, free_result = 1;
static struct cdirblock *LoadDirBlock(ULONG blocknr, globaldata *g) { (void)blocknr; (void)g; return mhead; }
static ULONG IxAnchor(struct cdirblock *head, globaldata *g) { (void)g; return IX_INDEX(&head->blk); }
static struct cdirblock *IxLoadIndex(struct cdirblock *head, ULONG anchor, ULONG key, ULONG *nr,
	struct cdirblock **root, UWORD *rpos, BOOL *ioerr, globaldata *g)
{ (void)head; (void)key; (void)g; *nr = anchor; *root = NULL; *rpos = 0; *ioerr = FALSE; return midx; }
static WORD FreeDirBlock(struct cachedblock *blk, ULONG *nr, globaldata *g)
{ (void)g; *nr = ((struct cdirblock *)blk)->blocknr; freed++; return free_result; }

#include "gen/NameHash.c"		/* the REAL functions from ../../directory.c */
#include "gen/IxMax.c"
#include "gen/IxItem.c"
#include "gen/IxInsertItem.c"
#include "gen/IxRemoveItem.c"
#include "gen/IxShiftRefs.c"
#include "gen/IxMoveRefs.c"
#include "gen/IxShiftLeaf.c"
#include "gen/IxSplitLeaf.c"
#include "gen/IxSplitIndex.c"
#include "gen/IxMergeLeaf.c"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

#define DIR 5
#define INR 10
#define LNR 20

static globaldata gd;
static struct volumedata vol;
static struct cdirblock head, idx, leaf;
static listentry_t endmark;
static listentry_t filelock;
static lockentry_t listing;

static struct ixnode *nd(struct cdirblock *b) { return (struct ixnode *)b->blk.entries; }

/* an entry named name at e; returns the next place */
static struct direntry *put(struct direntry *e, const char *name, ULONG anode)
{
	UBYTE len = strlen(name);

	memset(e, 0, sizeof *e);
	e->next = (offsetof(struct direntry, startofname) + len + 2) & ~1;
	e->anode = anode;
	e->nlength = len;
	memcpy(&e->startofname, name, len);
	return NEXTENTRY(e);
}

static int count(struct cdirblock *b)
{
	struct direntry *e;
	int n = 0;

	for (e = FIRSTENTRY(b); e->next; e = NEXTENTRY(e))
		n++;
	return n;
}

/* a leaf of n names in hash order, at anode LNR, the only item of index I */
static void setup_leaf(int n, int samehash, int fail)
{
	char names[64][16], tmp[16];
	struct direntry *e;
	int i, j;

	memset(&head, 0, sizeof head);
	memset(&idx, 0, sizeof idx);
	memset(&leaf, 0, sizeof leaf);
	head.blk.anodenr = idx.blk.anodenr = leaf.blk.anodenr = DIR;
	IX_INDEX(&head.blk) = INR;
	idx.blk.not_used = IXT_INDEX;
	leaf.blk.not_used = IXT_LEAF;
	IxInsertItem(nd(&idx), 0, 0, LNR);
	for (i = 0; i < n; i++)
		/* the hash folds case: "aa00" and "AA00" have one hash */
		sprintf(names[i], samehash ? (i & 1 ? "AA%02d" : "aa%02d") : "File%02d", samehash ? 0 : i);
	/* sort by hash */
	for (i = 0; i < n; i++)
		for (j = i + 1; j < n; j++)
		{
			UBYTE a[17], b[17];

			a[0] = strlen(names[i]); memcpy(a + 1, names[i], a[0]);
			b[0] = strlen(names[j]); memcpy(b + 1, names[j], b[0]);
			if (NameHash(b) < NameHash(a))
			{
				strcpy(tmp, names[i]); strcpy(names[i], names[j]); strcpy(names[j], tmp);
			}
		}
	e = FIRSTENTRY(&leaf);
	for (i = 0; i < n; i++)
		e = put(e, names[i], 1000 + i);
	made = 0;
	fail_at = fail;
}

static struct direntry *nth(struct cdirblock *b, int n)
{
	struct direntry *e = FIRSTENTRY(b);

	while (n--)
		e = NEXTENTRY(e);
	return e;
}

int main(void)
{
	struct direntry *e, *keep;
	struct fileinfo tracked;
	ULONG prev, k;
	WORD r;
	int n, moved, i, stay;

	gd.currentvolume = &vol;
	vol.fileentries.head = &filelock;
	filelock.next = &listing.le;
	listing.le.next = &endmark;
	listing.le.type.flags.dir = 1;

	/* a full leaf: split by bytes, at a hash change */
	setup_leaf(30, 0, 0);
	n = count(&leaf);
	filelock.info.file.dirblock = &leaf;
	filelock.info.file.direntry = nth(&leaf, n - 1);
	listing.nextentry.dirblock = &leaf;
	listing.nextentry.direntry = nth(&leaf, n - 2);
	keep = nth(&leaf, 1);
	listing.le.info.file.dirblock = &leaf;
	listing.le.info.file.direntry = keep;
	tracked.dirblock = &leaf;
	tracked.direntry = nth(&leaf, n - 3);
	gd.ixtrack = &tracked;
	r = IxSplitLeaf(&idx, 0, &leaf, LNR, 0, &gd);
	gd.ixtrack = NULL;
	CHECK(r == 1, "leaf split: IxSplitLeaf returns %d, want 1", r);
	moved = count(&pool[0]);
	stay = count(&leaf);
	CHECK(made == 1 && pool[0].blk.not_used == IXT_LEAF, "leaf split: makes one new leaf");
	CHECK(stay + moved == n && stay >= n / 2 - 1 && moved >= n / 2 - 1,
		"leaf split: %d stay, %d move of %d", stay, moved, n);
	CHECK(nd(&idx)->count == 2 && nd(&idx)->item[1].anodenr == pool_nr[0] &&
		nd(&idx)->item[1].key == IX_KEY(FIRSTENTRY(&pool[0])),
		"leaf split: the index gets the new leaf with its lowest hash behind the old one");
	prev = 0;
	for (e = FIRSTENTRY(&leaf); e->next; e = NEXTENTRY(e))
		prev = IX_KEY(e);
	CHECK(prev < nd(&idx)->item[1].key, "leaf split: the hashes that stay are below the new item");
	k = 0;
	for (i = 0, e = FIRSTENTRY(&pool[0]); e->next; e = NEXTENTRY(e), i++)
	{
		CHECK(IX_KEY(e) >= k, "leaf split: the new leaf is in hash order");
		k = IX_KEY(e);
	}
	CHECK(filelock.info.file.dirblock == &pool[0] && filelock.info.file.direntry == nth(&pool[0], moved - 1) &&
		filelock.info.file.direntry->anode == 1000 + n - 1,
		"leaf split: a lock on the last entry follows it");
	CHECK(listing.nextentry.dirblock == &pool[0] && listing.nextentry.direntry == nth(&pool[0], moved - 2) &&
		listing.nextanode == pool_nr[0], "leaf split: a listing follows its next entry to the new leaf");
	CHECK(tracked.dirblock == &pool[0] && tracked.direntry == nth(&pool[0], moved - 3),
		"leaf split: the entry a rename tracks follows it");
	CHECK(listing.le.info.file.dirblock == &leaf && listing.le.info.file.direntry == keep,
		"leaf split: a reference to an entry that stays does not move");

	/* a key above every hash of the leaf: a new leaf of its own */
	setup_leaf(30, 0, 0);
	n = count(&leaf);
	r = IxSplitLeaf(&idx, 0, &leaf, LNR, 0xffffffff, &gd);
	CHECK(r == 1 && count(&leaf) == n && count(&pool[0]) == 0 && nd(&idx)->count == 2 &&
		nd(&idx)->item[1].key == 0xffffffff && nd(&idx)->item[1].anodenr == pool_nr[0],
		"append: the leaf keeps its entries and the new empty leaf gets the key");

	/* one hash only: no split */
	setup_leaf(30, 1, 0);
	r = IxSplitLeaf(&idx, 0, &leaf, LNR, 0, &gd);
	CHECK(r == 0 && made == 0 && nd(&idx)->count == 1, "one hash: IxSplitLeaf returns %d, want 0", r);

	/* no block for the new leaf: nothing changes */
	setup_leaf(30, 0, 1);
	n = count(&leaf);
	r = IxSplitLeaf(&idx, 0, &leaf, LNR, 0, &gd);
	CHECK(r == -1 && count(&leaf) == n && nd(&idx)->count == 1, "no block: IxSplitLeaf returns %d, want -1", r);

	/* the next leaf takes the upper entries: L holds the 22 lowest of 28
	 * names, M behind it in the chain the 6 highest */
	{
		static struct cdirblock m;
		struct direntry *me, *target;
		int all, lcount, mcount;

		setup_leaf(28, 0, 0);
		memset(&m, 0, sizeof m);
		m.blk.anodenr = DIR;
		m.blk.not_used = IXT_LEAF;
		me = FIRSTENTRY(&m);
		e = nth(&leaf, 22);
		memcpy(me, e, (UBYTE *)nth(&leaf, 28) - (UBYTE *)e + 1);
		memset(e, 0, (UBYTE *)nth(&m, 6) - (UBYTE *)me + 1);
		IxInsertItem(nd(&idx), 1, IX_KEY(FIRSTENTRY(&m)), LNR + 1);
		next_leaf = &m;
		chain_next = LNR + 1;
		all = count(&leaf) + count(&m);
		target = nth(&m, 2);
		listing.nextentry.dirblock = &m;
		listing.nextentry.direntry = target;
		filelock.info.file.dirblock = &leaf;
		filelock.info.file.direntry = nth(&leaf, 21);
		k = filelock.info.file.direntry->anode;
		r = IxShiftLeaf(&idx, 0, &leaf, LNR, 40, &gd);
		lcount = count(&leaf);
		mcount = count(&m);
		CHECK(r == 1 && lcount + mcount == all && lcount < 22 && mcount > 6,
			"shift: returns %d, %d stay and %d in the next leaf", r, lcount, mcount);
		CHECK(nd(&idx)->item[1].key == IX_KEY(FIRSTENTRY(&m)), "shift: the item of the next leaf takes its lowest hash");
		for (prev = 0, e = FIRSTENTRY(&m); e->next; e = NEXTENTRY(e))
		{
			CHECK(IX_KEY(e) >= prev, "shift: the next leaf stays in hash order");
			prev = IX_KEY(e);
		}
		CHECK(listing.nextentry.dirblock == &m && listing.nextentry.direntry == nth(&m, mcount - 4),
			"shift: a listing in the next leaf keeps its entry");
		CHECK(filelock.info.file.dirblock == &m && filelock.info.file.direntry->anode == k,
			"shift: a lock on a moved entry follows it");

		chain_next = LNR + 7;
		n = count(&leaf);
		r = IxShiftLeaf(&idx, 0, &leaf, LNR, 40, &gd);
		CHECK(r == 0 && count(&leaf) == n, "shift: a next leaf elsewhere in the chain takes nothing");
	}

	/* merge: L at item 1 holds the 4 lowest of 15 names, N behind it the rest */
	{
		static struct cdirblock m;
		struct direntry *me;
		int lcount, mcount;

		setup_leaf(15, 0, 0);
		leaf.blocknr = LNR;
		mhead = &head;
		midx = &idx;
		nd(&idx)->item[0].anodenr = LNR - 1;
		IxInsertItem(nd(&idx), 1, IX_KEY(FIRSTENTRY(&leaf)) - 1, LNR);
		memset(&m, 0, sizeof m);
		m.blk.anodenr = DIR;
		m.blk.not_used = IXT_LEAF;
		me = FIRSTENTRY(&m);
		e = nth(&leaf, 4);
		memcpy(me, e, (UBYTE *)nth(&leaf, 15) - (UBYTE *)e + 1);
		memset(e, 0, (UBYTE *)nth(&m, 11) - (UBYTE *)me + 1);
		IxInsertItem(nd(&idx), 2, IX_KEY(FIRSTENTRY(&m)), LNR + 1);
		next_leaf = &m;
		chain_next = LNR + 1;
		k = nd(&idx)->item[1].key;
		listing.nextentry.dirblock = &leaf;
		listing.nextentry.direntry = nth(&leaf, 2);
		filelock.info.file.dirblock = &m;
		filelock.info.file.direntry = FIRSTENTRY(&m);
		prev = FIRSTENTRY(&m)->anode;
		tracked.dirblock = &leaf;
		tracked.direntry = nth(&leaf, 3);
		gd.ixtrack = &tracked;
		freed = 0;
		r = IxMergeLeaf(DIR, &leaf, IX_KEY(FIRSTENTRY(&leaf)), &gd);
		gd.ixtrack = NULL;
		lcount = count(&leaf);
		mcount = count(&m);
		CHECK(r == TRUE && freed == 1 && lcount == 0 && mcount == 15, "merge: returns %d, %d left, %d in the next leaf",
			r, lcount, mcount);
		CHECK(nd(&idx)->count == 2 && nd(&idx)->item[1].anodenr == LNR + 1 && nd(&idx)->item[1].key == k,
			"merge: the next leaf takes the item place and the range of the merged one");
		for (prev = 0, e = FIRSTENTRY(&m); e->next; e = NEXTENTRY(e))
		{
			CHECK(IX_KEY(e) >= prev, "merge: the next leaf stays in hash order");
			prev = IX_KEY(e);
		}
		CHECK(listing.nextentry.dirblock == &m && listing.nextentry.direntry == nth(&m, 2) &&
			listing.nextanode == LNR + 1, "merge: a listing follows its next entry");
		CHECK(filelock.info.file.dirblock == &m && filelock.info.file.direntry == nth(&m, 4),
			"merge: a lock in the next leaf keeps its entry");
		CHECK(tracked.dirblock == &m && tracked.direntry == nth(&m, 3), "merge: the tracked entry follows it");

		/* the leaf cannot be freed: out of the index, an empty block with tag 0 */
		setup_leaf(15, 0, 0);
		leaf.blocknr = LNR;
		nd(&idx)->item[0].anodenr = LNR - 1;
		IxInsertItem(nd(&idx), 1, IX_KEY(FIRSTENTRY(&leaf)) - 1, LNR);
		memset(&m, 0, sizeof m);
		m.blk.anodenr = DIR;
		m.blk.not_used = IXT_LEAF;
		me = FIRSTENTRY(&m);
		e = nth(&leaf, 4);
		memcpy(me, e, (UBYTE *)nth(&leaf, 15) - (UBYTE *)e + 1);
		memset(e, 0, (UBYTE *)nth(&m, 11) - (UBYTE *)me + 1);
		IxInsertItem(nd(&idx), 2, IX_KEY(FIRSTENTRY(&m)), LNR + 1);
		k = nd(&idx)->item[1].key;
		freed = 0;
		free_result = -1;
		r = IxMergeLeaf(DIR, &leaf, IX_KEY(FIRSTENTRY(&leaf)), &gd);
		free_result = 1;
		CHECK(r == FALSE && freed == 1 && count(&leaf) == 0 && leaf.blk.not_used == 0 && count(&m) == 15 &&
			nd(&idx)->count == 2 && nd(&idx)->item[1].anodenr == LNR + 1 && nd(&idx)->item[1].key == k,
			"merge, free fails: the index names the next leaf only, the leaf is an empty block with tag 0");

		/* an empty leaf that a reference keeps: nothing */
		setup_leaf(0, 0, 0);
		leaf.blocknr = LNR;
		leaf.blk.not_used = IXT_LEAF;
		IxInsertItem(nd(&idx), 1, 0x7fffffff, LNR + 1);
		freed = 0;
		r = IxMergeLeaf(DIR, &leaf, 0, &gd);
		CHECK(r == FALSE && freed == 0 && nd(&idx)->count == 2, "merge: an empty leaf stays");

		/* over a third full: nothing */
		setup_leaf(15, 0, 0);
		leaf.blocknr = LNR;
		IxInsertItem(nd(&idx), 1, 0x7fffffff, LNR + 1);
		freed = 0;
		n = count(&leaf);
		r = IxMergeLeaf(DIR, &leaf, IX_KEY(FIRSTENTRY(&leaf)), &gd);
		CHECK(r == FALSE && freed == 0 && count(&leaf) == n, "merge: a leaf over a third full stays");

		/* the next leaf elsewhere in the chain: nothing */
		setup_leaf(4, 0, 0);
		leaf.blocknr = LNR;
		IxInsertItem(nd(&idx), 1, 0x7fffffff, LNR + 1);
		memset(&m, 0, sizeof m);
		m.blk.not_used = IXT_LEAF;
		chain_next = LNR + 7;
		r = IxMergeLeaf(DIR, &leaf, IX_KEY(FIRSTENTRY(&leaf)), &gd);
		CHECK(r == FALSE && freed == 0 && count(&leaf) == 4, "merge: a next leaf elsewhere in the chain takes nothing");

		/* the next leaf would keep less than a third free: nothing */
		chain_next = LNR + 1;
		me = FIRSTENTRY(&m);
		for (i = 0; i < 3; i++)
		{
			char longname[201];

			memset(longname, 'z', 200);
			longname[200] = 0;
			me = put(me, longname, 3000 + i);
		}
		*(UBYTE *)me = 0;
		r = IxMergeLeaf(DIR, &leaf, IX_KEY(FIRSTENTRY(&leaf)), &gd);
		CHECK(r == FALSE && freed == 0 && count(&leaf) == 4, "merge: a next leaf without a third free stays");
	}

	/* the first item goes: the next one takes its place with its key */
	setup_leaf(0, 0, 0);
	IxInsertItem(nd(&idx), 1, 100, 201);
	IxInsertItem(nd(&idx), 2, 200, 202);
	IxRemoveItem(nd(&idx), 0);
	CHECK(nd(&idx)->count == 2 && nd(&idx)->item[0].key == 0 && nd(&idx)->item[0].anodenr == 201 &&
		nd(&idx)->item[1].key == 200, "remove the first item: it keeps key 0");
	IxRemoveItem(nd(&idx), 1);
	CHECK(nd(&idx)->count == 1 && nd(&idx)->item[0].anodenr == 201, "remove another item");

	/* index block splits: I full with items of keys 0, 10, 20, ... */
	setup_leaf(0, 0, 1);
	for (i = 1; i < IxMax(&gd); i++)
		IxInsertItem(nd(&idx), i, i * 10, 200 + i);
	r = IxSplitIndex(&head, NULL, 0, &idx, INR, &gd);
	CHECK(r == -1 && IX_INDEX(&head.blk) == INR && nd(&idx)->count == IxMax(&gd),
		"no root block: IxSplitIndex returns %d, want -1, and nothing changes", r);

	made = 0;
	fail_at = 2;
	r = IxSplitIndex(&head, NULL, 0, &idx, INR, &gd);
	CHECK(r == -1 && IX_INDEX(&head.blk) == pool_nr[0] && pool[0].blk.not_used == IXT_ROOT &&
		nd(&pool[0])->count == 1 && nd(&pool[0])->item[0].key == 0 && nd(&pool[0])->item[0].anodenr == INR &&
		nd(&idx)->count == IxMax(&gd),
		"no new index block: the root names I alone and I keeps its items");

	made = 1;
	fail_at = 0;
	r = IxSplitIndex(&head, &pool[0], 0, &idx, INR, &gd);
	CHECK(r == 1 && made == 2 && pool[1].blk.not_used == IXT_INDEX, "next split: makes the new index block");
	CHECK(nd(&idx)->count + nd(&pool[1])->count == IxMax(&gd) && nd(&idx)->count == IxMax(&gd) / 2,
		"next split: the upper half moves");
	CHECK(nd(&pool[0])->count == 2 && nd(&pool[0])->item[1].anodenr == pool_nr[1] &&
		nd(&pool[0])->item[1].key == nd(&pool[1])->item[0].key,
		"next split: the root gets the new index block with its lowest key");

	if (failures)
		return 1;
	printf("  PASS: a full leaf moves its upper half by hash to a new leaf, references follow, one hash\n"
		"        cannot split; a leaf under a third merges into the next; an index block splits under a root\n"
		"        block, and a missing block changes nothing\n");
	return 0;
}
