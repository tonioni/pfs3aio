/* LIVE @src pfsdoctor/standardscan.c @macro pushdirstack @macro popdirstack @func bg_InitBitmap @func bg_KillBitmap @func bg_ItemUsed @func bg_IsItemUsed @func IsAnodeUsed @func AnodeUsed @func ResBlockUsed @func ResBitFree @func WasFree @func OfToday @func AnodeBlockMissing @func NewResBlock @func NewAnodeBlock @func EmptyAnode @func Upper @func SameName @func FoundBlock @func NamedEntry @func NameTaken @func AddDirBlock @func MainBlockUsed @func Main32Used @func AddExtraFields @func FindTwice @func ClaimWaits @func NextOrphan @func Nameless @func Behind @func KeepNameless @func InLost @func NewDirBlock @func AddEntry @func NewEntry @func RecoveredDir @func NameIt @func Recover @func RepairDirTree
 *
 * At the end of REPAIR files and directories whose entry is nowhere get
 * one in the directory "Recovered" of the root, with their anode number as a name:
 * what has its blocks for itself, all of them in use when the volume was written last. So
 * what was deleted stays deleted, also when .DELDIR is lost, or the delete was cut off. A file
 * that was only getting shorter as the power went comes back.
 * The bitmap tells that, but not of an anode newer than it: when the write of the bitmap
 * got lost the files made since would go.
 * An empty file is not worth a name. A directory comes with all in it: first those that no
 * other lost one names, the files that nobody has then in a later pass. A chain of anodes
 * is one file from its head on, and ends before an anode that does not count. When that has
 * a name, but another size than its entry said, the next pass comes first: in an older block
 * that goes then (IsOlder), it is from before the anode was of this file, which got its first
 * blocks only. A name that
 * is taken gives way to the next number, a file "Recovered" to "Recovered 2". Each block
 * is on the disk before it is named. Without room for the entries all of it stays in use,
 * and REPAIR ends with an error: after a delete it can be run again.
 * When the root directory lost its last block and no older copy fits, it gets an empty
 * block in another place, once, and what was in it a name like all others.
 *
 * When all anodes are in use REPAIR makes a new block of them, as the handler does:
 * else a directory could not take back its entries from an older copy. The block is on
 * the disk before the index names it. A new block takes only a place that was free when
 * the volume was written last. When that is not known it takes
 * none with a block of a directory or of .DELDIR: one that lost its name can be there.
 * The length of a name comes from the name: sprintf of amiga.lib does not return it.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_remove, e_empty, e_read_error, e_not_found, e_double_allocation, e_outside_bitmap_error };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define SIZEOF_RESBLOCK 1024
#define ANODES_PER_BLOCK 84
#define INDEX_PER_BLOCK 253
#define pfscalloc calloc
#define pfsmalloc malloc
#define pfsfree free
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
typedef union { uint16 id; indexblock_t indexblock; anodeblock_t anodeblock; dirblock_t dirblock; uint8 b[SIZEOF_RESBLOCK]; } reservedblock_t;
typedef struct { uint32 blocknr; enum mode mode; reservedblock_t *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; dirblock_t *data; } c_dirblock_t;
typedef struct { uint32 start, stop, step, lwsize, *map; bool valid; } bitmap_t;
#define ST_USERDIR 2					/* dos/dosextens.h */
#define ST_FILE (-3)
#define MAX_ENTRYSIZE 254
#define FIRSTENTRY(blok) ((struct direntry*)((blok)->data->entries))
#define max(a, b) ((a) > (b) ? (a) : (b))
enum nameless { LOST_NOTHING, LOST_BLOCK, LOST_DATA, LOST_DIR };	/* as in standardscan.c */

