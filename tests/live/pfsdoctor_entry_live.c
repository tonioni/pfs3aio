/* LIVE @src pfsdoctor/standardscan.c @func FileBlocks @func FileSizeCheck @func CheckAnode @func RepairEntryType @func SoundChain @func HadAll @func OldChain @func FileWaits @func CutFile @func CutLongFiles @func SetBlocks @func CutChain @func ChainLoopEnd @func FindTwice @func ClaimWaits @func NewerWaits @func ClaimDate @func OthersBlock @func IsOlder @func RepairFile @func LinksWait @func TakesObject @func RepairHardLink
 *
 * Removing an entry with the wrong type or a file with a damaged anode chain
 * would lose a directory with all below it. The type follows what the anode
 * holds: a block of the reserved area that is a directory block of that
 * anode makes a directory, blocks of the data area make a file; hard links
 * and entries that agree with their anode are left alone. But the anode can be an
 * older one, of what had its number before: a directory has no size and stays one,
 * and an entry with a size is a file. A file whose chain
 * is not what its size says keeps its sound part and gets the size of it:
 * the chain is cut before an anode that is empty, outside the data area, in
 * use by an object checked before, or the head of another entry of the same
 * directory, and no anode behind the cut is changed. One anode with an
 * impossible size in an otherwise sound chain gets the size the file size
 * leaves. A chain that loops back is cut behind its last new anode and then
 * judged as any other chain; CHECK reports the loop and walks it once.
 * Nothing sound or a loop that cannot be cut remove the entry. A file whose
 * size fits but that has a block or an anode of an object checked before is cut
 * before that anode too, and removed only when it is the head; CHECK changes
 * nothing.
 * A file with more blocks than its size, or fewer sound ones, waits, uncounted, for
 * the end of the pass, when the anodes and blocks of all others are known: what its
 * chain names can be a whole file's that comes later. Its chain ends
 * behind the last block it can have, also in the middle of an anode, or
 * before an anode that is not all its own, which stays as it is. A file of
 * which not even the first anode is its own goes in the next pass. An empty file
 * waits too when its anode is not an empty one: it gets one as the handler makes it,
 * unless the anode is another object's. In a directory that got an older copy of a
 * lost block, or in a block that is one, the entry is older than the file: it grew,
 * waits, and gets the size of all its blocks that nobody else has. So does one with
 * more blocks than its size, when those behind the size were in use when the volume
 * was written last: the size is wrong, not the chain. The size is right when the
 * handler was freeing these blocks as the power went (ss.deleting): they are to be
 * freed then, and no file without a name. It is right too when another file has some
 * of them: a damaged anode can name more blocks than the file has, and the file gets
 * the blocks for its size. And it is right when an older copy of a block of anodes,
 * from the day of the entry or before it, has the longer chain.
 * An old entry of a soft link, which has one block, goes when its anode names more
 * that were in use: a file has that by now. Not when another object has some of them,
 * then its anode is too long and gets one. As long as entries can come back
 * (LinksWait) a file keeps all it has, the entry of today can have another size: it
 * counts at the end of the pass, unchanged.
 * An anode whose blocks end behind the last number of 32 bits is looked at also when
 * the size of the file agrees: the handler refuses to read such a file.
 * A rebuilt rootblock lacks the option for sizes above 4 GB. A file that has the
 * blocks for such a size gives it back, else it would lose all above 4 GB. So would
 * one whose entry lost the part of its size above 4 GB: its blocks tell it.
 *
 * A write to a directory that the drive lost can leave an older block of the same
 * directory in its place. Its entries name objects that other entries have by now. Of
 * two sound entries for one object the one in the newer block stays: it waits when it
 * comes second, once (again when a block that came back put the older one in front
 * since), and the older one goes in the next pass. With the same date the first one
 * stays, and a block newer than the rootblock, from before a format, is the older one.
 * An older copy of a block of anodes names data blocks that other files have by now.
 * The file that comes second waits too, and the next pass knows the date of its anodes:
 * a file with an older anode for such a block loses it. The block with the anodes of a
 * deleted file is written again for others, and with an old block of its directory in
 * place the file looks newer than it is: the older of the entry and the anodes counts.
 *
 * The object of a hard link counts as gone when the root does not lead to its directory
 * any more: the handler would meet blocks of others there. A hard link whose object is
 * not in its directory waits until no older copy is left (LinksWait): the directory can
 * get the block with it back, and the link can be the last name of the file. Then it
 * goes, but when nobody has the object, whose entry was lost, it becomes that entry,
 * as when the handler deletes the object: with the size it has, and the links behind
 * it in the chain. Not when the object is empty, or was deleted. CHECK reports a
 * link without its object at once. Of two entries for one link that waits the older
 * goes too: after the first took the object the second would be a link to that, with
 * the same name in the same directory.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int32_t int32; typedef int error_t;
enum { e_none, e_remove, e_empty, e_double_allocation };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define ST_USERDIR 2					/* dos/dosextens.h */
#define ST_SOFTLINK 3
#define ST_LINKDIR 4
#define ST_FILE (-3)
#define ST_LINKFILE (-4)
#define ST_ROLLOVERFILE (-16)
#define SIZEOF_RESBLOCK 1024
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
typedef struct { uint32 blocknr; enum mode mode; dirblock_t *data; } c_dirblock_t, cachedblock_t;
typedef struct { bool valid; } bitmap_t;
#define InvalidBitmap(bitmap) (bitmap->valid = false)

static enum mode mode = repair;
struct longfile { struct longfile *next; uint32 anodenr, blocks, need; bool waits, keeps, gone; };
struct twice { struct twice *next; uint32 anodenr, datestamp; int pass; };
static struct { enum { syntax, later } stage; struct longfile *longfiles; struct twice *twice, *blocks; int pass, lastpass; bool links; bitmap_t *owned; struct stray { struct stray *next; uint32 link, object; } *strays; uint32 treedir, deleting; bool shorter; canode_t cut; } ss;
#define ANODES_PER_BLOCK 84
#define max(a, b) ((a) > (b) ? (a) : (b))
static struct lostdir { bool older; } gotcopy = { true }, *lostdir;	/* directory 5 in directory 1 */
static struct lostdir *FindLostDir(uint32 dir, uint32 parent) { return dir == 5 && parent == 1 ? lostdir : NULL; }
#define pfsmalloc malloc
#define min(a, b) ((a) < (b) ? (a) : (b))
static struct { int numfiles, numhardlink; } stats;
static rootblock_t root;
static rootblock_t *rbl = &root;
static bitmap_t bm;

#define NANODES 64
static canode_t anodes[NANODES], before[NANODES];
static uint32 used, otherdir, otherhead;
static int saves, writes, reads, sets, fixes, errors;
static struct extrafields ext, setext;
static dirblock_t resblock;				/* the block every read of the reserved area gives */

static error_t getblock(cachedblock_t *b, uint32 nr) { (void)nr; reads++; memcpy(b->data, &resblock, sizeof(resblock)); return e_none; }
static c_dirblock_t parent;
static error_t writeblock(cachedblock_t *b) { writes += b == &parent; return e_none; }
static bitmap_t res_;					/* the reserved blocks this pass has found */
static struct {
	uint32 blocksize, blockshift, disksize;
	bitmap_t *mainbitmap, *anodebitmap, *resbitmap;
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *);
	uint32 firstblock;
} volume = { 512, 9, 100000, &bm, &bm, &res_, getblock, writeblock, 63 };
#define ROOTBLOCK 2
static int rootwrites;
static error_t c_WriteBlock(uint8 *data, uint32 nr, uint32 bytes) { rootwrites += data == (uint8 *)rbl && nr == 65 && bytes == 512; return e_none; }

static bool GetAnode(canode_t *a, uint32 nr, bool fix) { (void)fix; if (!nr || nr >= NANODES) return false; *a = anodes[nr]; a->nr = nr; return true; }
static bool savefails;
static bool SaveAnode(canode_t *a, uint32 nr) { if (savefails) return false; anodes[nr] = *a; anodes[nr].nr = 0; saves++; return true; }
static uint32 MaxAnodeChain(void) { return NANODES; }
static bool marked[NANODES];				/* counted in this pass */
static BOOL IsAnodeUsed(uint32 nr) { return nr == used || (nr < NANODES && marked[nr]); }
static int searches, objecttype = ST_FILE;
static int SearchInDir(uint32 dir, uint32 target) { searches++; return dir == otherdir && target == otherhead ? objecttype : 0; }
static struct direntry *FindInDir(uint32 dir, uint32 target, c_dirblock_t *b, bitmap_t *all)	/* pfsdoctor_dirblock_live.c */
{
	static struct direntry found;

