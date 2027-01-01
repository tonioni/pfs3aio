/* LIVE @src pfsdoctor/standardscan.c @func DeleteAnode @func LostDir @func InTree @func DirSeen @func RepairDir @func ChainLoopEnd @func RepairLinkChain @func GetObjectName
 *
 * A corrupt anode number can lead a chain into another file's anodes; a
 * repair must not change those. A directory chain running into a file's
 * anodes drops them from the directory and leaves their cluster sizes alone
 * (set to 1, the file would be removed for its size); the
 * directory's own anode is still fixed. One that goes on with a number that no
 * anode has ends there, the directory stays. When an older entry names a head anode
 * that is a file's by now the entry goes and the anodes stay: with each next anode
 * copied over the head the file would lose its blocks. A hard link chain whose head or a
 * later anode is neither in the object's directory nor named by a link
 * entry is cut before it, the anode unchanged (else the directory would be
 * written into its cluster size). A link anode a link entry names gets a wrong
 * object directory fixed, and a dangling one is taken out, the links behind it
 * keep their anode numbers: their entries name them. The chain ends before a number
 * that no anode has: with it nothing could delete the file.
 * The path of an object in a message stays inside its buffer.
 * An entry naming a directory above it goes before any block of that
 * directory is read (removing its blocks would lose that directory, fixing
 * their parent field would send the check round the loop for ever). It gets
 * the directory it lost instead when exactly one block of the reserved area
 * can be that: a directory block with the entry's directory as parent, the
 * first block of its anode, an anode no entry there names, no object checked
 * before has and no directory above is. The same goes for an entry without an
 * anode, a directory that nobody could open, and for one naming the
 * directory of another entry: one before it, or one that comes yet, when the
 * block names the directory that entry is in and entries lead from there to the
 * root: an old parent that was deleted has no say. Both would lose their files.
 * Nor has an older version of the directory or of a parent, a block that was free
 * when the volume was written last: the anodes name those after a block of anodes
 * got its older copy, and a directory moved since would go with all in it.
 * When the other entry is one before it in the same directory, one of them can be
 * from an older block: with the same name, or without a lost directory, the entry
 * waits for the next pass, once (NewerWaits). So does it when the other entry is in
 * a directory that got an older copy: the directory can have been moved since, and
 * this be the entry of today. What the block names as its parent tells nothing then.
 * An entry that goes leaves its hard links alone, they are those of the other.
 * A hard link chain that loops back is cut behind its last link. As long as a
 * directory can come back with the entry of a link nothing is taken out of a chain.
 * When the only block of the root directory is lost, REPAIR ends with an error
 * and changes nothing.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_remove, e_empty, e_anode_error };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define ST_FILE (-3)					/* dos/dosextens.h */
#define ST_LINKFILE (-4)
#define ST_LINKDIR 4
#define ROOTBLOCK 2					/* doctor.h */
#define SIZEOF_RESBLOCK 1024
#define pfscalloc calloc
#define pfsfree free
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
typedef struct { uint32 blocknr; enum mode mode; dirblock_t *data; } c_dirblock_t, cachedblock_t;

static enum mode mode = repair;
static struct { bool verbose; enum { syntax, mainbitmap } stage; void *twice; } ss;
typedef int bitmap_t;
static struct { int numdirs; } stats;
static bool aborting;
struct dirstack { struct dirstack *parent; char name[8]; uint32 anodenr; char *objecttype; };
static struct dirstack *currentobject;
static void status(int l, char *t, uint32 n) { (void)l; (void)t; (void)n; }
static void showmsg(char *t, ...) { (void)t; }
/* the reserved area: blocks 2 to 9, block 3 cannot be read */
static dirblock_t res[8];
static rootblock_t root;
static rootblock_t *rbl = &root;
static int resreads, writes;
static uint32 abortat;					/* CTRL-C comes with the read of this block */
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	resreads++;
	if (nr == abortat)
		aborting = true;
	if (nr < ROOTBLOCK || nr == 3 || nr >= ROOTBLOCK + 8)
		return e_anode_error;
	*b->data = res[nr - ROOTBLOCK];
	return e_none;
}
static error_t writeblock(cachedblock_t *b) { (void)b; writes++; return e_none; }
static struct {
	void (*status)(int, char *, uint32); void (*showmsg)(char *, ...);
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); uint32 rescluster; bitmap_t *resbitmap;
} volume = { status, showmsg, getblock, writeblock, 1, NULL };
static uint32 usedblock;				/* of a directory checked before */
static BOOL bg_IsItemUsed(bitmap_t *bm, uint32 nr) { (void)bm; return nr == usedblock; }