/* a volume with blocks of 1024 bytes: the reserved area from 2 to 65, the index of the anodes in 3, their block 0 in 4 */
#define LASTRES 65
static reservedblock_t disk[LASTRES + 1];
static bool unwritten[LASTRES + 1];			/* not on the disk yet */
static uint32 bad;					/* cannot be read, nor written */
static bool noindex;
static int early;					/* blocks named before they were on the disk */
static rootblock_t root, *rbl = &root;
static struct {
	enum { syntax, resbitmap, mainbitmap, anodebitmap } stage; bitmapblock_t *committed; uint32 nbits, empty, deleting;
	struct { bitmapblock_t *data; } bitmap; bitmap_t *owned; char recovered[24]; int recoveries, lastpass, pass; bool newroot, shorter;
	struct twice { struct twice *next; uint32 anodenr, datestamp; int pass; } *twice;	/* standardscan.c */
	struct longfile { struct longfile *next; uint32 anodenr; } *longfiles;
} ss;
static bool redosyntax;
static char bericht[256];
static int errors, fixes;
static void adderror(char *t, ...) { errors++; CHECK(!strcmp(t, "No room for Recovered. Remove a directory, then run REPAIR again"), "error %s", t); }
static bool doubles;					/* blocks that somebody has are marked again on purpose */
static void addfileerror(char *t, ...) { if (!doubles) adderror(t); }
static char said[80];					/* the last message */
static void fixederror(char *t, ...)
{
	va_list list;

	fixes++;
	va_start(list, t);
	vsnprintf(said, sizeof(said), t, list);
	va_end(list);
}
static bool wasfree[1000];				/* data blocks that were free when the volume was written last */
static bool DataWasFree(uint32 nr)
{
	CHECK(nr < 1000, "block %u is behind the end of the volume", nr);
	return nr < 1000 && wasfree[nr];
}

static error_t getblock(cachedblock_t *b, uint32 nr)
{
	if (nr < 2 || nr > LASTRES || nr == bad)
		return e_read_error;
	*b->data = disk[nr];
	b->blocknr = nr;
	b->mode = check;
	return e_none;
}
static void named(uint32 nr) { early += nr && nr <= LASTRES && unwritten[nr]; }
static error_t writeblock(cachedblock_t *b)
{
	struct direntry *de = (struct direntry *)b->data->dirblock.entries;
	int i;

	if (b->data->id == IBLKID)
		for (i = 0; i < INDEX_PER_BLOCK; i++)
			named(b->data->indexblock.index[i]);
	if (b->data->id == DBLKID)
		for (; de->next; de = NEXTENTRY(de))
			if (de->type == ST_USERDIR)
				named(disk[3].indexblock.index[de->anode >> 16]);
	disk[b->blocknr] = *b->data;
	unwritten[b->blocknr] = true;
	return e_none;
}
static void UpdateCache(void) { memset(unwritten, 0, sizeof(unwritten)); }
static void status(int l, char *t, uint32 n) { (void)l; (void)t; (void)n; }
static void showmsg(char *t, ...) { (void)t; }
static struct {
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); void (*status)(int, char *, uint32); void (*showmsg)(char *, ...);
	uint32 rescluster, firstblock, disksize, blocksize, blockshift; bitmap_t *resbitmap, *mainbitmap, *anodebitmap;
} volume = { getblock, writeblock, status, showmsg, 1, 100, 1000, 1024, 10 };
static enum mode mode = repair;
struct dirstack { struct dirstack *parent; char name[8]; uint32 anodenr; char *objecttype; };
static struct dirstack *currentobject;
static char dirtype[] = "DIR ";
static error_t rootis;					/* what the check of the root directory says */
static error_t RepairDir(struct direntry *de, void *parent)
{
	CHECK(!de && !parent && currentobject->anodenr == ANODE_ROOTDIR, "the root is checked");
	return rootis;
}
static bool c_ClearBlock(uint32 nr, uint32 bytes)
{
	CHECK(bytes == SIZEOF_RESBLOCK && nr > 101 && nr <= 100 + LASTRES, "block %u of the disk cleared, %u bytes", nr, bytes);
	if (nr - 100 == bad)
		return false;
	memset(&disk[nr - 100], 0, bytes);
	return true;
}
static error_t GetResBlock(cachedblock_t *b, uint16 type, uint32 seqnr, bool fix)
{
	uint32 nr = 0;

	CHECK(!fix, "a search for a block that is not there");
	if (type == IBLKID && !seqnr && !noindex)
		nr = 3;
	if (type == ABLKID && seqnr < INDEX_PER_BLOCK && !noindex)
		nr = disk[3].indexblock.index[seqnr];
	return nr ? getblock(b, nr) : e_not_found;
}
static struct anode *at(uint32 nr)
{
	uint32 b = nr >> 16 < INDEX_PER_BLOCK ? disk[3].indexblock.index[nr >> 16] : 0;