	(void)b;
	return (found.type = SearchInDir(dir, target)) ? &found : NULL;
}
static bool known = true;				/* the object has the link in its chain (pfsdoctor_strays_live.c) */
static uint32 askedlink;
static bool Chained(struct direntry *de, uint32 link) { askedlink = link; return de->type == objecttype && known; }
static uint32 sharedanode, sharedblock;			/* of an object checked before */
static bool redosyntax;
static int counted;					/* anodes counted as used */
static error_t AnodeUsed(uint32 n) { bool was = marked[n]; counted++; marked[n] = true; return n == sharedanode || was ? e_double_allocation : e_none; }
static int countedblocks;
static error_t MainBlockUsed(uint32 b) { countedblocks++; return b == sharedblock ? e_double_allocation : b == ~0u ? e_remove : e_none; }
/* only from a block whose number divides by 32, and only when each of them can be had (the real one: pfsdoctor_recover_live.c) */
static bool Main32Used(uint32 b) { if (b % 32 || sharedblock - b < 32 || ~0u - b < 32) return false; countedblocks += 32; return true; }
static bitmap_t before_;				/* the anodes in use in the pass before: one of them; the last that was asked for */
static uint32 had, asked;
static bool dirfound, intree = true;		/* the directory of the object of a link: found by this pass, or the root leads to it (pfsdoctor_foreign_live.c) */
static int walks;
static bool InTree(uint32 nr, bool today) { walks++; return nr == otherdir && !today && intree; }
static BOOL bg_IsItemUsed(bitmap_t *b, uint32 nr) { if (b == &res_) return dirfound; if (b == &before_) return asked = nr, nr == had; return b == volume.mainbitmap && nr == sharedblock; }
static error_t bg_ItemUsed(bitmap_t *b, uint32 nr) { if (b == &before_) had = nr; return e_none; }
static uint32 freeblock = ~0u;				/* was free when the volume was written last */
static bool DataWasFree(uint32 b) { return b == freeblock; }
static bool WasFree(uint32 b) { return b == freeblock; }
static uint32 oldblock = ~0u;				/* no longer in use then; without one it is not known */
static bool DataOfToday(uint32 b) { return oldblock != ~0u && b != oldblock; }
static struct dirstack { uint32 anodenr; } object, *currentobject = &object;
static int dirs;
static error_t RepairDir(struct direntry *de, c_dirblock_t *b) { (void)b; dirs += de->anode; return e_none; }
static void addfileerror(char *t, ...) { (void)t; errors++; }
static void fixedfileerror(char *t, ...) { (void)t; fixes++; }
#define adderror addfileerror
#define fixederror fixedfileerror
static error_t GetExtraFields(struct extrafields *e, struct direntry *de) { (void)de; *e = ext; return e_none; }
static bool setfails;
static error_t SetExtraFields(struct extrafields *e, struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; setext = *e; sets++; return setfails ? e_remove : e_none; }
static error_t RepairLinkChain(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; return e_none; }
static ULONG GetDEFileSize(struct direntry *de, struct extrafields *e, ULONG *high) { *high = (rbl->options & MODE_LARGEFILE) ? e->fsizex : 0; return de->fsize; }
#define pfscalloc calloc
#define pfsfree free
static bool CutFile(struct direntry *de, struct extrafields *extra, c_dirblock_t *parent);
static bool CutChain(struct direntry *de, c_dirblock_t *parent, canode_t *last, uint32 blocks);
static bool SetBlocks(struct direntry *de, struct extrafields *extra, c_dirblock_t *parent, uint32 blocks);

#include "gen/FileBlocks.c"
#include "gen/FileSizeCheck.c"
#include "gen/CheckAnode.c"
#include "gen/RepairEntryType.c"
static ULONG anodedate[2];				/* of the block with the anodes up to 19, and of the next one */
static uint32 AnodeDate(uint32 nr) { return anodedate[nr / 20 % 2]; }
static uint32 AnodeBlock(uint32 nr) { return 50 + nr / 20 % 2; }
#include "gen/FindTwice.c"
#include "gen/ClaimWaits.c"
#include "gen/NewerWaits.c"
#include "gen/ClaimDate.c"
#include "gen/OthersBlock.c"
#include "gen/SoundChain.c"
static bool LinksWait(void);
#include "gen/HadAll.c"
#include "gen/OldChain.c"
#include "gen/FileWaits.c"
#include "gen/CutFile.c"
#include "gen/CutLongFiles.c"
#include "gen/SetBlocks.c"
#include "gen/CutChain.c"
#include "gen/ChainLoopEnd.c"
#include "gen/IsOlder.c"
#include "gen/RepairFile.c"
#include "gen/LinksWait.c"
#include "gen/TakesObject.c"
#include "gen/RepairHardLink.c"

static void set(uint32 nr, ULONG size, ULONG block, ULONG next) { anodes[nr].clustersize = size; anodes[nr].blocknr = block; anodes[nr].next = next; }
static dirblock_t pdb;
static c_dirblock_t parent = { 0, check, &pdb };

/* the type an entry of this type and anode, with this size, has after the check */
static ULONG entrysize;
static int typed(int type, uint32 anode)
{
	struct direntry de = { 0 };

	de.type = type; de.anode = anode; de.fsize = entrysize;
	reads = writes = fixes = 0;
	RepairEntryType(&de, &parent);
	return de.type;
}

/* file with head anode 10, by its size, in bytes or in blocks; anodes 20.. are another file's */
static struct direntry de;
static bool early;					/* entries can still come back (LinksWait) */
static error_t bytes(ULONG size)
{
	ss.owned = early ? NULL : &before_;
	ss.links = false;
	memset(&de, 0, sizeof(de));
	de.type = ST_FILE; de.anode = 10; de.fsize = size;
	memcpy(before, anodes, sizeof(anodes));
	memset(marked, 0, sizeof(marked));
	saves = writes = sets = fixes = errors = counted = countedblocks = 0;
	ss.longfiles = NULL;
	ss.twice = NULL;
	return RepairFile(&de, &parent);
}
static error_t file(uint32 blocks) { return bytes(blocks * 512); }
/* a hard link in directory 5: its anode 12 says that the object, a file of 12 blocks with the anode 10, is in directory 7, and that the next link is 13 */
static error_t hardlink(int type, bool settled)
{
	file(12);
	de.type = type; de.anode = object.anodenr = 12;
	set(12, 7, 5, 13);
	memset(marked, 0, sizeof(marked));
	saves = writes = sets = fixes = errors = counted = dirs = 0;
	ext.link = 10; setext.link = ~0u;
	ss.links = false;
	ss.owned = settled ? &before_ : NULL;
	return RepairHardLink(&de, &parent);
}
/* the same for one that waits, its blocks are not what the size says: the pass, its end, the next pass. *waits: it waited for [can] blocks,
 * unchanged and uncounted, and at the end just what it keeps was counted; owned: an anode, or a block, of an object checked after it */
static error_t waiting(uint32 blocks, uint32 can, uint32 owned, uint32 ownedblock, bool *waits)
{
	error_t r;
	int kept;

	*waits = file(blocks) == e_none && !saves && !writes && !counted && ss.longfiles && ss.longfiles->waits && ss.longfiles->blocks == can;
	used = owned; sharedblock = ownedblock; redosyntax = false;
	CutLongFiles();
	*waits &= redosyntax && !ss.longfiles->waits && !counted == !(blocks ? countedblocks : owned != de.anode);
	kept = countedblocks;
	used = sharedblock = 0;
	memset(marked, 0, sizeof(marked));
	r = RepairFile(&de, &parent);
	*waits &= kept * 512 == (r ? 0 : de.fsize) && (r || countedblocks == 2 * kept);
	CutLongFiles();		/* it had its turn */
	return r;
}
/* with more blocks than its size, or an empty one */
static error_t longfile(uint32 blocks, uint32 owned, uint32 ownedblock, bool *waits) { return waiting(blocks, blocks, owned, ownedblock, waits); }
/* with fewer sound blocks than its size; -1: it did not wait as it should */
static error_t cut(uint32 blocks, uint32 can) { bool waits; error_t r = waiting(blocks, can, 0, 0, &waits); return waits ? r : -1; }
static bool same(uint32 from) { return !memcmp(anodes + from, before + from, (NANODES - from) * sizeof(canode_t)); }
static void chain(void)
{
	memset(anodes, 0, sizeof(anodes));
	set(10, 6, 5000, 11); set(11, 6, 5010, 0);
	set(20, 6, 6000, 21); set(21, 6, 6010, 0);		/* another file */
	set(6, 1, 100, 0);					/* a directory */
	used = otherhead = 0;
}