static canode_t anodes[64];
static uint32 ownblock, linkdir, linknr, linktype, setlink, morelinks;
static int sets, blocks;
static struct extrafields ext;
static bool GetAnode(canode_t *a, uint32 nr, bool fix) { (void)fix; if (!nr || nr >= 64) return false; *a = anodes[nr]; a->nr = nr; return true; }
static bool SaveAnode(canode_t *a, uint32 nr) { anodes[nr] = *a; return true; }
static uint32 MaxAnodeChain(void) { return 64; }
static error_t RepairDirBlock(uint32 b, uint32 a, uint32 p) { (void)a; (void)p; blocks++; return b == ownblock ? e_none : e_remove; }
static void enterblock(uint32 b) { (void)b; }
static void exitblock(void) { }
static void ResBlockUsed(uint32 b) { (void)b; }
static uint32 usedanode;				/* of an object checked before */
static bool lostblock;					/* directories without a block wait, the anode of one can be somebody else's */
static error_t AnodeUsed(uint32 n) { return lostblock && n == usedanode ? e_anode_error : e_none; }
static BOOL IsAnodeUsed(uint32 n) { return n == usedanode; }
static void KillReservedBitmap(void) { }
static struct lostdir { bool waits; } lostdir;
static struct lostdir *FindLostDir(uint32 a, uint32 p) { (void)a; (void)p; return &lostdir; }
static bool DirWaits(uint32 a, uint32 p) { (void)a; (void)p; return lostdir.waits = lostblock; }	/* pfsdoctor_lostdir_live.c */
static void DropTwins(uint32 dir) { (void)dir; }	/* pfsdoctor_lostdir_live.c */
static uint32 oldblock;					/* free when the volume was written last */
static bool WasFree(uint32 b) { return b == oldblock; }
static bool unsettled;					/* nothing is decided about links yet (pfsdoctor_entry_live.c) */
static bool LinksWait(void) { return unsettled; }
static bool found, taken, waits;			/* an entry before has the directory; the same name; this one has not waited yet */
static bool DirFound(uint32 dir, uint32 p) { return found && dir == 40 && p == 20; }
static bool moved, decided;				/* an entry in a directory with an older copy has it; that one or this one waited */
static bool FoundInOlder(uint32 dir) { return moved && dir == 40; }	/* pfsdoctor_lostdir_live.c */
static bool FindTwice(void *list, uint32 a) { return !list && decided && a == 40; }		/* pfsdoctor_entry_live.c */
static bool NameTaken(uint32 dir, struct direntry *de) { (void)de; return taken && dir == 20; }	/* pfsdoctor_lostdir_live.c */
static bool NewerWaits(uint32 a, c_dirblock_t *b) { return waits && a == 40 && b->data->anodenr == 20; }	/* pfsdoctor_entry_live.c */
static void addfileerror(char *t, ...) { (void)t; }
static void fixedfileerror(char *t, ...) { (void)t; }
static error_t GetExtraFields(struct extrafields *e, struct direntry *de) { (void)de; *e = ext; return e_none; }
static error_t SetExtraFields(struct extrafields *e, struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; setlink = e->link; sets++; return e_none; }
static uint32 inroot;				/* a directory the root has an entry for */
static int SearchInDir(uint32 dir, uint32 target) { return dir == ANODE_ROOTDIR && target && target == inroot ? 2 : dir != linkdir ? 0 : target == linknr ? linktype : target && target == morelinks ? ST_LINKFILE : 0; }
static int LinkType(canode_t *link, uint32 object, c_dirblock_t *b) { (void)object; (void)b; return SearchInDir(link->blocknr, link->nr); }	/* pfsdoctor_strays_live.c */
static error_t RepairLinkChain(struct direntry *de, c_dirblock_t *dirblk);