	return b && b != bad && (uint16)nr < ANODES_PER_BLOCK ? &disk[b].anodeblock.nodes[(uint16)nr] : NULL;
}
static bool GetAnode(canode_t *a, uint32 nr, bool fix)
{
	static int lookups;
	struct anode *n = at(nr);

	(void)fix;
	if (++lookups > 5000000)
	{
		printf("  FAIL: it does not end\n");
		exit(1);
	}
	if (!n)
		return false;
	a->clustersize = n->clustersize; a->blocknr = n->blocknr; a->next = n->next; a->nr = nr;
	return true;
}
static bool SaveAnode(canode_t *a, uint32 nr)
{
	struct anode *n = at(nr);

	if (a->next && a->next != n->next)
		named(disk[3].indexblock.index[a->next >> 16]);
	named(a->blocknr);
	n->clustersize = a->clustersize; n->blocknr = a->blocknr; n->next = a->next;
	unwritten[disk[3].indexblock.index[nr >> 16]] = true;
	return true;
}
/* the type of the entry of directory [dir] for this anode */
static int SearchInDir(uint32 dir, uint32 target)
{
	struct direntry *de;

	for (; dir && at(dir); dir = at(dir)->next)
		for (de = (struct direntry *)disk[at(dir)->blocknr].dirblock.entries; de->next; de = NEXTENTRY(de))
			if (de->anode == target)
				return de->type;
	return 0;
}

static uint32 AnodeBlock(uint32 nr) { return disk[3].indexblock.index[nr >> 16]; }
static uint32 AnodeDate(uint32 nr) { return disk[disk[3].indexblock.index[nr >> 16]].anodeblock.datestamp; }

static bool aborting;
static struct { bool done; uint32 multi, indexed, toolarge, errors; } ixstats;
#include "gen/bg_InitBitmap.c"
#include "gen/bg_KillBitmap.c"
#include "gen/bg_ItemUsed.c"
#include "gen/bg_IsItemUsed.c"
#include "gen/IsAnodeUsed.c"
#include "gen/AnodeUsed.c"
#include "gen/ResBlockUsed.c"
#include "gen/ResBitFree.c"
#include "gen/WasFree.c"
#include "gen/OfToday.c"
#include "gen/AnodeBlockMissing.c"
#include "gen/NewResBlock.c"
#include "gen/NewAnodeBlock.c"
#include "gen/EmptyAnode.c"
#include "gen/Upper.c"
#include "gen/SameName.c"
#include "gen/FoundBlock.c"
#include "gen/NamedEntry.c"
#include "gen/NameTaken.c"
#include "gen/AddDirBlock.c"
#include "gen/MainBlockUsed.c"
#include "gen/Main32Used.c"
#include "gen/AddExtraFields.c"
#include "gen/FindTwice.c"
#include "gen/ClaimWaits.c"
#include "gen/NextOrphan.c"
#include "gen/Nameless.c"
#include "gen/Behind.c"
#include "gen/KeepNameless.c"
#include "gen/InLost.c"
#include "gen/NewDirBlock.c"
#include "gen/AddEntry.c"
#define sprintf(...) (sprintf(__VA_ARGS__), 77)	/* what that of amiga.lib leaves in D0 is no length */
#include "gen/NewEntry.c"
#undef sprintf
#include "gen/RecoveredDir.c"
#include "gen/NameIt.c"
#include "gen/Recover.c"
#include "gen/pushdirstack.c"
#include "gen/popdirstack.c"
#include "gen/RepairDirTree.c"

static void set(uint32 nr, ULONG size, ULONG block, ULONG next) { struct anode *n = at(nr); n->clustersize = size; n->blocknr = block; n->next = next; }
static void anodeblock(uint32 nr, uint32 seqnr) { disk[nr].id = ABLKID; disk[nr].anodeblock.seqnr = seqnr; disk[3].indexblock.index[seqnr] = nr; }

/* These blocks were in use when the volume was written last, up to a 0, and so were 2 to 5. The pass has found the blocks 2 to 4 */
static void fresh(int nr, ...)
{
	static union { bitmapblock_t b; ULONG space[8]; } map;
	static bitmapblock_t bm = { .datestamp = 20 };
	va_list list;

	memset(disk, 0, sizeof(disk));
	UpdateCache();
	early = errors = fixes = bad = noindex = redosyntax = 0;
	said[0] = 0;
	memset(wasfree, 0, sizeof(wasfree));
	bg_KillBitmap(&ss.owned);
	root.firstreserved = 2; root.lastreserved = LASTRES; root.datestamp = 20;
	disk[3].id = IBLKID;
	anodeblock(4, 0);
	bg_KillBitmap(&volume.resbitmap); bg_KillBitmap(&volume.mainbitmap); bg_KillBitmap(&volume.anodebitmap);
	volume.resbitmap = bg_InitBitmap(2, LASTRES, 1);
	volume.mainbitmap = bg_InitBitmap(LASTRES + 1, volume.disksize - 1, 1);
	volume.anodebitmap = bg_InitBitmap(0, INDEX_PER_BLOCK * ANODES_PER_BLOCK - 1, 1);
	memset(&ss, 0, sizeof(ss));
	ResBlockUsed(2); ResBlockUsed(3); ResBlockUsed(4);
	memset(&map, 0xff, sizeof(map));
	map.b.bitmap[0] = 0x0fffffff;
	va_start(list, nr);
	for (; nr; nr = va_arg(list, int))
		map.b.bitmap[(nr - 2) / 32] &= ~(0x80000000U >> (nr - 2) % 32);
	va_end(list);
	ss.committed = &map.b;
	ss.nbits = LASTRES - 1;
	ss.bitmap.data = &bm;
	ss.empty = ANODE_USERFIRST;
}
/* all anodes of block [seqnr] are in use */
static void full(uint32 seqnr)
{
	int i;

	for (i = 0; i < ANODES_PER_BLOCK; i++)
		set(seqnr << 16 | i, 1, 500, 0), AnodeUsed(seqnr << 16 | i);
}