int main(void)
{
	error_t r;
	bool waits;
	int t;

	root.firstreserved = 2; root.lastreserved = 1001;
	pdb.anodenr = otherdir = 5;
	memset(anodes, 0, sizeof(anodes));
	set(6, 1, 100, 0); set(7, 3, 5000, 0); set(8, 1, 1, 0); set(9, 1, 1001, 0);

	resblock.id = DBLKID; resblock.anodenr = 6;
	t = typed(ST_FILE, 6);
	CHECK(t == ST_USERDIR && writes == 1 && fixes == 1, "file entry on a directory block of its anode: directory (type %d, writes %d)", t, writes);
	t = typed(ST_SOFTLINK, 6);
	CHECK(t == ST_USERDIR, "any other type on a directory block: directory (type %d)", t);
	t = typed(ST_USERDIR, 6);
	CHECK(t == ST_USERDIR && !writes && !reads, "directory entry on a reserved block: left alone, block not read (reads %d)", reads);
	t = typed(ST_LINKFILE, 6);
	CHECK(t == ST_LINKFILE && !writes && !reads, "hard link to a file: left alone (type %d)", t);
	t = typed(ST_LINKDIR, 7);
	CHECK(t == ST_LINKDIR && !writes, "hard link to a directory: left alone (type %d)", t);
	resblock.anodenr = 9;
	t = typed(ST_FILE, 9);
	CHECK(t == ST_USERDIR, "directory block at the last reserved block: directory (type %d)", t);
	t = typed(ST_FILE, 6);
	CHECK(t == ST_FILE && !writes && reads == 1, "directory block of another anode: stays a file (type %d)", t);
	resblock.anodenr = 6; resblock.id = ABLKID;
	t = typed(ST_FILE, 6);
	CHECK(t == ST_FILE && !writes, "reserved block that is no directory block: stays a file (type %d)", t);
	resblock.id = DBLKID; resblock.anodenr = 8;
	t = typed(ST_FILE, 8);
	CHECK(t == ST_FILE && !reads, "block before the reserved area: not read (type %d, reads %d)", t, reads);
	t = typed(ST_FILE, 7);
	CHECK(t == ST_FILE && !writes && !reads, "file entry on data blocks: left alone, nothing read (reads %d)", reads);
	t = typed(ST_USERDIR, 7);
	CHECK(t == ST_USERDIR && !writes && !fixes, "directory entry on data blocks: they are of what had this anode before (type %d)", t);
	entrysize = 1;
	t = typed(ST_USERDIR, 7);
	CHECK(t == ST_FILE && writes == 1 && fixes == 1, "directory entry with a size on data blocks: file (type %d)", t);
	resblock.anodenr = 6;
	t = typed(ST_FILE, 6);
	CHECK(t == ST_FILE && !writes && !reads, "file entry with a size on a directory block of its anode: that is of what had it before (type %d)", t);
	entrysize = 0; resblock.anodenr = 8;
	t = typed(0, 7);
	CHECK(t == ST_FILE && writes == 1 && fixes == 1, "type 0 on data blocks: file (type %d)", t);
	t = typed(-128, 7);
	CHECK(t == ST_FILE && writes == 1, "type 0x80 on data blocks: file (type %d)", t);
	ext.link = 5;
	t = typed(0, 7);
	CHECK(t == 0 && !writes, "unknown type with a link: left alone (type %d)", t);
	ext.link = 0;
	t = typed(ST_SOFTLINK, 7);
	CHECK(t == ST_SOFTLINK && !writes, "soft link on data blocks: left alone (type %d)", t);
	t = typed(ST_ROLLOVERFILE, 7);
	CHECK(t == ST_ROLLOVERFILE && !writes, "rollover file on data blocks: left alone (type %d)", t);
	t = typed(0, 8);
	CHECK(t == 0 && !writes && !reads, "unknown type before the reserved area: left alone (type %d)", t);
	t = typed(ST_USERDIR, 63 + 1);
	CHECK(t == ST_USERDIR && !writes, "anode that cannot be read: left alone (type %d)", t);

	chain();
	r = file(12);
	CHECK(r == e_none && !saves && !writes && !errors && de.fsize == 12 * 512, "sound file: untouched (error %d, saves %d)", r, saves);

	/* as long as entries can come back a file keeps all it has: with fewer blocks in its size, with more, with none, and with its second anode in a file checked later */
	early = true;
	for (t = 0; t < 4; t++)
	{
		static const uint32 size[] = { 4, 20, 0, 4 };

		redosyntax = false;
		r = file(size[t]);
		waits = r == e_none && ss.links && ss.longfiles && ss.longfiles->waits && !counted && !fixes;
		used = t == 3 ? 11 : 0;
		CutLongFiles();
		CHECK(waits && !ss.longfiles && same(0) && !saves && !writes && !redosyntax && de.fsize == size[t] * 512 && marked[10] && countedblocks == (t == 3 ? 6 : 12),
			"a size of %u blocks, the entry of today can come back: the file waits (%d) and keeps %d blocks", size[t], waits, countedblocks);
	}
	used = 0;
	r = file(4);
	sharedblock = 5004;
	CutLongFiles();
	CHECK(r == e_none && same(0) && !saves && marked[10] && countedblocks == 4, "a size of 4 blocks, the fifth is another file's: it keeps the 4 (%d)", countedblocks);
	sharedblock = 0;
	used = 10;
	r = file(4);
	CHECK(r == e_remove && !ss.links, "nothing is its own: the entry goes at once (error %d)", r);
	used = 0; mode = check;
	r = file(4);
	CHECK(r == e_remove && !ss.links && !ss.longfiles, "CHECK does not wait (error %d)", r);
	mode = repair; early = false;

	r = cut(20, 12);
	CHECK(r == e_none && same(0) && de.fsize == 12 * 512 && writes == 1 && fixes == 1,
		  "chain shorter than the size: size cut to the chain (error %d, size %u)", r, de.fsize);
	/* and in it what a whole file has that is checked later */
	r = waiting(20, 12, 0, 5012, &waits);
	CHECK(r == e_none && waits && !anodes[10].next && same(11) && de.fsize == 6 * 512,
		  "chain shorter than the size, with a block of a file checked later: cut before it (error %d, waited %d, size %u)", r, waits, de.fsize);
	for (t = 0; t < 2; t++)
	{
		chain();
		r = waiting(20, 12, t ? 10 : 0, t ? 0 : 5003, &waits);
		CHECK(r == e_remove && waits && same(0) && !writes, "the same with the %s of that file first: removed, nothing changed (error %d, waited %d)", t ? "anode" : "block", r, waits);
	}
	chain();
	mode = check;
	r = file(20);
	CHECK(r == e_remove && same(0) && !writes && !saves && de.fsize == 20 * 512 && !fixes, "CHECK reports and changes nothing (error %d)", r);
	mode = repair;

	/* head -> the head of another entry of the directory */
	chain(); anodes[10].next = 20; otherhead = 20;
	r = cut(12, 6);
	CHECK(r == e_none && !anodes[10].next && same(11) && de.fsize == 6 * 512,
		  "chain into another entry of the directory: cut before it, that file unchanged (error %d, next %u, size %u)", r, anodes[10].next, de.fsize);
	chain(); anodes[10].next = 20; otherhead = 20; set(21, 6, 6010, 22); set(22, 600, 7000, 0);
	r = cut(700, 6);
	CHECK(r == e_none && !anodes[10].next && same(11) && de.fsize == 6 * 512, "the same with fewer blocks than the size (error %d, size %u)", r, de.fsize);
	chain(); anodes[11].next = 20; used = 20;
	r = cut(18, 12);
	CHECK(r == e_none && !anodes[11].next && same(12) && de.fsize == 12 * 512 && saves == 1,
		  "chain into an object checked before: cut before it (error %d, next %u, size %u)", r, anodes[11].next, de.fsize);
	chain(); anodes[11].next = 6;
	r = cut(14, 12);
	CHECK(r == e_none && !anodes[11].next && same(12) && anodes[6].clustersize == 1 && de.fsize == 12 * 512,
		  "chain into a directory anode: cut before it (error %d, size %u)", r, de.fsize);
	chain(); anodes[11].next = 30;
	r = cut(18, 12);
	CHECK(r == e_none && !anodes[11].next && de.fsize == 12 * 512, "chain into a free anode: cut before it (error %d, size %u)", r, de.fsize);
	chain(); anodes[11].next = NANODES + 5;
	r = cut(18, 12);
	CHECK(r == e_none && !anodes[11].next && de.fsize == 12 * 512, "chain into an anode that cannot be read: cut (error %d)", r);

	/* the size fits, a block or an anode is another object's: three anodes, the middle one shared */
	chain(); set(11, 6, 5010, 12); set(12, 6, 5020, 0); sharedblock = 5015; root.datestamp = 10; anodedate[0] = 9; pdb.datestamp = 4;
	redosyntax = false;
	r = file(18);
	CHECK(r == e_none && same(0) && !writes && redosyntax && ss.blocks && ss.blocks->anodenr == 5015 && ss.blocks->datestamp == 4 && !ss.twice, "shared block in the middle anode: it waits for the next pass, as old as its entry (error %d)", r);
	ss.pass++;
	bm.valid = true; redosyntax = false;
	r = file(18);
	CHECK(r == e_none && !anodes[10].next && same(11) && de.fsize == 6 * 512 && redosyntax && !bm.valid,
		  "shared block in the middle anode: cut before it, another pass (error %d, next %u, size %u)", r, anodes[10].next, de.fsize);
	chain(); set(11, 6, 5010, 12); set(12, 6, 5020, 0); bm.valid = true; mode = check;
	r = file(18);
	CHECK(r == e_double_allocation && same(0) && !writes && !fixes && de.fsize == 18 * 512 && !bm.valid, "the same in CHECK: an error, nothing changed (error %d)", r);
	mode = repair;
	sharedblock = 5000;
	r = file(18);
	CHECK(r == e_none && same(0) && !writes, "shared block in the head: it waits (error %d)", r);
	ss.pass++;
	r = file(18);
	CHECK(r == e_double_allocation && same(0) && !writes, "then the entry goes (error %d)", r);

	/* any block of a file of 100, or none, is another file's: each one up to that is counted once, 32 at once or not, and it is the one that waits */
	for (t = 0; t <= 201; t++)
	{
		int first = t & 1 ? 5024 : 5001, n = t / 2;		/* 5024 divides by 32 */

		chain(); set(10, 100, first, 0); sharedblock = n < 100 ? first + n : 0; ss.blocks = NULL;
		r = file(100);
		CHECK(r == e_none && same(0) && countedblocks == min(n + 1, 100) && (n < 100 ? ss.blocks && ss.blocks->anodenr == first + n : !ss.blocks),
			"block %d of 100 from %d is another file's: %d counted, %u waits (error %d)", n, first, countedblocks, ss.blocks ? ss.blocks->anodenr : 0, r);
	}
	ss.blocks = NULL; redosyntax = false;

	/* another file claims a block since the pass before, its anodes are from day 7. This file has 5000 to 5005 and 5010 to 5015: from day 5 it loses the anode with that block, from day 7 it keeps all. The older of its anodes and its entry counts, one from after day 10 is from before a format */
	{
		static const struct { uint32 nr; ULONG date, entry; uint32 left; } t[] = {
			{ 5010, 5, 9, 6 }, { 5015, 5, 9, 6 }, { 5000, 5, 9, 0 }, { 5005, 5, 9, 0 }, { 4999, 5, 9, 12 }, { 5006, 5, 9, 12 }, { 5009, 5, 9, 12 }, { 5016, 5, 9, 12 },
			{ 5012, 7, 9, 12 }, { 5012, 8, 9, 12 }, { 5010, 9, 5, 6 }, { 5000, 9, 6, 0 }, { 5012, 9, 7, 12 }, { 5012, 9, 11, 6 }, { 5012, 11, 9, 6 } };
		struct twice other = { NULL, 1, 9, 1 }, claim = { &other, 0, 7, 1 };

		ss.blocks = &claim;
		for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		{
			chain();
			claim.anodenr = t[i].nr; anodedate[0] = t[i].date; pdb.datestamp = t[i].entry;
			r = !t[i].left || t[i].left == 12 ? file(12) : cut(12, t[i].left);
			CHECK(t[i].left ? r == e_none && de.fsize == t[i].left * 512 && same(11) && (t[i].left == 12 ? same(0) : !anodes[10].next) : r == e_remove && same(0),
				"another file claims block %u, the anodes are from day %u, the entry from day %u: %u blocks left (error %d)", t[i].nr, (unsigned)t[i].date, (unsigned)t[i].entry, de.fsize / 512, r);
		}
		ss.blocks = NULL; root.datestamp = anodedate[0] = pdb.datestamp = 0;
	}

	chain(); set(11, 6, 5010, 12); set(12, 6, 5020, 0);
	sharedanode = 12; redosyntax = false;
	r = file(18);
	CHECK(r == e_none && same(0) && !writes && redosyntax, "shared anode: it waits for the next pass (error %d)", r);
	ss.pass++;
	memset(marked, 0, sizeof(marked));
	r = RepairFile(&de, &parent);
	CHECK(r == e_none && !anodes[11].next && anodes[10].next == 11 && same(12) && de.fsize == 12 * 512, "shared anode: cut before it (error %d, size %u)", r, de.fsize);
	sharedanode = 0;
	chain(); set(11, 6, ~0u, 0);
	r = file(12);
	CHECK(r == e_none && !anodes[10].next && same(11) && de.fsize == 6 * 512, "a block number at the end of 32 bits: cut before it (error %d, size %u)", r, de.fsize);

	/* Up to three entries for one object, a file or a link, in blocks with these dates; the rootblock has 10. In the first pass the second and the third wait, an older third goes. Which one has it after the next? */
	{
		static const struct { ULONG date[3]; int stays; enum mode mode; int stage; } t[] = {
			{ { 5, 7, 0 }, 1, repair, syntax }, { { 5, 7, 6 }, 1, repair, syntax }, { { 5, 6, 7 }, 2, repair, syntax }, { { 9, 7, 0 }, 0, repair, syntax }, { { 7, 7, 0 }, 0, repair, syntax },
			{ { 5, 10, 0 }, 1, repair, syntax }, { { 5, 11, 0 }, 0, repair, syntax }, { { 11, 7, 0 }, 1, repair, syntax }, { { 5, 7, 0 }, 0, check, syntax }, { { 5, 7, 0 }, 0, repair, later }
		};

		root.datestamp = 10;
		for (unsigned i = 0; i < 2 * sizeof(t) / sizeof(t[0]); i++)
		{
			const ULONG *date = t[i / 2].date;
			bool link = i & 1, waits = t[i / 2].mode == repair && t[i / 2].stage == syntax && date[1] <= 10;
			int n, p, has = -1, gone = 0;

			chain();
			file(12);
			ss.twice = NULL; ss.pass = 1; ss.lastpass = 7;
			de.type = link ? ST_LINKFILE : ST_FILE;
			if (link)
				set(10, 5, 5, 0), ext.link = otherhead = 30;
			mode = t[i / 2].mode; ss.stage = t[i / 2].stage; redosyntax = false;
			for (p = 1; p <= 2; p++, ss.pass++)
			{
				memset(marked, 0, sizeof(marked));
				for (n = 0; n < 3 && date[n]; n++)
				{
					pdb.datestamp = date[n];
					r = IsOlder(&de, &parent) ? e_remove : link ? RepairHardLink(&de, &parent) : RepairFile(&de, &parent);
					if (p == 1)
						CHECK(r == (n && !waits ? e_double_allocation : n == 2 && date[2] < date[1] ? e_remove : e_none), "%s %u, entry %d of %u in the first pass: error %d", link ? "link" : "file", i / 2, n, date[n], r);
					else if (r)
						gone++;
					else
						has = n;
				}
				if (p == 1)
					CHECK(redosyntax == waits && ss.lastpass == 7 + waits && !writes && !saves, "%s %u: one more pass %d (%d)", link ? "link" : "file", i / 2, redosyntax, ss.lastpass);
			}
			CHECK(has == t[i / 2].stays && gone == n - 1, "%s %u: entry %d has it, %d went", link ? "link" : "file", i / 2, has, gone);
			mode = repair; ss.stage = syntax; ext.link = 0;
		}
		/* another object in the same pass: the same one more pass is for both, in the next pass it is a new one */
		chain(); set(12, 6, 5020, 0);
		file(12);
		ss.pass = 1; ss.lastpass = 7; pdb.datestamp = 5;
		for (int n = 0; n < 3; n++)
		{
			ss.pass += n == 2;
			NewerWaits(10 + n, &parent);
			CHECK(ss.lastpass == 8 + (n == 2), "object %d in pass %d: up to pass %d", n, ss.pass, ss.lastpass);
		}
		pdb.datestamp = 4;
		CHECK(NewerWaits(12, &parent) && ss.twice->datestamp == 5, "an older one behind it that waits too: the newest counts (%u)", ss.twice->datestamp);
		/* the entry of day 8 is first; from the next pass on that of day 5 is, in a block that came back; another object claimed twice is in front in the list */
		chain(); file(12);
		ss.lastpass = 7;
		for (ss.pass = 1; ss.pass <= 3; ss.pass++)
		{
			memset(marked, 0, sizeof(marked));
			for (int n = 0; n < 2; n++)
			{
				pdb.datestamp = (ss.pass == 1) == !n ? 8 : 5;
				r = IsOlder(&de, &parent) ? e_remove : RepairFile(&de, &parent);
				CHECK(r == (ss.pass == 3 && !n ? e_remove : e_none), "the newer entry comes second in the second pass: day %u in pass %d (error %d)", pdb.datestamp, ss.pass, r);
			}
			if (ss.pass < 3)
				NewerWaits(ss.pass == 1 ? 11 : 10, &parent);
			CHECK(ss.lastpass == (ss.pass == 1 ? 8 : 9) && same(0) && FindTwice(ss.twice, 10)->pass == min(ss.pass, 2), "up to pass %d, claimed in pass %d", ss.lastpass, FindTwice(ss.twice, 10)->pass);
		}
		pdb.datestamp = root.datestamp = 0;
	}

	/* hard links */
	chain(); otherdir = 7; otherhead = 10;
	for (t = 0; t < 2; t++)
	{
		r = hardlink(ST_LINKFILE, t);
		CHECK(r == e_none && !ss.links && marked[12] && !marked[10] && !sets && !fixes && !errors && de.type == ST_LINKFILE, "a link with its object (%d): left alone (error %d)", t, r);
	}
	CHECK(!ss.strays && askedlink == 12, "its object knows it (link %u)", askedlink);
	for (t = 0; t < 2; t++)
	{
		objecttype = t ? ST_USERDIR : ST_FILE;
		r = hardlink(t ? ST_LINKFILE : ST_LINKDIR, false);
		CHECK(r == e_none && de.type == (t ? ST_LINKDIR : ST_LINKFILE) && writes == 1 && fixes == 1 && !errors, "a link of the other kind gets that of its object (%d): type %d, %d writes", t, de.type, writes);
	}
	objecttype = ST_FILE;
	/* Its object is in a directory that is no longer in the tree (0): it waits like one without an object, and CHECK tells (1). Not when this pass has found the directory (2) */
	for (t = 0; t < 3; t++)
	{
		intree = false; dirfound = t == 2; ss.treedir = 0;
		mode = t == 1 ? check : repair;
		r = hardlink(ST_LINKFILE, false);
		CHECK(r == (t == 1 ? e_remove : e_none) && ss.links == !t && errors == (t == 1) && !sets && !fixes && de.type == ST_LINKFILE, "the directory of its object is not in the tree (%d): error %d, waits %d, %d told", t, r, ss.links, errors);
	}
	intree = true; dirfound = false; mode = repair;
	/* the way up to the root is walked once for the links to the objects of one directory, again for another one */
	ss.treedir = walks = 0;
	hardlink(ST_LINKFILE, false); hardlink(ST_LINKFILE, false);
	CHECK(walks == 1 && ss.treedir == 7, "two links to the objects of a directory: %d times up to the root", walks);
	ss.treedir = 8; hardlink(ST_LINKFILE, false);
	intree = false; ss.treedir = 0; hardlink(ST_LINKFILE, false); hardlink(ST_LINKFILE, false); intree = true;
	CHECK(walks == 4 && !ss.treedir, "another one, and one that is not in the tree: %d times", walks);
	known = redosyntax = false;
	mode = check;
	r = hardlink(ST_LINKFILE, false);
	CHECK(r == e_none && fixes == 1 && !ss.strays && !redosyntax, "a link that its object does not know: CHECK tells (error %d, %d)", r, fixes);
	mode = repair;
	sharedanode = 12;
	pdb.datestamp = root.datestamp + 1;
	r = hardlink(ST_LINKFILE, false);
	CHECK(r && !fixes && !ss.strays, "with an anode that somebody has: it goes, not into the chain (error %d, %d)", r, fixes);
	pdb.datestamp = 0;
	sharedanode = 0;
	r = hardlink(ST_LINKFILE, false);
	CHECK(r == e_none && fixes == 1 && redosyntax && ss.strays && !ss.strays->next && ss.strays->link == 12 && ss.strays->object == 10 && de.type == ST_LINKFILE, "REPAIR puts it into the chain at the end of the pass (error %d, %d)", r, fixes);
	ss.strays = NULL; known = true; redosyntax = false;
	otherhead = 0;
	r = hardlink(ST_LINKFILE, false);
	CHECK(r == e_none && ss.links && marked[12] && !marked[10] && !sets && !writes && !errors && de.type == ST_LINKFILE && de.anode == 12, "without its object: it waits, with its anode (error %d)", r);
	pdb.anodenr = 6;
	r = hardlink(ST_LINKFILE, false);
	CHECK(r == e_none && ss.links && !marked[12] && !errors, "with the anode of another directory: it waits without it (error %d)", r);
	pdb.anodenr = 5;
	CHECK(!ss.twice, "nor does it count as a second entry for that");
	sharedanode = 12; redosyntax = false;
	r = hardlink(ST_LINKFILE, false);
	CHECK(r == e_none && ss.links && redosyntax && ss.twice && ss.twice->anodenr == 12, "the second entry for this link: the older one goes in the next pass (error %d)", r);
	sharedanode = 0; mode = check;
	r = hardlink(ST_LINKFILE, false);
	CHECK(r == e_remove && !ss.links && errors == 1 && !sets && !fixes && de.type == ST_LINKFILE, "CHECK tells (error %d)", r);
	mode = repair;
	had = 10;
	r = hardlink(ST_LINKFILE, true);
	CHECK(r == e_remove && !ss.links && errors == 1 && !sets && !fixes && de.type == ST_LINKFILE, "settled, another entry has the object: the link goes (error %d)", r);
	had = 0;
	r = hardlink(ST_LINKFILE, true);
	CHECK(r == e_none && de.type == ST_FILE && de.anode == 10 && object.anodenr == 10 && de.fsize == 12 * 512 && sets == 1 && setext.link == 13 && marked[10] && marked[11] && !marked[12] && fixes == 1 && !errors && had == 10,
		"settled, nobody has the object: the link becomes its entry (error %d, type %d, anode %u, next link %u)", r, de.type, de.anode, setext.link);
	r = hardlink(ST_LINKFILE, true);
	CHECK(r == e_remove && de.type == ST_LINKFILE && !sets, "a second link does not (error %d)", r);
	had = 0; pdb.anodenr = 6;
	r = hardlink(ST_LINKFILE, true);
	CHECK(r == e_none && de.type == ST_FILE && !setext.link && marked[10], "with the anode of another directory: the object has no more links (error %d, next link %u)", r, setext.link);
	had = 0; pdb.anodenr = 5;
	r = hardlink(ST_LINKDIR, true);
	CHECK(r == e_none && de.type == ST_USERDIR && dirs == 10 && !marked[10] && sets == 1, "a link to a directory becomes that (error %d, type %d)", r, de.type);
	had = 0; freeblock = 5000;
	r = hardlink(ST_LINKFILE, true);
	CHECK(r == e_remove && de.type == ST_LINKFILE && !sets && !had, "not to a deleted object (error %d)", r);
	freeblock = ~0u; setfails = true;
	r = hardlink(ST_LINKFILE, true);
	CHECK(r == e_remove && !marked[10], "an entry that cannot be written goes (error %d)", r);
	had = 0; setfails = false; set(10, 0, 0, 0);
	r = hardlink(ST_LINKFILE, true);
	CHECK(r == e_remove && !sets && !had, "nor to an empty anode (error %d)", r);
	ext.link = 0x30005;
	TakesObject(&de, &ext, 0, &parent);
	CHECK(asked == 3 * ANODES_PER_BLOCK + 5, "the bit of anode 30005 is number %u", asked);
	ext.link = 0; ss.owned = NULL; ss.links = false; otherdir = 5;

	/* nothing to keep */
	chain(); set(10, 6, 500, 11);
	r = file(20);
	CHECK(r == e_remove && same(0) && !writes, "head outside the data area: removed (error %d)", r);

	/* a chain that loops back */
	alarm(20);	/* a loop that is followed would never end */
	chain(); anodes[11].next = 10; searches = 0;
	r = file(12);
	CHECK(r == e_none && !anodes[11].next && anodes[10].next == 11 && same(12) && de.fsize == 12 * 512 && saves == 1 && fixes == 1 && !writes && !searches,
		  "last anode back to the head, the size fits: cut there, the file whole (error %d, next %u, saves %d)", r, anodes[11].next, saves);
	chain(); set(10, 6, 5000, 10);
	r = file(6);
	CHECK(r == e_none && !anodes[10].next && anodes[10].clustersize == 6 && de.fsize == 6 * 512 && saves == 1 && !writes,
		  "head linked to itself: cut, the file whole (error %d, next %u)", r, anodes[10].next);
	chain(); set(11, 6, 5010, 12); set(12, 6, 5020, 11);
	r = file(18);
	CHECK(r == e_none && !anodes[12].next && anodes[11].next == 12 && anodes[10].next == 11 && de.fsize == 18 * 512 && saves == 1,
		  "last anode back into the middle: cut behind it (error %d, next %u)", r, anodes[12].next);
	chain(); anodes[11].next = 10;
	r = waiting(18, 12, 0, 0, &waits);		/* the loop was cut before */
	CHECK(r == e_none && !anodes[11].next && de.fsize == 12 * 512 && saves == 2 && writes == 1 && fixes == 2,
		  "loop and fewer blocks than the size: cut, the file gets the size of its blocks (error %d, size %u)", r, de.fsize);
	chain(); set(11, 0, 5010, 12); set(12, 0, 5020, 11);
	r = waiting(40, 6, 0, 0, &waits);
	CHECK(r == e_none && !anodes[12].next && de.fsize == 6 * 512, "loop of anodes without blocks: cut, the size of the blocks before (error %d, size %u)", r, de.fsize);
	chain(); anodes[11].next = 10; savefails = true;
	r = file(12);
	CHECK(r == e_remove && same(0) && !writes, "loop that cannot be cut: the entry goes, nothing changed (error %d)", r);
	savefails = false;
	mode = check;
	chain(); anodes[11].next = 10;
	r = file(12);
	CHECK(r == e_none && same(0) && !saves && !writes && !fixes && errors == 1, "loop in CHECK, the size fits: reported once, the file stays (error %d, errors %d)", r, errors);
	r = file(18);
	CHECK(r == e_remove && same(0) && !saves && !writes && errors == 2, "loop in CHECK and a wrong size: both reported, nothing changed (error %d, errors %d)", r, errors);
	mode = repair;
	alarm(0);

	/* more blocks than the size */
	chain(); set(10, 20, 5000, 0);
	r = longfile(12, 0, 0, &waits);
	CHECK(r == e_none && waits && anodes[10].clustersize == 12 && !anodes[10].next && same(11) && de.fsize == 12 * 512 && saves == 1 && fixes == 1,
		  "in its only anode: waited %d, cut to the size (error %d, blocks %u)", waits, r, anodes[10].clustersize);
	chain(); set(11, 6, 5010, 12); set(12, 2, 5020, 0);
	r = longfile(12, 0, 0, &waits);
	CHECK(r == e_none && waits && !anodes[11].next && anodes[11].clustersize == 6 && anodes[10].next == 11 && same(12) && de.fsize == 12 * 512 && saves == 1,
		  "in anodes of their own (a write near 4 GiB of an older handler): cut behind the file (error %d, next %u)", r, anodes[11].next);
	chain(); set(11, 9, 5010, 0);
	r = longfile(12, 0, 0, &waits);
	CHECK(r == e_none && waits && anodes[11].clustersize == 6 && anodes[10].clustersize == 6 && same(12) && de.fsize == 12 * 512,
		  "in the last of two anodes: that one cut (error %d, blocks %u)", r, anodes[11].clustersize);
	chain(); set(10, 20, 5000, 30);
	r = longfile(12, 0, 0, &waits);
	CHECK(r == e_none && waits && anodes[10].clustersize == 12 && !anodes[10].next && same(11), "before an unsound rest: cut to the size (error %d)", r);
	chain(); anodes[10].next = 20;
	r = longfile(12, 20, 0, &waits);
	CHECK(r == e_none && waits && !anodes[10].next && same(11) && de.fsize == 6 * 512,
		  "in the anodes of a file checked later: cut before them, that file unchanged (error %d, size %u)", r, de.fsize);
	chain(); anodes[10].next = 20;
	r = longfile(12, 0, 6003, &waits);
	CHECK(r == e_none && waits && !anodes[10].next && same(11) && de.fsize == 6 * 512, "in an anode with a block of another file: cut before it (error %d, size %u)", r, de.fsize);
	chain(); anodes[10].next = 20;
	r = longfile(12, 10, 0, &waits);
	CHECK(r == e_remove && waits && same(0) && !writes, "the head is another file's: removed in the next pass, nothing changed (error %d)", r);
	for (t = 0; t <= 12; t += 12)
	{
		chain(); set(10, 20, 5000, 0); savefails = true;
		r = longfile(t, 0, 0, &waits);
		CHECK(r == e_remove && same(0) && !writes, "a size of %d blocks and an anode that cannot be written: removed in the next pass (error %d)", t, r);
		savefails = false;
	}
	chain(); set(10, 20, 5000, 0); mode = check;
	r = file(12);
	CHECK(r == e_remove && same(0) && !saves && !writes, "one anode longer than the size in CHECK: reported, nothing changed (error %d)", r);
	mode = repair;

	/* an empty file with an anode of an older copy of its block: a file then, not in use then, another file's now */
	chain();
	r = longfile(0, 0, 0, &waits);
	CHECK(r == e_none && waits && !anodes[10].clustersize && anodes[10].blocknr == 0xffffffff && !anodes[10].next && same(11) && saves == 1 && fixes == 1,
		"an empty file with the blocks of an older one: waited %d, its anode is empty now (error %d, block %x)", waits, r, anodes[10].blocknr);
	chain(); set(10, 0, 0, 0);
	r = longfile(0, 0, 0, &waits);
	CHECK(r == e_none && waits && !anodes[10].clustersize && anodes[10].blocknr == 0xffffffff && same(11), "an empty file with a free anode: it is not free now (error %d)", r);
	chain();
	r = longfile(0, 10, 0, &waits);
	CHECK(r == e_remove && waits && same(0), "an empty file with the anode of another: removed in the next pass, nothing changed (error %d)", r);
	ss.longfiles = NULL; de.type = ST_SOFTLINK;
	r = RepairFile(&de, &parent);
	CHECK(r == e_remove && same(0) && !ss.longfiles, "a soft link with nothing in it: removed (error %d)", r);
	mode = check;
	r = file(0);
	CHECK(r == e_remove && same(0) && !saves && !ss.longfiles, "an empty file in CHECK: reported, nothing changed (error %d)", r);
	mode = repair;

	/* the directory got an older copy of a block: the file grew since, also from nothing. It waits, and gets what nobody else has: without
	 * the second anode, or a block of that, what is before it. Nothing when the first one is another file's */
	pdb.parent = 1; lostdir = &gotcopy;
	for (t = 0; t <= 6; t += 6)
	{
		chain();
		r = waiting(t, 12, 0, 0, &waits);
		CHECK(r == e_none && waits && same(0) && writes == 1 && fixes == 1 && de.fsize == 12 * 512,
			"%d blocks in an older entry, 12 now: it gets the size of all (error %d, size %u, writes %d, waited %d)", t, r, de.fsize, writes, waits);
		chain();
		r = waiting(t, 12, 11, 0, &waits);
		CHECK(r == e_none && waits && same(11) && !anodes[10].next && de.fsize == 6 * 512,
			"%d blocks in an older entry, the second anode is another file's: it gets 6 (error %d, size %u, waited %d)", t, r, de.fsize, waits);
		chain();
		r = waiting(t, 12, 0, 5012, &waits);
		CHECK(r == e_none && waits && same(11) && !anodes[10].next && de.fsize == 6 * 512,
			"%d blocks in an older entry, a block of the second anode is another file's: it gets 6 (error %d, size %u, waited %d)", t, r, de.fsize, waits);
		chain();
		waiting(t, 12, 10, 0, &waits);
		CHECK(same(0) && ss.longfiles->gone, "%d blocks in an older entry, its first anode is another file's: it goes", t);
	}
	chain(); file(12);
	de.type = ST_SOFTLINK; de.fsize = 15; memset(marked, 0, sizeof(marked));
	r = RepairFile(&de, &parent);
	CHECK(r == e_none && de.fsize == 15 && ss.longfiles && ss.longfiles->blocks == 1, "a soft link never grows: it will be cut (error %d, size %u)", r, de.fsize);
	oldblock = 1;
	for (t = 0; t < 2; t++)
	{
		chain(); file(12);
		de.type = ST_SOFTLINK; de.fsize = 15; memset(marked, 0, sizeof(marked));
		r = RepairFile(&de, &parent);
		waits = r == e_none && same(0) && ss.longfiles && ss.longfiles->waits && ss.longfiles->blocks == 12;
		sharedblock = t ? 0 : 5003;
		CutLongFiles();
		sharedblock = 0; memset(marked, 0, sizeof(marked));
		r = RepairFile(&de, &parent);
		CHECK(waits && de.fsize == 15 && (t ? r == e_remove && same(0) : r == e_none && anodes[10].clustersize == 1 && !anodes[10].next && same(11)),
			"a soft link with 12 blocks that were in use, %s (error %d, waited %d, %u blocks)", t ? "nobody else has them: they are a file's, it goes" : "another file has the fourth: it keeps its own", r, waits, anodes[10].clustersize);
	}
	chain(); file(12); oldblock = 1;
	de.type = ST_ROLLOVERFILE; de.fsize = 15; memset(marked, 0, sizeof(marked));
	r = RepairFile(&de, &parent);
	CHECK(r == e_none && ss.longfiles && ss.longfiles->blocks == 1, "a rollover file is cut (error %d)", r);
	oldblock = ~0u;
	chain(); anodes[11].next = 30;			/* empty */
	r = waiting(6, 12, 0, 0, &waits);
	CHECK(r == e_none && waits && de.fsize == 12 * 512 && !anodes[11].next, "the chain does not end as it should: it keeps all before that (error %d, size %u)", r, de.fsize);
	gotcopy.older = false; chain();
	r = longfile(6, 0, 0, &waits);
	CHECK(r == e_none && waits && de.fsize == 6 * 512, "a directory that got no copy: cut to its size (error %d, size %u)", r, de.fsize);
	lostdir = NULL; pdb.parent = 0;
	parent.blocknr = freeblock = 40; chain();	/* the whole block is an older one */
	r = waiting(6, 12, 0, 0, &waits);
	CHECK(r == e_none && waits && same(0) && de.fsize == 12 * 512, "an entry in a block that was free: it gets the size of all (error %d, size %u)", r, de.fsize);
	/* the chain goes on in an older copy of a block of anodes, from day 5: the size in an entry from that day or later is the newer one, whatever else says that the entry
	 * is older (its block, its directory, the blocks that were in use). Not so when the copy has only the blocks that the size covers
	 */
	pdb.parent = 1; gotcopy.older = true; root.datestamp = 10; anodedate[0] = anodedate[1] = 5;
	for (t = 0; t < 12; t++)
	{
		uint32 day = 4 + t % 3, left = t > 8 || day < 5 ? 12 : 6;

		chain(); set(10, 6, 5000, 30); set(30, 6, 5010, 0);
		freeblock = AnodeBlock(t > 8 ? 10 : 30); pdb.datestamp = day;
		parent.blocknr = t < 3 ? freeblock : 0; lostdir = t / 3 == 1 ? &gotcopy : NULL; oldblock = t > 5 ? 1 : ~0u;
		r = waiting(6, left, 0, 0, &waits);
		CHECK(r == e_none && waits && de.fsize == left * 512 && anodes[10].next == (left == 12 ? 30 : 0), "6 blocks, 12 in older anodes, the entry is from day %u (%d): %u blocks (error %d, waited %d)", day, t / 3, de.fsize / 512, r, waits);
	}
	lostdir = NULL; pdb.parent = parent.blocknr = 0; oldblock = freeblock = ~0u; root.datestamp = anodedate[0] = anodedate[1] = pdb.datestamp = 0;
	/* the size is wrong, the blocks behind it were in use (an entry of a lost write, a damaged size). Not all of them: the chain is */
	for (t = 0; t <= 6; t += 6)
	{
		oldblock = 5005; chain();		/* the last of the first anode, before the size of 6 blocks */
		r = waiting(t, t ? 12 : 0, 0, 0, &waits);
		CHECK(r == e_none && waits && same(t ? 0 : 11) && de.fsize == 12u / 6 * t * 512, "%d blocks, 12 in use but the 6th: the size of all with 6 (error %d, size %u)", t, r, de.fsize);
		oldblock = 1; chain();
		r = waiting(t, 12, 0, 0, &waits);
		CHECK(r == e_none && waits && same(0) && de.fsize == 12 * 512, "%d blocks, 12 in use: the size of all (error %d, size %u)", t, r, de.fsize);
		ss.deleting = 10; ss.shorter = true; chain();
		r = longfile(t, 0, 0, &waits);
		CHECK(r == e_none && waits && de.fsize == t * 512 && ss.deleting == 11 && !ss.shorter && ss.cut.blocknr == 5000 && ss.cut.clustersize == 6, "%d blocks, 12 in use, but the handler was freeing its end: cut, anode %u goes on with what is to be freed (error %d, size %u)",
			t, ss.deleting, r, de.fsize);
		ss.deleting = 10; freeblock = parent.blocknr = 40; chain();
		r = waiting(t, 12, 0, 0, &waits);
		CHECK(r == e_none && waits && same(0) && de.fsize == 12 * 512, "%d blocks, the same in a block that was free: the entry is an older one, the size of all (error %d, size %u)", t, r, de.fsize);
		freeblock = ~0u; parent.blocknr = 0; ss.deleting = 11; chain();
		r = waiting(t, 12, 0, 0, &waits);
		CHECK(r == e_none && waits && same(0) && de.fsize == 12 * 512 && ss.deleting == 11, "%d blocks, 12 in use, the handler was freeing another file: the size of all (error %d, size %u)", t, r, de.fsize);
		ss.deleting = 0;
		for (int last = 0; last < 2; last++)
		{
			oldblock = last ? 5015 : t ? 5010 : 5000; chain();
			r = longfile(t, 0, 0, &waits);
			CHECK(r == e_none && waits && de.fsize == t * 512, "%d blocks, of 12 the %s behind them not in use: cut (error %d, size %u)", t, last ? "last" : "first", r, de.fsize);
		}
	}
	/* all were in use, but one behind the size is another file's: the size was right, the last anode is too long. Another file's block before that, the anode is cut or goes */
	{
		static const struct { uint32 size, second, shared, left, first; } t[] = {
			{ 12, 0, 5012, 12, 12 }, { 12, 0, 5019, 12, 12 }, { 12, 0, 5011, 0, 20 }, { 12, 9, 5016, 12, 6 }, { 12, 9, 5018, 12, 6 }, { 12, 9, 5015, 6, 6 }, { 5, 9, 5005, 5, 5 }, { 0, 0, 5003, 0, 0 } };

		oldblock = 1;
		for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		{
			chain();
			if (t[i].second)
				set(11, t[i].second, 5010, 0);
			else
				set(10, 20, 5000, 0);
			r = waiting(t[i].size, t[i].second ? 6 + t[i].second : 20, 0, t[i].shared, &waits);
			CHECK(r == (t[i].left || !t[i].size ? e_none : e_remove) && waits && anodes[10].clustersize == t[i].first && same(12) &&
				de.fsize == (t[i].left || !t[i].size ? t[i].left : t[i].size) * 512 && (t[i].left != 12 || !t[i].second || anodes[11].clustersize == 6),
				"%u blocks, all in use, but %u is another file's: %u left, %u in the first anode (error %d, waited %d)", t[i].size, t[i].shared, de.fsize / 512, anodes[10].clustersize, r, waits);
		}
	}
	oldblock = ~0u;

	/* one impossible size */
	chain(); anodes[10].clustersize = 0x7fffffff;
	r = file(12);
	CHECK(r == e_none && anodes[10].clustersize == 6 && anodes[10].next == 11 && same(11) && de.fsize == 12 * 512 && !writes,
		  "head with an impossible size: set to what the size leaves (error %d, size %u)", r, anodes[10].clustersize);
	chain(); set(11, 0xffffff00, 5010, 12); set(12, 2, 5020, 0);
	r = file(12);
	CHECK(r == e_none && anodes[11].clustersize == 4 && anodes[11].next == 12 && same(12),
		  "impossible size in the middle: set (error %d, size %u)", r, anodes[11].clustersize);
	chain(); anodes[10].clustersize = 0x7fffffff;
	r = file(6);
	CHECK(r == e_remove && same(0), "impossible size and nothing left for it: removed (error %d)", r);
	chain(); anodes[10].clustersize = 0x7fffffff; anodes[11].next = 30;
	r = file(12);
	CHECK(r == e_remove && same(0), "impossible size before an unsound rest: removed (error %d)", r);
	chain(); set(11, 0x7fffffff, 99990, 0);
	r = cut(40, 6);
	CHECK(r == e_none && same(11) && de.fsize == 6 * 512, "what the size leaves does not fit the volume: cut before it (error %d)", r);
	chain(); set(11, 0x7fffffff, 5010, 20); otherhead = 20;
	r = cut(40, 6);
	CHECK(r == e_none && !anodes[10].next && same(11) && de.fsize == 6 * 512, "impossible size before another file: cut, not set (error %d)", r);

	chain(); anodes[10].next = 20; anodes[20].clustersize = 0x7fffffff; otherhead = 20;
	r = cut(40, 6);
	CHECK(r == e_none && !anodes[10].next && same(11) && de.fsize == 6 * 512, "impossible size in the head of another file: cut before it, not set (error %d)", r);

	/* the size above 4 GB */
	chain(); root.options = MODE_LARGEFILE; ext.fsizex = 1;
	r = cut(20, 12);
	CHECK(r == e_none && sets == 1 && !setext.fsizex && de.fsize == 12 * 512, "large file: the high part of the size is cut too (sets %d, high %u)", sets, setext.fsizex);
	ext.fsizex = 0;
	chain();
	r = file(12);
	CHECK(r == e_none && !sets && !fixes && !errors, "large file with a sound size: untouched (sets %d)", sets);
	/* only the part above 4 GB is wrong: cleared, the size below it stays (CutFile would round it up to whole blocks) */
	chain(); ext.fsizex = 1;
	r = bytes(12 * 512 - 100);
	CHECK(r == e_none && sets == 1 && !setext.fsizex && de.fsize == 12 * 512 - 100 && same(0) && fixes == 1 && !writes,
		  "wrong size above 4 GB only: cleared, the file keeps its size (error %d, size %u, sets %d)", r, de.fsize, sets);
	mode = check;
	r = bytes(12 * 512 - 100);
	CHECK(r == e_none && !sets && !writes && errors == 1 && de.fsize == 12 * 512 - 100 && same(0),
		  "the same in CHECK: reported, nothing changed, the file stays (error %d, sets %d)", r, sets);
	mode = repair;
	chain(); anodes[11].next = 30; ext.fsizex = 1;
	r = cut(12, 12);
	CHECK(r == e_none && !anodes[11].next && de.fsize == 12 * 512, "wrong size above 4 GB and a broken chain: the chain is cut too (error %d)", r);

	/* a rootblock without the option for them: 4 GB and 4 blocks, then the same size with 4 blocks only */
	for (t = 0; t < 2; t++)
	{
		chain(); set(10, 8388608 + 4, 5000, 0);
		root.options = 0; root.disktype = ID_PFS_DISK; rootwrites = 0;
		mode = t ? check : repair;
		r = file(4);
		CHECK(r == e_none && root.options == MODE_LARGEFILE && root.disktype == ID_PFS2_DISK && rootwrites == !t && same(0) && !saves && !writes && fixes == !t && errors == t,
			  "option missing in %s: set (options %x), the file whole (error %d, blocks %u)", t ? "CHECK" : "REPAIR", root.options, r, anodes[10].clustersize);
	}
	mode = repair;
	chain(); set(10, 4, 5000, 0); root.options = 0; rootwrites = 0;
	r = file(4);
	CHECK(r == e_none && !root.options && !rootwrites && same(0) && !fixes && !errors, "no blocks for a size above 4 GB: the option stays off (options %x)", root.options);

	/* the part above 4 GB (8388608 blocks) is lost, or not what the blocks say. The size below ends in a block, with
	 * nothing below 4 GB, in the last block below 4 GB; an empty file */
	static const struct { ULONG high, blocks, size, right; } big[] = {
		{ 0, 8388608 + 4, 4 * 512 - 100, 1 }, { 3, 2 * 8388608 + 4, 4 * 512 - 100, 2 },
		{ 0, 8388608, 0, 1 }, { 0, 2 * 8388608, 0xffffffff, 1 }, { 2, 0, 0, 0 }
	};
	volume.disksize = 1 << 30; root.options = MODE_LARGEFILE;
	for (t = 0; t < 10; t++)
	{
		chain(); set(10, big[t / 2].blocks, 5000, 0); ext.fsizex = big[t / 2].high; mode = t & 1 ? check : repair;
		r = bytes(big[t / 2].size);
		CHECK(r == e_none && same(0) && !writes && de.fsize == big[t / 2].size && fixes == !(t & 1) && errors == (t & 1) && sets == fixes && (!sets || setext.fsizex == big[t / 2].right),
			  "%u blocks, size %u and %u times 4 GB, %s: the blocks tell the part above 4 GB (error %d, sets %d, high %u)",
			  big[t / 2].blocks, big[t / 2].size, big[t / 2].high, t & 1 ? "CHECK" : "REPAIR", r, sets, setext.fsizex);
	}
	mode = repair; ext.fsizex = 0;
	chain(); set(10, 8388608 + 5, 5000, 0);
	r = bytes(4 * 512 - 100);
	CHECK(r == e_none && !sets && ss.longfiles && same(0), "not whole times 4 GB of blocks too many: the file waits for its cut (error %d, sets %d)", r, sets);
	chain(); set(10, 0, 5000, 0);
	r = bytes(0xffffffff);
	CHECK(r == e_none && !sets && !de.fsize, "a size just below 4 GB without blocks: cut to nothing (error %d, size %u, sets %d)", r, de.fsize, sets);
	chain(); set(10, 8388608 + 4, 5000, 0); root.options = 0;
	r = bytes(4 * 512 - 100);
	CHECK(r == e_none && !sets && ss.longfiles && same(0), "a volume without files above 4 GB: the file waits for its cut (error %d, sets %d)", r, sets);

	if (fails) { printf("pfsdoctor_entry_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor gives an entry the type of its anode and cuts a damaged file to its sound part\n");
	return 0;
}