static error_t CheckIndex(uint32 dir) { (void)dir; return e_none; }		/* no indexed directories here */
static void RelinkIndex(uint32 dir) { (void)dir; }
#include "gen/DeleteAnode.c"
#include "gen/LostDir.c"
#include "gen/InTree.c"
#include "gen/DirSeen.c"
#include "gen/ChainLoopEnd.c"
static bool OfFile(canode_t *a) { (void)a; return false; }
static bool FilesAnode(canode_t *a) { return OfFile(a); }	/* pfsdoctor_lostdir_live.c */
#include "gen/RepairDir.c"
#include "gen/RepairLinkChain.c"

static struct { char name[1024], behind[8]; } path;
#define objectname path.name
#include "gen/GetObjectName.c"

static void set(uint32 nr, ULONG size, ULONG block, ULONG next) { anodes[nr].clustersize = size; anodes[nr].blocknr = block; anodes[nr].next = next; }

/* object in directory 20 with link chain 'head'; a link entry in directory 21 names anode 30 */
static void link(uint32 head, int type)
{
	static dirblock_t db;
	struct direntry de = { 0 };
	c_dirblock_t b = { 0, check, &db };

	db.anodenr = 20;
	ext.link = head;
	linkdir = 21; linknr = 30; linktype = type;
	sets = 0; setlink = ~0u;
	RepairLinkChain(&de, &b);
}