/* block [nr] is one of directory [dir] in [parent]; an entry more in it */
static void dirblock(uint32 nr, uint32 dir, uint32 parent) { disk[nr].id = DBLKID; disk[nr].dirblock.anodenr = dir; disk[nr].dirblock.parent = parent; }
static void entry(uint32 nr, int type, uint32 anode, const char *name)
{
	struct direntry *de = (struct direntry *)disk[nr].dirblock.entries;
	int size = ((sizeof(struct direntry) + strlen(name)) & ~1) + 2;

	for (; de->next; de = NEXTENTRY(de));
	memset(de, 0, size);
	de->type = type; de->anode = anode; de->nlength = strlen(name); de->next = size;
	memcpy(&de->startofname, name, de->nlength);
	/* what is behind the end of the entries can be anything */
	de = NEXTENTRY(de);
	memset(de, 0x55, disk[nr].b + SIZEOF_RESBLOCK - (uint8 *)de);
	de->next = 0;
}
/* the names in directory [dir], in blocks that are its own and in use */
static const char *list(uint32 dir)
{
	static char text[4][3000];
	static int n;
	char *t = text[n = (n + 1) & 3];
	struct direntry *de;
	int size;

	*t = 0;
	for (; dir && at(dir); dir = at(dir)->next)
	{
		dirblock_t *d = &disk[at(dir)->blocknr].dirblock;

		CHECK(d->id == DBLKID && at(dir)->clustersize == 1 && IsAnodeUsed(dir) && bg_IsItemUsed(volume.resbitmap, at(dir)->blocknr), "anode %x with block %u is one of the directory", dir, at(dir)->blocknr);
		for (de = (struct direntry *)d->entries; de->next; de = NEXTENTRY(de))
			sprintf(t + strlen(t), "%.*s,", de->nlength, &de->startofname);
		size = (uint8 *)de - (uint8 *)d;
		CHECK(size < SIZEOF_RESBLOCK, "block %u ends at %d", at(dir)->blocknr, size);
	}
	return t;
}
/* the entry with this name in directory [dir] */
static struct direntry *find(uint32 dir, const char *name)
{
	static struct direntry none;
	struct direntry *de;

	for (; dir && at(dir); dir = at(dir)->next)
		for (de = (struct direntry *)disk[at(dir)->blocknr].dirblock.entries; de->next; de = NEXTENTRY(de))
			if (de->nlength == strlen(name) && !memcmp(&de->startofname, name, de->nlength))
				return de;
	return &none;
}
/* The root directory has block 10, with the file "a", anode 6. Blocks 20 to 29 were in use when the volume was written last */
static void volume1(void)
{
	fresh(10, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 0);
	set(5, 1, 10, 0); AnodeUsed(5); ResBlockUsed(10);
	dirblock(10, 5, 0); entry(10, ST_FILE, 6, "a");
	set(6, 1, 500, 0); AnodeUsed(6); MainBlockUsed(500);
	ss.lastpass = 7;
	ss.owned = bg_InitBitmap(0, 9, 1);
}
static bool isused(uint32 anode) { return IsAnodeUsed(anode); }

static void names(void)
{
	uint32 dir;
	int i;

	/* Lost directories: 20 with 21 and the file 30 in it, 22 whose parent has no entry for it. The block of 23 was free, 24 names the block of another one, 25 one that cannot be read */
	volume1();
	set(20, 1, 20, 0); dirblock(20, 20, 5); entry(20, ST_USERDIR, 21, "in"); entry(20, ST_FILE, 30, "f");
	set(21, 1, 21, 0); dirblock(21, 21, 20); set(30, 2, 600, 0);
	set(22, 1, 22, 0); dirblock(22, 22, 5);
	set(23, 1, 40, 0); dirblock(40, 23, 5);
	set(24, 1, 21, 0); set(25, 1, 26, 0); bad = 26;
	CHECK(Recover() && redosyntax && ss.lastpass == 9 && ss.recoveries == 1 && !ss.owned && !errors && fixes == 2 && !early, "lost directories get a name: %d, up to pass %d, %d fixes, %d too early", ss.recoveries, ss.lastpass, fixes, early);
	dir = find(5, "Recovered")->anode;
	CHECK(!strcmp(list(5), "a,Recovered,") && !strcmp(list(dir), "Drawer 20,Drawer 22,"), "root %s Recovered %s", list(5), list(dir));
	CHECK(find(5, "Recovered")->type == ST_USERDIR && disk[at(dir)->blocknr].dirblock.parent == 5 && disk[at(dir)->blocknr].dirblock.anodenr == dir && disk[at(dir)->blocknr].dirblock.datestamp == 20 &&
		find(dir, "Drawer 20")->type == ST_USERDIR && find(dir, "Drawer 20")->anode == 20 && !find(dir, "Drawer 20")->fsize, "a directory in the root, with directories in it");
	CHECK(!strcmp(said, "Name lost, now Recovered/Drawer 22"), "it says: %s", said);

	/* 20 in 21 and 21 in 20: the first one */
	volume1();
	set(20, 1, 20, 0); dirblock(20, 20, 21); entry(20, ST_USERDIR, 21, "x");
	set(21, 1, 21, 0); dirblock(21, 21, 20); entry(21, ST_USERDIR, 20, "y");
	CHECK(Recover() && !strcmp(list(find(5, "Recovered")->anode), "Drawer 20,"), "two directories in each other: %s", list(find(5, "Recovered")->anode));

	/* 34, or 10022 in another block (0, 5), goes on with 6, that "a" has, a file of another size (CutFile). The next pass knows of that, and when "a" still has it this file ends there. So it does at once behind an anode that nobody has (its block was free, 2), when "a" has the size of its entry (3), and when the block of its anode is an older copy (4). That of the 6 can be one (5) */
	for (i = 0; i < 6; i++)
	{
		static struct twice known;
		uint32 nr = i % 5 ? 34 : 0x10022;

		if (i == 1)
			known = *ss.twice;		/* volume1 forgets it */

		volume1();
		anodeblock(28, 1); ResBlockUsed(28);
		disk[4].anodeblock.datestamp = 14; disk[28].anodeblock.datestamp = 15;
		set(nr, 1, 630, i == 2 ? 32 : 6); set(32, 1, 620, 0); wasfree[620] = true;
		if (i == 1)
			ss.twice = &known, ss.pass = 2;
		ss.longfiles = i != 3 ? &(struct longfile){ &(struct longfile){ NULL, 6 }, 45 } : NULL;
		if (i >= 4)
			disk[40] = disk[4], disk[3].indexblock.index[0] = 40;
		CHECK(Recover() && redosyntax && fixes == !!(i % 5) && (at(nr)->next == 6) == !(i % 5) && !errors, "a file that goes on with what another one has (%d): %d fixes, next %x", i, fixes, at(nr)->next);
		CHECK(i % 5 ? !strcmp(list(find(5, "Recovered")->anode), "File 34,") : ss.twice && ss.twice->anodenr == 6 && ss.twice->datestamp == 15 && !strcmp(list(5), "a,"), "the root has %s", list(5));
	}

	/* Files: 30 goes on with 31. A block of 32 was free, 33 has the block of "a", 34 goes on with 6 of that, 35 is behind the end of the volume, 36 is empty, 37 and 38 are of a delete that was cut off,
	 * 39 ends behind the last block. A further block of a directory, 40, gets no name; what 32 and 40 go on with does. 43 is the end of 45
	 */
	volume1();
	set(30, 3, 600, 31); set(31, 2, 610, 0); set(32, 3, 620, 41); wasfree[622] = true; set(41, 1, 650, 0); set(42, 1, 651, 0); set(43, 1, 661, 0); set(45, 1, 660, 43); set(33, 3, 498, 0); set(34, 1, 630, 6); set(35, 1, 1000, 0); set(36, 0, ~0u, 0);
	set(37, 1, 640, 38); set(38, 1, 641, 0); ss.deleting = 37; set(39, 2, 999, 0); set(40, 1, 27, 42); dirblock(27, 41, 5);
	CHECK(Recover() && fixes == 5 && !errors && !early, "lost files get a name: %d", fixes);
	dir = find(5, "Recovered")->anode;
	CHECK(!strcmp(list(dir), "File 30,File 34,File 41,File 42,File 45,") && find(dir, "File 30")->type == ST_FILE && find(dir, "File 30")->fsize == 5 * 1024 && find(dir, "File 30")->anode == 30 && find(dir, "File 34")->fsize == 1024, "files %s", list(dir));
	CHECK(at(30)->next == 31 && !at(34)->next && at(6)->blocknr == 500 && isused(31) && isused(34) && !isused(32) && !isused(33) && !isused(37) && !isused(38) && !isused(40) && bg_IsItemUsed(volume.mainbitmap, 611), "a chain ends before what is not its own");

	/* 37 and 38 again, but only the end of the file was to go */
	volume1();
	set(37, 1, 640, 38); set(38, 1, 641, 0); ss.deleting = 37; ss.shorter = true;
	CHECK(Recover() && fixes == 1 && !errors, "a file that was getting shorter gets a name: %d", fixes);
	dir = find(5, "Recovered")->anode;
	CHECK(!strcmp(list(dir), "File 37,") && find(dir, "File 37")->fsize == 2 * 1024 && isused(38), "it has all that is left of it: %s", list(dir));

	/* nothing to give a name to, also after ten passes: no directory is made */
	for (i = 0; i < 2; i++)
	{
		volume1();
		set(32, 3, 620, 0); wasfree[620] = true; set(40, 1, 27, 0); dirblock(27, 41, 5);
		if (i)
			ss.recoveries = 10;
		else
			set(37, 1, 640, 0), ss.deleting = 37;
		CHECK(!Recover() && !redosyntax && !fixes && !errors && ss.owned && !strcmp(list(5), "a,") && !isused(40), "nothing without a name (%d): the root has %s", i, list(5));
	}

	/* a block of a file was free, in a bitmap newer than its anode (0), as old (1), or older (2): then that knows nothing of the file */
	for (i = 0; i < 3; i++)
	{
		volume1();
		disk[4].anodeblock.datestamp = 19 + i;
		set(30, 2, 600, 0); wasfree[601] = true;
		CHECK(Recover() == (i == 2) && fixes == (i == 2) && isused(30) == (i == 2), "a block that was free in a bitmap of 20, the anode of %u: %d got a name", disk[4].anodeblock.datestamp, fixes);
	}

	/* a file "Recovered"; the directory "recovered 2" is there, with a file 30 and 31 */
	volume1();
	entry(10, ST_FILE, 6, "Recovered"); entry(10, ST_USERDIR, 50, "recovered 2");
	set(50, 1, 28, 0); AnodeUsed(50); ResBlockUsed(28); dirblock(28, 50, 5); entry(28, ST_FILE, 6, "File 30"); entry(28, ST_FILE, 6, "file 31");
	set(30, 1, 600, 0);
	CHECK(Recover() && !strcmp(list(50), "File 30,file 31,File 32,") && find(50, "File 32")->anode == 30 && !strcmp(said, "Name lost, now Recovered 2/File 32"), "names that are taken: %s (%s)", list(50), said);

	/* files in more than one block, and no room in the block of the root */
	volume1();
	for (i = 0; i < 32; i++)
		entry(10, ST_FILE, 6, "12345678");
	for (i = 7; i < 77; i++)
		set(i, 1, 600 + i, 0);
	CHECK(Recover() && fixes == 70 && !errors && !early && at(5)->next, "70 files: %d have a name, the root has a further block %x, %d too early", fixes, at(5)->next, early);
	dir = find(5, "Recovered")->anode;
	for (i = 7; i < 77; i++)
	{
		char name[20];

		sprintf(name, "File %d", i);
		CHECK(find(dir, name)->anode == i && find(dir, name)->fsize == 1024, "%s is there", name);
	}
	CHECK(at(dir)->next && !at(at(dir)->next)->next, "in two blocks");

	/* No room for the directory, for its entry in the root, or too many passes: all stays in use. Room for some: the others wait for the next pass */
	for (i = 0; i < 4; i++)
	{
		int n;

		volume1();
		set(20, 1, 20, 0); dirblock(20, 20, 5); set(21, 1, 21, 0); dirblock(21, 41, 5);
		set(30, 2, 600, 0); set(32, 1, 620, 0); wasfree[620] = true;
		if (i == 1)
			for (n = 0; n < 32; n++)
				entry(10, ST_FILE, 6, "12345678");
		for (n = 6; n <= LASTRES && i != 2; n++)
			if (n != 10 && (n < 20 || n > 29 + (i == 1)))
				ResBlockUsed(n);
		if (i == 2)
			ss.recoveries = 10;
		if (i == 3)
		{
			/* its block has room for one more */
			entry(10, ST_USERDIR, 50, "Recovered");
			set(50, 1, 28, 0); AnodeUsed(50); ResBlockUsed(28); dirblock(28, 50, 5);
			for (n = 0; n < 32; n++)
				entry(28, ST_FILE, 6, "12345678");
			set(22, 1, 22, 0); dirblock(22, 22, 5);
			CHECK(Recover() && fixes == 1 && !errors && !isused(22) && !isused(30) && find(50, "Drawer 20")->anode == 20, "room for one of two: %d got a name", fixes);
			continue;
		}
		CHECK(!Recover() && !redosyntax && !fixes && errors == 1 && !strcmp(list(5) + strlen(list(5)) - 2, i == 1 ? "8," : "a,"), "no room (%d): %d errors, root %s", i, errors, list(5));
		CHECK(isused(20) && isused(21) && isused(30) && !isused(32) && bg_IsItemUsed(volume.resbitmap, 20) && bg_IsItemUsed(volume.resbitmap, 21) && bg_IsItemUsed(volume.mainbitmap, 601) && !bg_IsItemUsed(volume.mainbitmap, 620), "all stays in use (%d)", i);
		for (n = 7; n < 20; n++)
			CHECK(!isused(n) && !at(n)->clustersize, "and no anode is left behind (%d, %d)", i, n);
	}

	/* 5 GB in blocks of 1024 bytes */
	{
		ULONG space[MAX_ENTRYSIZE / 4 + 1];
		struct direntry *de = NewEntry(space, ST_FILE, 30, 0x500001, "File %lu", 30);
		UWORD *end = (UWORD *)((UBYTE *)de + de->next);

		CHECK(de->fsize == 0x40000400 && end[-2] == 1 && end[-1] && de->nlength == 7 && !(de->next & 1) && !*FILENOTE(de), "a file above 4 GB: size %x, above %u", de->fsize, end[-2]);
	}
}