int main(void)
{
	root.lastreserved = 9;
	memset(anodes, 0, sizeof(anodes));
	set(5, 1, 100, 40); set(40, 6, 5000, 41); set(41, 3, 6000, 0);
	ownblock = 100;
	RepairDir(NULL, NULL);
	CHECK(anodes[40].clustersize == 6 && anodes[41].clustersize == 3 && anodes[40].blocknr == 5000 && !anodes[5].next,
		  "directory chain into a file: file anodes unchanged (%u, %u), dropped from the directory (next %u)",
		  anodes[40].clustersize, anodes[41].clustersize, anodes[5].next);
	set(5, 2, 100, 0);
	RepairDir(NULL, NULL);
	CHECK(anodes[5].clustersize == 1, "the directory's own anode with cluster size 2 is fixed (%u)", anodes[5].clustersize);

	/* the chain goes on with a number that no anode has: behind the first block, and behind the second; what is before it stays */
	for (int i = 0; i < 2; i++)
	{
		set(5, 1, 100, i ? 6 : 99); set(6, 1, 100, 99);
		mode = check;
		CHECK(RepairDir(NULL, NULL) == e_remove && anodes[i ? 6 : 5].next == 99, "directory chain into nothing (%d): CHECK changes nothing (next %u)", i, anodes[i ? 6 : 5].next);
		mode = repair;
		blocks = 0;
		CHECK(RepairDir(NULL, NULL) == e_none && blocks == i + 1 && !anodes[i ? 6 : 5].next && anodes[5].next == (i ? 6u : 0u), "directory chain into nothing (%d): it ends there (next %u, %u, blocks %d)",
			i, anodes[5].next, anodes[6].next, blocks);
	}
	set(5, 1, 100, 6); set(6, 1, 77, 7); set(7, 1, 100, 0);
	CHECK(RepairDir(NULL, NULL) == e_none && anodes[5].next == 7, "a lost block in the middle goes, the one behind it stays (next %u)", anodes[5].next);

	set(5, 1, 77, 0);
	CHECK(RepairDir(NULL, NULL) == e_remove && anodes[5].blocknr == 77, "root directory lost: an error, nothing changed (block %u)", anodes[5].blocknr);

	set(40, 6, 5000, 41);
	link(40, ST_LINKFILE);
	CHECK(anodes[40].clustersize == 6 && sets == 1 && !setlink, "link chain head in another file: cut, anode unchanged (%u)",
		  anodes[40].clustersize);
	set(30, 20, 21, 40);
	link(30, ST_LINKFILE);
	CHECK(anodes[40].clustersize == 6 && !anodes[30].next && !sets, "link chain into another file after a link: cut there (next %u, size %u)",
		  anodes[30].next, anodes[40].clustersize);
	set(30, 20, 21, 0);
	link(30, ST_LINKFILE);
	CHECK(anodes[30].clustersize == 20 && !sets, "healthy link chain left alone");
	set(30, 99, 21, 0);
	link(30, ST_LINKDIR);
	CHECK(anodes[30].clustersize == 20, "link anode a link entry names: object directory fixed (%u)", anodes[30].clustersize);
	set(30, 20, 21, 0);
	link(30, 0);
	CHECK(sets == 1 && !setlink && anodes[30].clustersize == 20, "dangling link anode: removed from the object as before");

	/* chain 29, 30, 31: the entry of 29 is gone, then those of 30 and 31, then all */
	set(29, 20, 21, 30); set(30, 20, 21, 31); set(31, 20, 21, 0);
	morelinks = 31;
	link(29, ST_LINKFILE);
	CHECK(sets == 1 && setlink == 30 && anodes[29].next == 30 && anodes[30].next == 31 && !anodes[31].next,
		  "first link gone: the object names the second (%u), the chain behind it stays (%u)", setlink, anodes[30].next);
	morelinks = 29;
	link(29, 0);
	CHECK(!anodes[29].next && !sets, "the two links behind the first gone: its chain ends (next %u, sets %d)", anodes[29].next, sets);
	morelinks = 0;
	set(29, 20, 21, 30); set(30, 20, 21, 31);
	link(29, 0);
	CHECK(!setlink && anodes[29].next == 30, "every link gone: none left (link %u, sets %d)", setlink, sets);

	/* a number that no anode has, at the head and behind a link; it stays as long as links wait */
	for (int i = 0; i < 4; i++)
	{
		unsettled = i & 1;
		set(30, 20, 21, 99);
		link(i & 2 ? 30 : 99, ST_LINKFILE);
		CHECK(anodes[30].next == (i == 2 ? 0u : 99u) && sets == !i && (i || !setlink), "link chain into nothing (%d): next %u, link %u", i, anodes[30].next, setlink);
	}

	/* as long as a directory can come back with their entries: the same chains, with the entries of 29, of 30 or of none, stay as they are; so does one that goes on
	 * in another file, and one of another object directory whose link is not there. A wrong object directory is still fixed
	 */
	unsettled = true;
	for (int i = 0; i < 3; i++)
	{
		set(29, 20, 21, 30); set(30, 20, 21, 31); set(31, 20, 21, 0);
		morelinks = i ? 0 : 29;
		link(29, i == 1 ? ST_LINKFILE : 0);
		CHECK(!sets && anodes[29].next == 30 && anodes[30].next == 31 && !anodes[31].next, "links that wait (%d): the chain stays (%u, %u, sets %d)", i, anodes[29].next, anodes[30].next, sets);
	}
	set(29, 20, 21, 40); set(40, 6, 5000, 41);
	link(29, 0);
	CHECK(!sets && anodes[29].next == 40 && anodes[40].clustersize == 6, "also into another file (next %u, size %u)", anodes[29].next, anodes[40].clustersize);
	set(29, 20, 21, 30); set(30, 99, 21, 0); morelinks = 0;
	link(29, ST_LINKFILE);
	CHECK(!sets && anodes[29].next == 30 && anodes[30].clustersize == 20, "the object directory behind one that waits is fixed (%u)", anodes[30].clustersize);
	set(30, 99, 21, 0);
	link(30, 0);
	CHECK(!sets && anodes[30].clustersize == 99, "of one without a link it stays (%u, sets %d)", anodes[30].clustersize, sets);
	unsettled = false;
	set(30, 20, 21, 31);

	/* 29 -> 30 -> 29 */
	set(29, 20, 21, 30); set(30, 20, 21, 29);
	morelinks = 29;
	mode = check;
	link(29, ST_LINKFILE);
	CHECK(anodes[30].next == 29 && !sets, "looping link chain in check mode: left alone (next %u)", anodes[30].next);
	mode = repair;
	link(29, ST_LINKFILE);
	CHECK(anodes[29].next == 30 && !anodes[30].next && !sets, "looping link chain: cut behind its last link (%u, %u)", anodes[29].next, anodes[30].next);
	morelinks = 0;

	{
		static struct dirstack deep[200];
		int i;

		for (i = 0; i < 200; i++)
		{
			strcpy(deep[i].name, "sevenxx");
			deep[i].parent = i ? &deep[i - 1] : NULL;
		}
		memset(path.behind, 0x55, sizeof(path.behind));
		currentobject = &deep[199];
		GetObjectName();
		CHECK(path.behind[0] == 0x55 && strlen(path.name) > 1000 && strlen(path.name) < 1024, "path of 200 directories: cut to its buffer (%u)", (unsigned)strlen(path.name));
		currentobject = &deep[2];
		GetObjectName();
		CHECK(!strcmp(path.name, "sevenxxsevenxx/sevenxx"), "path of three (%s)", path.name);
		currentobject = NULL;
	}

	{
		/* entry 'c' in directory 20 (/e), whose parent is the root (5) */
		struct dirstack root = { NULL, "/", 5, NULL }, e = { &root, "e", 20, NULL }, c = { &e, "c", 5, NULL };
		static dirblock_t db;
		c_dirblock_t p = { 0, check, &db };
		struct direntry de = { 0 };
		error_t r;

		db.anodenr = 20;
		ext.link = 0;
		currentobject = &c;
		de.anode = c.anodenr = 5;
		blocks = 0;
		r = RepairDir(&de, &p);
		CHECK(r == e_remove && !blocks, "entry naming the root: removed, no block read (error %d, blocks %d)", r, blocks);
		de.anode = c.anodenr = 20;
		blocks = 0;
		r = RepairDir(&de, &p);
		CHECK(r == e_remove && !blocks, "entry naming its own directory: removed, no block read (error %d, blocks %d)", r, blocks);
		set(6, 1, 100, 0);
		de.anode = c.anodenr = 6;
		blocks = 0;
		r = RepairDir(&de, &p);
		CHECK(r == e_none && blocks == 1, "entry naming a new directory: checked (error %d, blocks %d)", r, blocks);
		de.anode = c.anodenr = 99;
		blocks = 0;
		r = RepairDir(&de, &p);
		CHECK(r == e_remove && !blocks, "entry naming no anode: removed (error %d, blocks %d)", r, blocks);
		/* an older entry: a file has the anodes of the directory by now. Then a directory of today, whose first anode is damaged */
		set(6, 6, 5000, 7); set(7, 3, 6000, 8); set(8, 1, 7000, 0);
		de.anode = c.anodenr = 6;
		r = RepairDir(&de, &p);
		CHECK(r == e_remove && anodes[6].blocknr == 5000 && anodes[6].next == 7 && anodes[7].blocknr == 6000 && anodes[7].next == 8 && anodes[7].clustersize == 3,
			"entry naming the anodes of a file: removed, the file keeps them (error %d, blocks %u, %u)", r, anodes[6].blocknr, anodes[7].blocknr);
		set(7, 1, 9, 0);
		ownblock = 9;
		r = RepairDir(&de, &p);
		CHECK(r == e_none && anodes[6].blocknr == 9 && !anodes[6].next, "a directory without its first block: it keeps the second (error %d, block %u)", r, anodes[6].blocknr);
		ownblock = 100;
		/* a directory that lost its block, somebody has its anode: the entry waits for the next pass, once */
		set(40, 6, 5000, 0);
		de.anode = c.anodenr = usedanode = 40;
		for (int i = 0; i < 4; i++)
		{
			lostblock = i;
			waits = i == 1;
			mode = i == 3 ? check : repair;
			r = RepairDir(&de, &p);
			CHECK(r == (i & 1 ? e_none : e_remove) && anodes[40].blocknr == 5000 && lostdir.waits == (i == 1), "a directory whose anode somebody has (%d): error %d, waits %d", i, r, lostdir.waits);
		}
		lostblock = false; mode = repair; usedanode = 0;

		/* the directory the entry lost: anode 30 with block 6, its parent directory 20 */
#define LOOPS() (de.anode = c.anodenr = 5, blocks = writes = resreads = 0, r = RepairDir(&de, &p))
#define FOUND (r == e_none && de.anode == 30 && c.anodenr == 30 && blocks == 1 && writes == 1)
#define NONE (r == e_remove && de.anode == 5 && !blocks && !writes)
		linkdir = 21; ownblock = 6;
		res[4].id = DBLKID; res[4].parent = 20; res[4].anodenr = 30;
		set(30, 1, 6, 0);
		LOOPS();
		CHECK(FOUND && resreads == 8, "one lost directory: the entry gets it, it is checked (error %d, anode %u, reads %d)", r, de.anode, resreads);
		de.anode = c.anodenr = blocks = writes = 0; r = RepairDir(&de, &p);
		CHECK(FOUND, "an entry without an anode gets it too (error %d, anode %u)", r, de.anode);
		res[4].id = 0; de.anode = c.anodenr = 0; r = RepairDir(&de, &p); res[4].id = DBLKID;
		CHECK(r == e_remove, "without a lost directory it goes (error %d)", r);
		res[2] = res[4];
		LOOPS();
		CHECK(FOUND, "an older copy of its block does not count (error %d)", r);
		res[2].anodenr = 31; set(31, 1, 4, 0);
		LOOPS();
		CHECK(NONE, "two lost directories: nothing tells which, the entry goes (error %d, anode %u)", r, de.anode);
		res[2].parent = 21;
		LOOPS();
		CHECK(FOUND, "a directory with another parent does not count (error %d)", r);
		res[2].parent = 20; res[2].id = ABLKID;
		LOOPS();
		CHECK(FOUND, "a block that is no directory block does not count (error %d)", r);
		memset(&res[2], 0, sizeof(res[2]));
		linkdir = 20; linknr = 30; linktype = 2;
		LOOPS();
		CHECK(NONE, "a directory an entry names is not lost (error %d)", r);
		linkdir = 21; usedanode = 30;
		LOOPS();
		CHECK(NONE, "nor is one of an object checked before (error %d)", r);
		usedanode = 0; res[4].anodenr = 20; set(20, 1, 6, 0);
		LOOPS();
		CHECK(NONE, "nor a directory above the entry (error %d, blocks %d)", r, blocks);
		res[4].anodenr = 30;

		/* block 3 cannot be read: what the read before it left is not block 3 */
		res[0] = res[4]; memset(&res[4], 0, sizeof(res[4])); set(30, 1, 3, 0);
		LOOPS();
		CHECK(NONE, "a block that cannot be read is skipped (error %d)", r);
		memset(&res[0], 0, sizeof(res[0]));

		res[7].id = DBLKID; res[7].parent = 20; res[7].anodenr = 30; set(30, 1, 9, 0); ownblock = 9;
		LOOPS();
		CHECK(FOUND, "the last reserved block is searched too (error %d)", r);
		memset(&res[7], 0, sizeof(res[7]));

		/* clusters of four blocks: the reserved blocks are 2 and 6 */
		res[4].id = DBLKID; res[4].parent = 20; res[4].anodenr = 30; set(30, 1, 6, 0); ownblock = 6;
		volume.rescluster = 4;
		LOOPS();
		CHECK(FOUND && resreads == 2, "the search steps by reserved blocks, from the rootblock (error %d, reads %d)", r, resreads);
		volume.rescluster = 1;

		/* the entry names directory 40 (block 7) that an entry before it named */
#define NAMES40() (de.anode = c.anodenr = 40, blocks = writes = 0, r = RepairDir(&de, &p))
		res[5].id = DBLKID; res[5].parent = 20; res[5].anodenr = 40; set(40, 1, 7, 0);
		linkdir = 20; linknr = 40; linktype = 2; usedanode = 40; usedblock = 7;
		NAMES40();
		CHECK(FOUND, "the directory of an entry before: the entry gets its lost one (error %d, anode %u)", r, de.anode);
		/* that entry is in the same directory */
		found = waits = true;
		for (int i = 0; i < 2; i++)
		{
			moved = i;
			NAMES40();
			CHECK(FOUND, "of the same directory, with another name: the same (%d: error %d, anode %u)", i, r, de.anode);
		}
		/* or in another one, that got an older copy */
		found = false;
		NAMES40();
		CHECK(r == e_none && de.anode == 40 && !blocks && !writes, "in the older copy of another directory: this waits (error %d, anode %u, blocks %d)", r, de.anode, blocks);
		waits = false;
		NAMES40();
		CHECK(FOUND, "once (error %d, anode %u)", r, de.anode);
		moved = false;
		found = waits = true;
		taken = true;
		NAMES40();
		CHECK(r == e_none && de.anode == 40 && !blocks && !writes, "with the same name: one of them is an older one, this waits (error %d, anode %u, blocks %d)", r, de.anode, blocks);
		waits = false;
		NAMES40();
		CHECK(FOUND, "it waits once (error %d, anode %u)", r, de.anode);
		found = taken = false;
		/* directory 40 is in 21, 21 (block 8) in the root (block 2) */
		res[5].parent = 21; linkdir = 21; usedanode = usedblock = 0;
		res[0].id = DBLKID; res[0].anodenr = 5; set(5, 1, 2, 0);
		res[6].id = DBLKID; res[6].parent = 5; res[6].anodenr = 21; set(21, 1, 8, 0); inroot = 21;
		NAMES40();
		CHECK(FOUND, "the directory of an entry that comes yet: the entry gets its lost one (error %d, anode %u)", r, de.anode);
		/* one of the two waited in the pass before: the older one goes, whatever the block says; but the first to come has it */
		decided = true;
		ownblock = 7;
		NAMES40();
		CHECK(r == e_none && blocks == 1 && de.anode == 40, "the dates decide: checked (error %d, anode %u)", r, de.anode);
		usedblock = 7; ownblock = 6;
		NAMES40();
		CHECK(FOUND, "of two with the same date the first one has it (error %d, anode %u)", r, de.anode);
		decided = false; usedblock = 0;
		for (oldblock = 7; oldblock <= 8; oldblock++)
		{
			ownblock = 7;
			NAMES40();
			CHECK(r == e_none && blocks == 1 && de.anode == 40, "an older version of %s tells nothing: checked (error %d, anode %u)",
				oldblock == 7 ? "the directory" : "the parent it names", r, de.anode);
		}
		oldblock = 0; ownblock = 6;
		res[4].id = 0;
		set(50, 21, 22, 0); ext.link = 50;
		NAMES40();
		CHECK(r == e_remove && !blocks && anodes[50].clustersize == 21 && !sets,
			  "without a lost one the entry goes, the links of the other keep their directory (error %d, %u)", r, anodes[50].clustersize);
		ext.link = 0; inroot = 0; ownblock = 7;
		NAMES40();
		CHECK(r == e_none && blocks == 1 && de.anode == 40, "the parent the block names was deleted: this entry is the only way, checked (error %d, blocks %d)", r, blocks);
		memset(&res[0], 0, sizeof(res[0])); memset(&res[6], 0, sizeof(res[6])); memset(&anodes[21], 0, sizeof(anodes[21])); memset(&anodes[50], 0, sizeof(anodes[50]));
		res[4].id = DBLKID; linkdir = 21; linknr = 0;
		NAMES40();
		CHECK(r == e_none && blocks == 1 && de.anode == 40, "the parent the block names has no entry for it: checked (error %d, blocks %d)", r, blocks);
		res[5].parent = 20; linkdir = 20; linknr = 40;
		NAMES40();
		CHECK(r == e_none && blocks == 1 && de.anode == 40, "its own directory, named by this entry: checked (error %d, blocks %d)", r, blocks);
		usedanode = 40; usedblock = 7;
		res[4].id = 0;
		NAMES40();
		CHECK(r == e_remove && !blocks && !writes, "no lost directory: the entry goes, no block of the other read (error %d, blocks %d)", r, blocks);
		waits = true;
		NAMES40();
		CHECK(r == e_remove && !blocks, "nor does it wait when the other entry is in another directory (error %d, blocks %d)", r, blocks);
		found = true;
		NAMES40();
		CHECK(r == e_none && !blocks && !writes, "one before it in the same directory has it, no lost directory: it waits (error %d, blocks %d)", r, blocks);
		mode = check;
		NAMES40();
		CHECK(r == e_remove && !blocks && !writes, "CHECK does not wait (error %d, blocks %d)", r, blocks);
		mode = repair;
		ss.stage = mainbitmap; ownblock = 7;
		NAMES40();
		CHECK(r == e_none && blocks == 1, "in a later pass every directory is in use: checked (error %d, blocks %d)", r, blocks);
		found = waits = false;
		ss.stage = syntax; res[5].anodenr = 41;
		NAMES40();
		CHECK(r == e_remove && !blocks, "a block in use that is not the directory's: it goes without a look (error %d, blocks %d)", r, blocks);
		memset(&res[5], 0, sizeof(res[5])); res[4].id = DBLKID; linkdir = 21; usedanode = usedblock = 0;

		abortat = 8;
		LOOPS();
		CHECK(r == e_none && de.anode == 5 && !blocks && !writes && resreads == 7,
			  "CTRL-C in the search: it ends, the entry stays as it is (error %d, anode %u, reads %d)", r, de.anode, resreads);
		abortat = 0; aborting = false;
		currentobject = NULL;
	}

	if (fails) { printf("pfsdoctor_foreign_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor leaves the anodes of another file alone\n");
	return 0;
}