/* The root directory has no block that can be read: REPAIR, the same a second time, CHECK, no room; a root that is whole */
static void lostroot(void)
{
	for (int i = 0; i < 5; i++)
	{
		reservedblock_t old;
		error_t r;
		int n;

		volume1();
		old = disk[10];
		rootis = i == 4 ? e_none : e_remove;
		ss.newroot = i == 1;
		mode = i == 2 ? check : repair;
		for (n = 6; n <= LASTRES && i == 3; n++)
			if (n != 10)
				ResBlockUsed(n);
		r = RepairDirTree();
		if (i)
			CHECK(r == rootis && at(5)->blocknr == 10 && !redosyntax && ss.lastpass == 7 && ss.newroot == (i == 1), "the root stays as it is (%d): error %d, block %u", i, r, at(5)->blocknr);
		else
			CHECK(r == e_none && at(5)->blocknr == 6 && at(5)->clustersize == 1 && !at(5)->next && disk[6].id == DBLKID && disk[6].dirblock.anodenr == 5 && !disk[6].dirblock.parent &&
				!((struct direntry *)disk[6].dirblock.entries)->next && redosyntax && ss.lastpass == 8 && ss.newroot && !early, "an empty root in another place: error %d, block %u", r, at(5)->blocknr);
		CHECK(!memcmp(&old, &disk[10], sizeof(old)) && !currentobject, "its old block is not touched (%d)", i);
	}
	mode = repair;
}

int main(void)
{
	uint32 nr;
	int i;

	names();
	lostroot();

	/* an empty anode: 7 is somebody's though it is empty, and 8 was given back with something in it */
	fresh(0);
	set(6, 1, 500, 0); AnodeUsed(6); AnodeUsed(7); set(8, 0, 0, 9);
	nr = EmptyAnode();
	CHECK(nr == 9 && !disk[3].indexblock.index[1], "the first empty anode: %x", nr);

	/* all of block 0 in use: block 1 is made, in the first place that was free: 6 and 7 are of today, 8 is in use by now, 9 has a bad sector that stays */
	fresh(6, 7, 0);
	full(0); ResBlockUsed(8); bad = 9; disk[10].id = DBLKID; disk[10].b[1000] = 1;
	nr = EmptyAnode();
	CHECK(nr == 0x10000 && disk[3].indexblock.index[1] == 10 && !disk[3].indexblock.index[2], "all anodes in use: anode %x in a new block %u", nr, disk[3].indexblock.index[1]);
	CHECK(disk[10].id == ABLKID && disk[10].anodeblock.seqnr == 1 && disk[10].anodeblock.datestamp == 20 && !disk[10].b[1000] && !at(0x10000)->blocknr && bg_IsItemUsed(volume.resbitmap, 10), "it is an empty block of anodes, in use");
	CHECK(!early && !errors, "on the disk before the index names it (%d)", early);
	nr = EmptyAnode();
	AnodeUsed(nr);
	CHECK(nr == 0x10000 && (nr = EmptyAnode()) == 0x10001 && !disk[3].indexblock.index[2], "the next ones come from the same block (%x)", nr);

	/* block 1 cannot be read: it is there all the same, and 2 is made. Without room, or without an index block, nothing changes */
	fresh(6, 7, 0);
	full(0); anodeblock(6, 1); bad = 6;
	nr = EmptyAnode();
	CHECK(nr == 0x20000 && disk[3].indexblock.index[1] == 6 && disk[3].indexblock.index[2] == 8, "a block of anodes that cannot be read stays: anode %x, block %u", nr, disk[3].indexblock.index[1]);
	for (i = 0; i < 2; i++)
	{
		fresh(0);
		full(0);
		if (i)
			noindex = true;
		else
			for (nr = 5; nr <= LASTRES; nr++)
				ResBlockUsed(nr);
		nr = EmptyAnode();
		CHECK(!nr && !disk[3].indexblock.index[1] && (!i || !bg_IsItemUsed(volume.resbitmap, 5)), "no %s: anode %x", i ? "index block" : "room", nr);
	}

	/* what was in use is not known: 5 has a block of a directory, 6 one of .DELDIR, 7 nothing */
	fresh(0);
	full(0); ss.nbits = 0;
	disk[5].id = DBLKID; disk[6].id = DELDIRID;
	nr = EmptyAnode();
	CHECK(nr == 0x10000 && disk[3].indexblock.index[1] == 7 && disk[5].id == DBLKID && disk[6].id == DELDIRID, "no reserved bitmap: no block of a directory is taken (%u)", disk[3].indexblock.index[1]);

	/* four files anywhere in or beside a volume of up to 380 blocks, also right in front of block 2^32: blocks marked 32 at once (RepairFile) or one by one give the same bitmap, error and place of it */
	{
		uint32 other = 0, quick = 0, count, start, from, size, done[2], k, r;
		bitmap_t *map[2];
		error_t e[2];

		doubles = true;
		for (i = 1; i <= 3000; i++)
		{
			r = i * 2654435761u;
			count = 1 + (r >> 9) % 380;
			start = i % 3 ? 1000 : 0u - 400;
			map[0] = bg_InitBitmap(start, start + count - 1, 1); map[1] = bg_InitBitmap(start, start + count - 1, 1);
			for (k = 0; k < 4; k++)
			{
				r = r * 1103515245 + 12345;
				from = start + (r >> 30 ? (r >> 8) % (count / 32 + 2) * 32 : (r >> 8) % (count + 10) - 5);
				size = (r >> 17) % 200;
				volume.mainbitmap = map[0];
				for (e[0] = e_none, done[0] = 0; !e[0] && done[0] < size; done[0]++)
					e[0] = MainBlockUsed(from + done[0]);
				volume.mainbitmap = map[1];
				for (e[1] = e_none, done[1] = 0; !e[1] && done[1] < size; done[1]++)
					if (size - done[1] >= 32 && Main32Used(from + done[1]))
					{
						done[1] += 31;
						quick++;
					}
					else
						e[1] = MainBlockUsed(from + done[1]);
				other += e[0] != e[1] || done[0] != done[1] || memcmp(map[0]->map, map[1]->map, map[0]->lwsize * 4);
			}
			bg_KillBitmap(&map[0]); bg_KillBitmap(&map[1]);
		}
		doubles = false;
		CHECK(!other && quick > 3000, "32 blocks at once: %u of 12000 files marked in another way, %u times at once", other, quick);

		volume.mainbitmap = bg_InitBitmap(1000, 1099, 1);
		ss.stage = anodebitmap;
		CHECK(!Main32Used(1000) && volume.mainbitmap->map[0] == ~0u, "a bitmap that is not made in this stage: left alone");
		ss.stage = syntax;
		CHECK(Main32Used(1000) && !volume.mainbitmap->map[0] && !Main32Used(1000), "taken once");
		bg_KillBitmap(&volume.mainbitmap);
		CHECK(!Main32Used(1000), "no bitmap");
	}

	if (fails) { printf("pfsdoctor_recover_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: what lost its name gets one in Recovered; a new block of anodes when all are in use\n");
	return 0;
}
