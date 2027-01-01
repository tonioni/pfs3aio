/* LIVE @src pfsdoctor/standardscan.c @macro pushdirstack @macro popdirstack @func ResBitFree @func WasFree @func OfToday @func DataWasFree @func DataOfToday @func FindTwice @func Contested @func FindLostDir @func NewLostDir @func DirWaits @func Upper @func SameName @func FoundBlock @func NamedEntry @func NameTaken @func HasName @func DropTwins @func DeleteAnode @func ChainLoopEnd @func CheckAnode @func RepairDir @func DirEntryFits @func CountEntries @func RemoveDirEntry @func IsFree @func DirBlock @func DirFound @func FoundInOlder @func CountFree @func MostlyUsed @func FindCopies @func TakeCopy @func HasAnode @func DirsNumber @func FilesAnode @func OfFile @func NextLost @func RootLeft @func FileBlocks @func SoundChain @func FitRoot @func EmptyAnode @func Nameless @func AddDirBlock @func PlaceCopy @func RestoreDirs @src pfsdoctor/access.c @func GetDEFileSize
 *
 * A directory whose block is lost waits for the end of the pass, when it is known
 * what all others have: older copies of the block are still in the reserved area. The
 * newest copy takes the place of the block: of the same directory in the same
 * parent, not newer than the rootblock, not in use, whole, with an entry that
 * nobody has. Only such entries stay: no other file loses an anode or a block to
 * the copy, and what was deleted stays deleted. The copy is on the disk before
 * the anode names it. Two lost blocks of a directory get two copies. Without a
 * copy the block goes in the next pass.
 * A later stage and CHECK do not wait, and an anode that belongs to another
 * directory is left alone.
 * The root directory gets any older copy only when another block of it is whole:
 * a block of it from before a format looks the same, and all files of today
 * would go. With no block left it keeps an older one it has, or takes one that
 * was in use when the volume was written last, or the newest that fits the
 * volume of today: more of its directories are in the root, and more of its files
 * have the blocks their size asks for, than not. The directories come first in it
 * then: a file deleted since can have the number of one in there. What no copy names
 * gets its name in the end (pfsdoctor_recover_live.c), and so does all of it when no
 * copy fits: the root is a new, empty block then, that takes no older one either.
 * When a block of anodes got its older copy, the anodes name older blocks of
 * directories: the reserved bitmap behind the rootblock has those free. Such a
 * directory waits too, and gets its block of today, the newest: with an older one a
 * file moved since would be back in its old place and lose its entry of today. A hard
 * link comes back when its anode names the directory, until it is settled which
 * links go (pfsdoctor_entry_live.c). A soft link has one block: with an anode of
 * more another object has its number by now, and it does not come back. Nor does an
 * entry whose anode is the end of a file that lost its name: that would lose its end.
 * Nor does the entry of a directory with the anode of a file, or the other way round:
 * with a block for the directory the anode of the file would go. A whole block with old
 * entries can be there as well (a write that got lost): its directory gets no copy when
 * its anode is that of a file, one that is found later or one that came before it, and
 * the entry goes at once: while it waits the anode would count as its own, and a file
 * that comes later would be cut in front of it. Damaged bytes in an entry of today can
 * name that anode too: the entry of the file stays, that of the directory goes, or gets
 * the only directory here that lost its entry: its own. But the anode can be the old
 * one, or a damaged one: a file gets the number when the directory is gone, so with a
 * block of the directory that was in use the number is still the directory's. When the
 * bitmap is the wrong one the newest is the block it has: nothing changes.
 * An older anode can also go on with one that a file has by now. That one stays
 * the file's: the directory does not count it, no copy goes there, and it is
 * taken out of the chain. So is one that names a block which another anode of
 * the chain named before: a second visit would take all in there for doubles,
 * and remove it. One that names a block which another directory has by now lost
 * its own: the directory gets that, it does not count as one that has a block.
 * A directory can lose entries with a part of a block only: a bad sector, a
 * hole or old content behind the first of its sectors. When a pass ends with
 * anodes that nobody has, each older copy that knows some of them becomes one
 * more block at the end of its directory, with only these entries. The copy and
 * its new anode are on the disk before the directory names them. Only a directory
 * of today gets one, in the same parent; without an empty anode nothing changes.
 * An anode number can have been that of another file, in another directory. So
 * the copies of all directories come by their date, the newest first, and
 * behind them those with more than four times as many entries of files that
 * other directories have: they are from before a format. What a copy brings
 * back is known before the next one comes, with all in the directories below it,
 * and a directory that came back gets its own copies before any that are older.
 *
 * When .DELDIR lost a block nobody has the anodes of the deleted files in it, but
 * older copies name them, some with the name of a file of today.
 * Their blocks were free when the volume was written last: a file with such a block
 * stays deleted. When that is not known it comes back: without the reserved bitmap,
 * or with an older copy, or a new one, in place of the block of the bitmap.
 *
 * An entry with a name that the directory has by now, in any letters, does not come
 * back: nobody could open the second file.
 *
 * A block that was in use when the volume was written last is no older copy: its
 * directory lost an anode. It gets back to its directory as it is, also when others
 * have all its files. What two entries name the newer one keeps (NewerWaits in
 * pfsdoctor_entry_live.c), and a directory in it that lost its anode too was not
 * deleted: it waits for its blocks.
 *
 * An older copy can bring back the entry of a directory that was moved since, before
 * the one it is in today is found. The entry of today waits then.
 *
 * The search for an empty anode goes on where it ended: without one each older copy
 * would cost a look at all anodes.
 *
 * A copy of which the check leaves nothing has marked anodes that nobody has: one more
 * pass finds out what is in them.
 *
 * A write that the drive lost leaves an older block of a directory in its place. It
 * can name an object as another one is named today. Of two entries with one name in a
 * directory that in the older block goes, at the end of its check.
 *
 * A file can have the anode of a directory that was deleted, and an older entry of that
 * still waits for a block: with a copy in this anode the file would lose its chain. As
 * long as another entry claims the anode the directory gets nothing.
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
enum { e_none, e_remove, e_empty, e_anode_error, e_fatal_error, e_read_error, e_double_allocation };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define ST_USERDIR 2					/* dos/dosextens.h */
#define ST_SOFTLINK 3
#define ST_LINKDIR 4
#define ST_FILE (-3)
#define ST_LINKFILE (-4)
#define ST_ROLLOVERFILE (-16)
#define ROOTBLOCK 2					/* doctor.h */
#define SIZEOF_RESBLOCK 1024
#define ANODES_PER_BLOCK 84
#define MAX_ENTRYSIZE 254
#define FIRSTENTRY(blok) ((struct direntry*)((blok)->data->entries))
#define pfscalloc calloc
#define pfsmalloc malloc
#define pfsfree free
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
typedef struct { uint32 blocknr; enum mode mode; dirblock_t *data; } c_dirblock_t, cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; bitmapblock_t *data; } c_bitmapblock_t;
typedef struct { uint32 stop; } bitmap_t;
#define INDEX_PER_BLOCK 2				/* a block of the main bitmap: 64 bits */

static enum mode mode = repair;
struct dircopy { struct dircopy *next; uint32 blocknr, datestamp, anodenr; };
struct lostdir { struct lostdir *next; uint32 anodenr, parent; bool waits, older; };
struct twice { struct twice *next; uint32 anodenr, datestamp; int pass; };
static struct { struct twice *twice; int pass; bool verbose; int lastpass; enum { syntax, mainbitmap } stage; struct lostdir *lostdirs; bitmapblock_t *committed; uint32 nbits; c_bitmapblock_t bitmap; uint32 bitmapnr; bool bitmapsays; bitmap_t *owned, *behind; uint32 empty; bool newroot; } ss;
static struct { int numdirs; } stats;
static bool aborting, redosyntax;
static char bericht[256], said[256];
static char dirtype[] = "DIR ";
static int removed, reported, replaced, cuts;
struct dirstack { struct dirstack *parent; char name[8]; uint32 anodenr; char *objecttype; };
static struct dirstack above = { NULL, "/", 5, NULL }, dir = { &above, "d", 10, NULL }, *currentobject = &dir;

/* the reserved area: blocks 2 to 39 of 1024 bytes; the data blocks 40 to 199 */
#define LASTRES 39
#define NANODES 64
static uint8 res[LASTRES + 1][SIZEOF_RESBLOCK];
static canode_t anodes[NANODES];
static bool resused[LASTRES + 1], anodeused[NANODES], dataused[200];
static uint32 unreadable, abortat, uncounted, refused;	/* the last two: anodes of entries that the check of a block leaves out, or removes (only the last entry) */
static bool dirty, nameddirty;			/* a changed block is not on the disk yet; an anode in use was saved then */
static int doubles, outside;			/* reads behind the reserved area: an error of the volume, as pfsdoctor counts */
static rootblock_t root;
static rootblock_t *rbl = &root;
static bitmap_t resmap, datamap, anodemap = { NANODES - 1 };

static void status(int l, char *t, uint32 n) { (void)l; (void)t; (void)n; }
static void showmsg(char *t, ...) { (void)t; }
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	if (abortat && nr == abortat)
		aborting = true;
	outside += nr > LASTRES;
	if (nr < ROOTBLOCK || nr > LASTRES || nr == unreadable)
		return e_read_error;
	memcpy(b->data, res[nr], SIZEOF_RESBLOCK);
	b->blocknr = nr;
	b->mode = check;
	return e_none;
}
static error_t writeblock(cachedblock_t *b) { memcpy(res[b->blocknr], b->data, SIZEOF_RESBLOCK); dirty = true; return e_none; }
static void UpdateCache(void) { dirty = false; }
static struct {
	void (*status)(int, char *, uint32); void (*showmsg)(char *, ...);
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *);
	uint32 rescluster, disksize; bitmap_t *resbitmap, *mainbitmap, *anodebitmap; uint32 blocksize, blockshift;
} volume = { status, showmsg, getblock, writeblock, 1, 200, &resmap, &datamap, &anodemap, 512, 9 };

static uint32 tail;				/* another anode goes on with this one (Behind, pfsdoctor_recover_live.c) */
static bitmap_t behindmap;
static bitmap_t *Behind(int *most) { *most = 0; return &behindmap; }
static void bg_KillBitmap(bitmap_t **bm) { *bm = NULL; }
static bitmap_t hasmap;			/* what a directory of today has */
static bool hasused[200];
static int builds;
static bitmap_t *bg_InitBitmap(uint32 start, uint32 stop, uint32 step) { (void)start; (void)stop; (void)step; memset(hasused, 0, sizeof(hasused)); builds++; return &hasmap; }
static BOOL bg_IsItemUsed(bitmap_t *bm, uint32 nr) { return bm == &behindmap ? nr == tail : bm == &hasmap ? nr < 200 && hasused[nr] : !bm ? FALSE : bm == &resmap ? nr <= LASTRES && resused[nr] : nr < 200 && dataused[nr]; }
static BOOL IsAnodeUsed(uint32 nr) { return nr && nr < NANODES && anodeused[nr]; }
static error_t AnodeUsed(uint32 nr) { bool was = IsAnodeUsed(nr); if (nr < NANODES) { doubles += was; anodeused[nr] = true; } return was ? e_double_allocation : e_none; }
static error_t ResBlockUsed(uint32 nr) { resused[nr] = true; return e_none; }
static uint32 anodesat = 2;			/* the block with the anodes */
static uint32 AnodeBlock(uint32 nr) { (void)nr; return anodesat; }
static int lookups;
static bool GetAnode(canode_t *a, uint32 nr, bool fix)
{
	(void)fix;
	if (++lookups > 1000000)
	{
		printf("  FAIL: a chain without end\n");
		exit(1);
	}
	if (nr >= NANODES)
		return false;
	*a = anodes[nr];
	a->nr = nr;
	return true;
}
static bool SaveAnode(canode_t *a, uint32 nr) { anodes[nr] = *a; nameddirty |= dirty && anodeused[nr]; dirty = true; return true; }
static uint32 MaxAnodeChain(void) { return NANODES; }
/* the main bitmap on the disk, a bit for each free data block; where its blocks are, how they were made, how often one was read */
static ULONG databits[6];
static uint32 bitmapat;
static enum mode bitmapmode;
static int bitmapreads;
static error_t GetResBlock(cachedblock_t *b, uint16 type, uint32 seqnr, bool fix)
{
	bitmapreads++;
	if (type != BMBLKID || fix || seqnr > 2 || !bitmapat)
		return e_read_error;
	b->blocknr = bitmapat;
	b->mode = bitmapmode;
	memcpy(((bitmapblock_t *)b->data)->bitmap, databits + 2 * seqnr, 8);
	return e_none;
}
static void enterblock(uint32 b) { (void)b; }
static void exitblock(void) { }
static void KillReservedBitmap(void) { }
static bool DirSeen(uint32 a, uint32 p) { (void)a; (void)p; return false; }
static uint32 lostentry;			/* the directory here whose entry was lost */
static uint32 LostDir(uint32 p) { (void)p; return lostentry; }
static error_t RepairLinkChain(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; return e_none; }
static void addfileerror(char *t, ...) { (void)t; reported++; }
static int twins;
static void fixedfileerror(char *t, ...) { removed += !strcmp(t, "Removing corrupt directory block"); twins += !strcmp(t, "Removing corrupt directory entry"); }
static void fixederror(char *t)
{
	if (t && !strcmp(t, "Removing corrupt directory block"))
	{
		removed++;
		return;
	}
	strcpy(said, t ? t : "");
	replaced++;
}
static void CutLongFiles(void) { cuts++; }
static error_t GetExtraFields(struct extrafields *extra, struct direntry *de) { (void)de; memset(extra, 0, sizeof(*extra)); return e_none; }
static error_t RepairDirBlock(uint32 nr, uint32 anodenr, uint32 parent);

/* the type of the entry of a directory with this anode, 0 without one; nothing in a lost block */
static int SearchInDir(uint32 dir, uint32 target)
{
	c_dirblock_t b = { 0 };
	struct direntry *de;

	for (; dir && anodes[dir].blocknr <= LASTRES; dir = anodes[dir].next)
	{
		b.data = (dirblock_t *)res[anodes[dir].blocknr];
		if (b.data->id == DBLKID)
			for (de = FIRSTENTRY(&b); de->next; de = NEXTENTRY(de))
				if (de->anode == target)
					return de->type;
	}
	return 0;
}
/* all of them are marked (pfsdoctor_dirblock_live.c) */
static struct direntry *FindInDir(uint32 dir, uint32 target, c_dirblock_t *b, bitmap_t *all)
{
	(void)target; (void)b;
	for (int a = 1; all == &hasmap && a < NANODES; a++)
		hasused[a] = SearchInDir(dir, a) != 0;
	return NULL;
}

static error_t CheckIndex(uint32 dir) { (void)dir; return e_none; }		/* no indexed directories here */
static void RelinkIndex(uint32 dir) { (void)dir; }
#include "gen/pushdirstack.c"
#include "gen/popdirstack.c"
#include "gen/ResBitFree.c"
#include "gen/WasFree.c"
#include "gen/OfToday.c"
#include "gen/DataWasFree.c"
#include "gen/DataOfToday.c"
#include "gen/FindTwice.c"
#include "gen/Contested.c"
#include "gen/FindLostDir.c"
#include "gen/NewLostDir.c"
#include "gen/DirWaits.c"
#include "gen/Upper.c"
#include "gen/SameName.c"
#include "gen/FoundBlock.c"
#include "gen/NamedEntry.c"
#include "gen/NameTaken.c"
static void DropTwins(uint32 dir);
static bool DirFound(uint32 dir, uint32 parent);
static bool FoundInOlder(uint32 dir);
static uint32 waited;					/* the block with an entry for 14 that waited */
static bool NewerWaits(uint32 a, c_dirblock_t *b) { return a == 14 && (waited = b->blocknr); }	/* pfsdoctor_entry_live.c */
#include "gen/DeleteAnode.c"
#include "gen/ChainLoopEnd.c"
#include "gen/CheckAnode.c"
static bool FilesAnode(canode_t *node);
static bool OfFile(canode_t *node);
#include "gen/RepairDir.c"
#include "gen/DirEntryFits.c"
#include "gen/CountEntries.c"
#include "gen/RemoveDirEntry.c"
#include "gen/HasName.c"
#include "gen/DropTwins.c"
#include "gen/IsFree.c"
#include "gen/DirBlock.c"
#include "gen/DirFound.c"
#include "gen/FoundInOlder.c"
#include "gen/CountFree.c"
#include "gen/MostlyUsed.c"
#include "gen/FindCopies.c"
#include "gen/TakeCopy.c"
#include "gen/HasAnode.c"
#include "gen/DirsNumber.c"
#include "gen/FilesAnode.c"
#include "gen/OfFile.c"
#include "gen/NextLost.c"
#include "gen/RootLeft.c"
#include "gen/FileBlocks.c"
#include "gen/GetDEFileSize.c"
static bool OthersBlock(canode_t *node, c_dirblock_t *blk) { (void)node; (void)blk; return false; }	/* pfsdoctor_entry_live.c */
#include "gen/SoundChain.c"
#include "gen/FitRoot.c"
static bool AnodeBlockMissing(uint32 seqnr) { (void)seqnr; return false; }
static bool NewAnodeBlock(uint32 seqnr) { (void)seqnr; return false; }	/* pfsdoctor_recover_live.c */
#include "gen/EmptyAnode.c"
enum nameless { LOST_NOTHING, LOST_BLOCK, LOST_DATA, LOST_DIR };
static uint32 AnodeDate(uint32 nr) { (void)nr; return 0; }
#include "gen/Nameless.c"
#include "gen/AddDirBlock.c"
#include "gen/PlaceCopy.c"
#include "gen/RestoreDirs.c"

/* the check of a block, as far as it matters here: what its entries name, with all below it, is in use then */
static error_t RepairDirBlock(uint32 nr, uint32 anodenr, uint32 parent)
{
	uint8 data[SIZEOF_RESBLOCK];
	c_dirblock_t b = { 0, check, (dirblock_t *)data };
	struct direntry *de;

	if (getblock(&b, nr) || b.data->id != DBLKID || b.data->anodenr != anodenr)
		return e_remove;
	if (b.data->parent != parent)
	{
		b.data->parent = parent;
		writeblock(&b);
	}
	for (de = FIRSTENTRY(&b); de->next; de = NEXTENTRY(de))
	{
		if (de->anode == refused)
			RemoveDirEntry(de, &b);
		if (de->type == ST_USERDIR)
		{
			struct dirstack here = { NULL, "s", de->anode, dirtype };

			pushdirstack(&here);
			RepairDir(de, &b);
			popdirstack();
		}
		else if (de->next && de->anode != uncounted)
			AnodeUsed(de->anode);
	}
	return FIRSTENTRY(&b)->next ? e_none : e_empty;
}

static ULONG filesize;		/* of the files in a block, 63 is always an empty one */
static int spare;			/* so many bytes more in each entry */

/* a block of directory [anodenr] in directory [parent] with files that have these anodes, up to a 0; a negative number is a link, 100 more a directory */
static void block(uint32 nr, ULONG date, uint32 anodenr, uint32 parent, ...)
{
	dirblock_t *d = (dirblock_t *)res[nr];
	struct direntry *de = (struct direntry *)d->entries;
	va_list list;
	int a;

	memset(d, 0, SIZEOF_RESBLOCK);
	d->id = DBLKID; d->datestamp = date; d->anodenr = anodenr; d->parent = parent;
	va_start(list, parent);
	while ((a = va_arg(list, int)))
	{
		de->type = a < 0 ? ST_LINKFILE : a > 100 ? ST_USERDIR : ST_FILE;
		de->anode = abs(a) % 100;
		de->fsize = de->anode == 63 ? 0 : filesize;
		de->nlength = 1;
		de->startofname = 'A' + de->anode;
		de->next = ((sizeof(struct direntry) + 1) & ~1) + spare;
		de = NEXTENTRY(de);
	}
	va_end(list);
}

/* the first entry of a block has another name */
static void rename1(uint32 nr, char name) { ((struct direntry *)((dirblock_t *)res[nr])->entries)->startofname = name; }

/* or one of two characters, with [spare] bytes in the entry */
static void rename2(uint32 nr, const char *name)
{
	struct direntry *de = (struct direntry *)((dirblock_t *)res[nr])->entries;

	de->nlength = 2;
	memcpy(&de->startofname, name, 2);
}

/* the anodes of the entries of a block, as a text */
static const char *names(uint32 nr)
{
	static char text[4][100];
	static int n;
	char *t = text[n = (n + 1) & 3];
	c_dirblock_t b = { nr, check, (dirblock_t *)res[nr] };
	struct direntry *de;

	*t = 0;
	for (de = FIRSTENTRY(&b); de->next; de = NEXTENTRY(de))
		sprintf(t + strlen(t), "%u ", de->anode);
	return t;
}

static void set(uint32 nr, ULONG size, ULONG blocknr, ULONG next) { anodes[nr].clustersize = size; anodes[nr].blocknr = blocknr; anodes[nr].next = next; }

/* directory 10 in directory 5 with one block, 20, that is lost; the anodes 20 to 59 are files of one block, 60 to 63 empty */
static void fresh(void)
{
	int i;

	memset(res, 0, sizeof(res));
	memset(resused, 0, sizeof(resused));
	memset(anodes, 0, sizeof(anodes));
	for (i = 20; i < 60; i++)
		set(i, 1, 100 + i, 0);
	set(5, 1, 2, 0);
	set(10, 1, 20, 0);
	ss.lostdirs = NULL;
	ss.stage = syntax;
	ss.nbits = ss.lastpass = 0;
	root.datestamp = 10; root.firstreserved = ROOTBLOCK; root.lastreserved = LASTRES;
	unreadable = abortat = outside = 0;
	memset(databits, 0, sizeof(databits));
	ss.bitmap.data = NULL; ss.bitmapsays = false;
	ss.owned = NULL;
	bitmapat = 2; bitmapmode = check; bitmapreads = 0;
	mode = repair;
	aborting = false;
	volume.anodebitmap = &anodemap;
	nameddirty = dirty = false;
}

/* the reserved bitmap on the disk: these blocks are in use, up to a 0, all others free */
static void inuse(int nr, ...)
{
	static union { bitmapblock_t b; ULONG space[8]; } map;
	va_list list;

	memset(&map, 0xff, sizeof(map));
	va_start(list, nr);
	for (; nr; nr = va_arg(list, int))
		map.b.bitmap[(nr - ROOTBLOCK) / 32] &= ~(0x80000000U >> (nr - ROOTBLOCK) % 32);
	va_end(list);
	ss.committed = &map.b;
	ss.nbits = LASTRES + 1 - ROOTBLOCK;
}

/* directory 10 has a second block, 28, with an entry [there]: is the name [like] taken? */
static bool taken(const char *there, const char *like)
{
	uint8 space[MAX_ENTRYSIZE] = { 0 };
	struct direntry *de = (struct direntry *)space, *to = (struct direntry *)((dirblock_t *)res[28])->entries;

	fresh();
	set(10, 1, 20, 11); set(11, 1, 28, 0);
	block(20, 10, 10, 5, 23, 0); block(28, 10, 10, 5, 24, 0);
	resused[20] = resused[28] = true;
	to->nlength = strlen(there);
	memcpy(&to->startofname, there, to->nlength);
	to->next = (sizeof(struct direntry) + to->nlength) & ~1;
	NEXTENTRY(to)->next = 0;
	de->nlength = strlen(like);
	memcpy(&de->startofname, like, de->nlength);
	return NameTaken(10, de);
}

static bool filebehind;			/* behind the directory comes a file with the anodes 11 and 12 */

/* a pass: these anodes and blocks (numbers from 100 on) others have, up to a 0; then the directory [anodenr], and the end */
static error_t pass(uint32 anodenr, ...)
{
	static ULONG space[SIZEOF_RESBLOCK / 4];
	dirblock_t *db = (dirblock_t *)space;
	c_dirblock_t p = { 2, check, db };
	struct direntry de = { 0 };
	va_list list;
	error_t error;
	int nr;

	if (ss.stage == syntax)			/* as InitReservedBitmap() */
		memset(resused, 0, sizeof(resused));
	memset(anodeused, 0, sizeof(anodeused)); memset(dataused, 0, sizeof(dataused));
	va_start(list, anodenr);
	while ((nr = va_arg(list, int)))
		*(nr < NANODES ? &anodeused[nr] : &dataused[nr]) = true;
	va_end(list);
	removed = reported = replaced = doubles = cuts = 0;
	said[0] = 0;
	redosyntax = false;
	db->anodenr = 5;
	de.anode = dir.anodenr = anodenr;
	error = anodenr == ANODE_ROOTDIR ? RepairDir(NULL, NULL) : RepairDir(&de, &p);
	if (filebehind)
		AnodeUsed(11), AnodeUsed(12);
	RestoreDirs(false);
	return error;
}

int main(void)
{
	error_t r;

	/* copy 21 is the newest: 21 is another's now, 60 was deleted */
	fresh();
	block(22, 6, 10, 5, 20, 61, 0);
	block(21, 8, 10, 5, 20, 21, 60, 24, 0);
	r = pass(10, 21, 0);
	CHECK(r == e_none && anodes[10].blocknr == 21 && !strcmp(names(21), "20 24 ") && !strcmp(names(22), "20 61 ") && !anodes[10].next && redosyntax,
		"the newest copy: anode with block %u, entries %s(error %d)", anodes[10].blocknr, names(21), r);
	CHECK(reported == 1 && replaced == 1 && !removed && !strcmp(said, "Replaced block 20 with backup 21"), "said: %s (%d, %d, %d)", said, reported, replaced, removed);
	CHECK(!nameddirty, "the copy is on the disk before the anode names it");
	CHECK(FindLostDir(10, 5) && FindLostDir(10, 5)->older && !FindLostDir(10, 5)->waits && ss.lastpass == 1, "the directory had its turn, one more pass for those below it (%d)", ss.lastpass);
	r = pass(10, 21, 0);
	CHECK(ss.lastpass == 1, "no more passes when nothing waited (%d)", ss.lastpass);
	CHECK(r == e_none && !redosyntax && !reported && !replaced && anodeused[20] && anodeused[24] && !doubles, "the next pass finds it whole (error %d, %d)", r, reported);

	/* what is no copy of the block: newer than the rootblock, in use, of another parent, of another directory, unreadable, broken */
	fresh();
	block(21, 5, 10, 5, 20, 0);
	block(23, 11, 10, 5, 20, 0);
	block(25, 9, 10, 6, 20, 0);
	block(26, 9, 13, 5, 20, 0);
	block(27, 9, 10, 5, 20, 0); unreadable = 27;
	block(28, 9, 10, 5, 20, 0); res[28][offsetof(dirblock_t, entries)] |= 1;
	block(29, 9, 10, 5, 20, 0); ((dirblock_t *)res[29])->id = ABLKID;
	pass(10, 0);
	CHECK(anodes[10].blocknr == 21, "newer than the root, of others, unreadable, broken: not taken (block %u)", anodes[10].blocknr);
	fresh();
	block(LASTRES, 5, 10, 5, 20, 0);
	set(10, 1, 24, 11); set(11, 1, 20, 0);
	block(24, 9, 10, 5, 30, 0); uncounted = 30;
	pass(10, 0);
	uncounted = 0;
	CHECK(anodes[10].blocknr == 24 && anodes[11].blocknr == LASTRES, "a block in use is not a copy, the last reserved block can be one (%u, %u)", anodes[10].blocknr, anodes[11].blocknr);

	/* one entry of its own: with four of others it comes by its date, with five it is the last */
	fresh();
	block(21, 9, 10, 5, 20, 31, 32, 33, 34, 35, 0);
	block(22, 8, 10, 5, 20, 31, 32, 33, 34, 0);
	pass(10, 31, 32, 33, 34, 35, 0);
	CHECK(anodes[10].blocknr == 22 && !strcmp(names(22), "20 ") && !strcmp(names(21), "20 31 32 33 34 35 "), "mostly of others: passed over, unchanged (block %u, entries %s)", anodes[10].blocknr, names(22));

	/* a hard link; a file with its second anode or its last block in use; one with a chain that loops */
	fresh();
	set(40, 1, 140, 41); set(42, 5, 160, 0); set(43, 1, 170, 44); set(44, 1, 171, 43);
	set(31, 5, 10, 0); set(32, 5, 13, 0);		/* the anode of a link of this directory, of another one; 30 is that of a file */
	block(21, 9, 10, 5, -30, -31, -32, 40, 42, 43, 45, 0);
	pass(10, 41, 164, 0);
	CHECK(!strcmp(names(21), "31 43 45 "), "entries that are not all their own go: %s", names(21));
	/* a link alone is worth a copy, but not when it was settled that it goes */
	for (int settled = 0; settled < 2; settled++)
	{
		fresh();
		set(31, 5, 10, 0);
		block(20, 10, 10, 5, 23, 0); block(21, 8, 10, 5, -31, 23, 0);
		ss.owned = settled ? &anodemap : NULL;
		pass(10, 0);
		CHECK(RestoreDirs(true) == !settled && anodes[10].next == (settled ? 0 : 6) && !strcmp(names(21), settled ? "31 23 " : "31 "), "a lost link (%d): next %u, entries %s", settled, anodes[10].next, names(21));
	}
	fresh();
	block(21, 9, 10, 5, -30, 60, 0);
	pass(10, 0);
	CHECK(anodes[10].blocknr == 20 && !strcmp(names(21), "30 60 "), "a copy with nothing of its own is not taken (block %u)", anodes[10].blocknr);

	/* three blocks, the first is whole; copies: of the first, two of the second, one of the third */
	fresh();
	set(10, 1, 20, 11); set(11, 3, 28, 12); set(12, 1, 29, 0);
	block(20, 10, 10, 5, 40, 41, 0);
	block(21, 9, 10, 5, 40, 41, 60, 0);
	block(22, 8, 10, 5, 43, 44, 0);
	block(23, 7, 10, 5, 43, 0);
	block(24, 6, 10, 5, 45, 46, 0);
	r = pass(10, 0);
	CHECK(r == e_none && anodes[10].blocknr == 20 && anodes[11].blocknr == 22 && anodes[12].blocknr == 24 && anodes[11].clustersize == 1 && anodes[11].next == 12 && replaced == 2,
		"two of three blocks lost: each gets its copy (%u, %u, %u)", anodes[10].blocknr, anodes[11].blocknr, anodes[12].blocknr);

	/* no copy: the directory waits one pass and goes in the next */
	fresh();
	r = pass(10, 0);
	CHECK(r == e_none && redosyntax && !removed && !replaced && anodes[10].blocknr == 20 && anodeused[10], "no copy: the first pass leaves it (error %d)", r);
	r = pass(10, 0);
	CHECK(r == e_remove && removed == 1, "no copy: the second pass removes it (error %d, %d)", r, removed);
	fresh();
	set(10, 1, 20, 11); set(11, 1, 28, 0);
	block(20, 10, 10, 5, 40, 0);
	pass(10, 0);
	r = pass(10, 0);
	CHECK(r == e_none && removed == 1 && !anodes[10].next, "no copy of the second block: only that goes (error %d, next %u)", r, anodes[10].next);

	/* the root: its only block lost, a copy that was not in use, or nobody knows; then one that was */
	for (int bitmap = 0; bitmap < 3; bitmap++)
	{
		fresh();
		set(5, 1, 30, 0);
		block(21, 9, 5, 0, 20, 0);
		if (bitmap)
			inuse(2, bitmap == 2 ? 21 : 0, 0);
		r = pass(5, 0);
		CHECK(r == e_none && anodes[5].blocknr == (bitmap == 2 ? 21 : 30) && !removed, "the only block of the root (%d): block %u after the pass (error %d)", bitmap, anodes[5].blocknr, r);
		r = pass(5, 0);
		CHECK(r == (bitmap == 2 ? e_none : e_remove) && anodes[5].blocknr == (bitmap == 2 ? 21 : 30), "the only block of the root (%d): the next pass ends with error %d", bitmap, r);
	}
	/* The only block of the root lost, files have one block each. In the root of today are the directories 10 and 13 and file 25. Copy 22 knows file 24, deleted
	 * since, whose number is that of a file in 13 now, and directory 14, which is in 10 now. The newer copy 21 is from before a format: only 10 is in the root.
	 * Block 26 is of directory 16, deleted since, that no copy names
	 */
	filesize = 512;
	for (int bitmap = 0; bitmap < 2; bitmap++)
	{
		fresh();
		set(13, 1, 30, 0); set(14, 1, 27, 0);
		block(20, 10, 10, 5, 23, 114, 0); block(30, 10, 13, 5, 24, 0); block(27, 10, 14, 10, 26, 0);
		block(21, 9, 5, 0, 110, 141, 142, 0);
		block(22, 8, 5, 0, 24, 114, 110, 25, 113, 0);
		block(26, 3, 16, 5, 24, 0);
		if (bitmap)
			inuse(2, 20, 27, 30, 0);
		r = pass(5, 0);
		CHECK(r == e_none && anodes[5].blocknr == 22 && !anodes[5].next && !strcmp(names(22), "10 13 24 25 ") && replaced == 1 && !strcmp(said, "Replaced block 2 with backup 22"),
			"the only block of the root (%d): the newest copy that fits, directories first: block %u, entries %s, said: %s", bitmap, anodes[5].blocknr, names(22), said);
		CHECK(!strcmp(names(21), "10 41 42 ") && !outside && !nameddirty, "one from before a format stays as it is: %s(%d reads outside)", names(21), outside);
		r = pass(5, 0);
		CHECK(r == e_none && !redosyntax && !reported && anodeused[25] && anodeused[26], "the next pass finds the root (error %d, %d)", r, reported);
	}
	/* directory 15 is in the root as well: in no copy of it, only in one of directory 10, or in an older one than 22, which adds it */
	for (int copies = 0; copies < 2; copies++)
	{
		fresh();
		set(15, 1, LASTRES, 0);
		block(20, 10, 10, 5, 23, 0); block(LASTRES, 10, 15, 5, 24, 0);
		block(22, 8, 5, 0, 110, 25, 0);
		if (copies)
			block(23, 7, 5, 0, 110, 115, 0);
		else
			block(24, 7, 10, 5, 115, 0);
		r = pass(5, 0);
		if (copies)
			CHECK(r == e_none && anodes[5].blocknr == 22 && anodes[5].next == 6 && anodes[6].blocknr == 23 && !strcmp(names(23), "15 "),
				"a directory that only an older copy names comes from that (block %u, next %u, entries %s)", anodes[5].blocknr, anodes[5].next, names(23));
		else
		{
			CHECK(r == e_none && anodes[5].blocknr == 22 && !anodes[5].next && replaced == 2 && !strcmp(names(22), "10 25 ") && SearchInDir(10, 15) && anodes[15].blocknr == LASTRES,
				"no copy names all directories: the root gets the one that fits, the other directory is where a copy had it (block %u, %d)", anodes[5].blocknr, replaced);
		}
	}
	/* The files 40 and 41 have the blocks for their size, 42 has one block more, the anode 60 is empty now. An empty file, 63, and a link tell nothing. The
	 * directories 10 and 13 are in the root, the block of 14 is something else now. More of them have to fit than not
	 */
	{
		static const struct { int a[3]; bool taken; } t[] = {
			{ { 40, 41, 60 }, true }, { { 40, 41, 42 }, true }, { { 40, 60 }, false }, { { 40, 42 }, false }, { { 42 }, false }, { { 63 }, false }, { { 40, -61 }, true },
			{ { 110, 113 }, true }, { { 110, 114 }, false }
		};

		for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		{
			fresh();
			set(13, 1, 30, 0); set(14, 1, 27, 0); set(42, 2, 142, 0); set(63, 0, 0xffffffff, 0);
			if (t[i].a[0] > 100)
				block(20, 10, 10, 5, 23, 0);
			if (t[i].a[1] == 113)
				block(30, 10, 13, 5, 24, 0);
			block(27, 10, 14, 5, 26, 0); ((dirblock_t *)res[27])->id = ABLKID;
			block(22, 8, 5, 0, t[i].a[0], t[i].a[1], t[i].a[2], 0);
			r = pass(5, 0);
			CHECK(r == e_none && anodes[5].blocknr == (t[i].taken ? 22 : 2), "a root with %d %d %d: block %u", t[i].a[0], t[i].a[1], t[i].a[2], anodes[5].blocknr);
		}
	}
	/* a copy that does not fit becomes a further block of the root, but not of the empty one that REPAIR made for a lost root */
	for (int made = 0; made < 2; made++)
	{
		fresh();
		set(5, 1, 28, 0); set(42, 2, 142, 0);
		block(28, 10, 5, 0, 0); block(22, 8, 5, 0, 42, 0);
		ss.newroot = made;
		pass(5, 0);
		CHECK(RestoreDirs(true) == !made && anodes[5].next == (made ? 0 : 6), "an empty root (%d): next %u", made, anodes[5].next);
		ss.newroot = false;
	}
	/* when REPAIR gets the root without a block a second time, nothing changes */
	fresh();
	r = pass(5, 0);
	r = pass(5, 0);
	CHECK(r == e_remove && anodes[5].blocknr == 2, "no copy of the root: error %d, block %u", r, anodes[5].blocknr);
	filesize = 0;
	/* one of two blocks lost, and the first is it: the copy, though it was not in use */
	fresh();
	set(5, 1, 30, 11); set(11, 1, 31, 0);
	block(31, 9, 5, 0, 40, 0);
	block(21, 8, 5, 0, 40, 41, 0);
	inuse(2, 31, 0);
	r = pass(5, 0);
	CHECK(r == e_none && anodes[5].blocknr == 21 && !strcmp(names(21), "41 ") && anodes[11].blocknr == 31, "one of two blocks of the root: it gets its copy (%u, entries %s)", anodes[5].blocknr, names(21));
	/* an older block of the root: that of today takes its place, one that was not in use does not */
	for (int today = 1; today >= 0; today--)
	{
		fresh();
		set(5, 1, 30, 0);
		block(30, 6, 5, 0, 40, 0);
		block(today ? 22 : 23, 8, 5, 0, 40, 42, 0);
		block(21, 9, 5, 0, 40, 41, 0);
		inuse(2, 22, 0);
		r = pass(5, 0);
		CHECK(r == e_none && anodes[5].blocknr == (today ? 22 : 30), "an older block of the root, that of today %s: block %u", today ? "there" : "lost", anodes[5].blocknr);
	}
	/* a later stage, CHECK: nothing waits */
	fresh();
	block(21, 9, 10, 5, 20, 0);
	ss.stage = mainbitmap;
	r = pass(10, 0);
	CHECK(r == e_remove && removed == 1 && !ss.lostdirs, "nor any in a later stage (error %d)", r);
	fresh();
	block(21, 9, 10, 5, 20, 0);
	mode = check;
	r = pass(10, 0);
	CHECK(r == e_none && reported == 1 && !redosyntax && !ss.lostdirs && anodes[10].blocknr == 20, "CHECK reports it, no more (error %d, %d)", r, reported);

	/* without the bitmap of the anodes nothing tells what is free */
	fresh();
	block(21, 9, 10, 5, 20, 0);
	volume.anodebitmap = NULL;
	pass(10, 0);
	CHECK(anodes[10].blocknr == 20 && redosyntax && FindLostDir(10, 5)->waits && !ss.lastpass, "no anode bitmap: it waits on");
	volume.anodebitmap = &anodemap;
	pass(10, 0);
	CHECK(anodes[10].blocknr == 21, "and gets its copy in the next pass (block %u)", anodes[10].blocknr);

	/* an entry that names the second anode of directory 13: old copies of a directory 11 there must not take its block */
	fresh();
	set(13, 1, 30, 11); set(11, 1, 31, 0);
	block(30, 10, 13, 5, 40, 0); block(31, 10, 13, 5, 41, 0);
	block(21, 9, 11, 5, 20, 0);
	{
		c_dirblock_t p = { 2, check, calloc(1, SIZEOF_RESBLOCK) };
		struct direntry de = { 0 };

		p.data->anodenr = 5;
		pass(13, 0);
		de.anode = dir.anodenr = 11;
		r = RepairDir(&de, &p);
		RestoreDirs(false);
	}
	CHECK(anodes[11].blocknr == 31 && !anodes[11].next, "the anode of another directory stays (block %u, next %u)", anodes[11].blocknr, anodes[11].next);

	/* The anodes of 14 are from an older copy: they name the two blocks that 13 has by now. The blocks of 14 are 21 and 22 */
	fresh();
	set(13, 1, 30, 11); set(11, 1, 31, 0); set(14, 1, 30, 12); set(12, 1, 31, 0);
	block(2, 10, 5, 0, 113, 114, 0);
	block(30, 10, 13, 5, 40, 0); block(31, 10, 13, 5, 41, 0);
	block(21, 9, 14, 5, 25, 0); block(22, 8, 14, 5, 26, 0);
	pass(5, 0);
	CHECK(anodes[14].blocknr == 21 && anodes[12].blocknr == 22 && anodes[14].next == 12 && anodes[13].blocknr == 30 && anodes[11].blocknr == 31 && !anodes[11].next && !doubles,
		"the blocks of another directory are not its own: 14 has %u and %u, 13 has %u and %u", anodes[14].blocknr, anodes[12].blocknr, anodes[13].blocknr, anodes[11].blocknr);

	/* anode 10 is from an older copy and goes on with 11, which a file has by now: one that comes before the directory, or behind it.
	 * Copy 22 is for no lost block, it becomes one more, behind the only one of the directory
	 */
	for (int before = 0; before < 2; before++)
	{
		fresh();
		set(10, 1, 20, 11); set(11, 2, 150, 12); set(12, 1, 160, 0);
		block(21, 9, 10, 5, 20, 0); block(22, 8, 10, 5, 23, 0);
		inuse(2, 0);
		filebehind = !before;
		pass(10, before * 11, 12, 0);
		CHECK(anodes[10].blocknr == 21 && anodes[11].clustersize == 2 && anodes[11].blocknr == 150 && anodes[11].next == 12 && anodes[12].blocknr == 160 && !anodes[12].next && !doubles,
			"an anode that a file has by now stays the file's (%u: block %u, next %u, %d doubles)", before, anodes[11].blocknr, anodes[12].next, doubles);
		CHECK(anodes[10].next == 6 && anodes[6].blocknr == 22 && !anodes[6].next && removed == 2, "and leaves the chain of the directory (%u: next %u, %d removed)", before, anodes[10].next, removed);
		r = pass(10, before * 11, 12, 0);
		CHECK(r == e_none && !removed && !reported && anodeused[20] && anodeused[23] && !doubles, "the next pass finds it whole (%u: %d removed, %d doubles)", before, removed, doubles);
	}
	filebehind = false;

	/* The files 21 (block 121) and 23 (blocks 166 to 168, the last in another block of the bitmap) were deleted. Known; no reserved bitmap; the block of the
	 * bitmap is an older copy, a new one, not there
	 */
	for (int i = 0; i < 5; i++)
	{
		fresh();
		set(23, 3, 166, 0);
		block(21, 9, 10, 5, 20, 21, 22, 23, 24, 0);
		databits[(121 - 40) / 32] = 0x80000000U >> (121 - 40) % 32;
		databits[(168 - 40) / 32] = 0x80000000U >> (168 - 40) % 32;
		if (i != 1)
			inuse(2, 20, 0);
		bitmapat = i == 2 ? 30 : i == 4 ? 0 : 2;
		bitmapmode = i == 3 ? build : check;
		pass(10, 0);
		CHECK(anodes[10].blocknr == 21 && !strcmp(names(21), i ? "20 21 22 23 24 " : "20 22 24 "), "files whose blocks were free (%d): entries %s", i, names(21));
		CHECK(!i || !doubles, "(%d) %d doubles", i, doubles);
		CHECK(DataOfToday(120) == !i && !DataOfToday(121), "in use then, and known (%d): %d", i, DataOfToday(120));
		if (!i)
			CHECK(bitmapreads < 12, "a block of the bitmap is read once for the files in it (%d)", bitmapreads);
	}
	/* the soft links 21 to 23: two have an anode that a larger file got since */
	fresh();
	set(22, 2, 122, 0); set(23, 1, 124, 24);
	block(21, 9, 10, 5, 20, 21, 22, 23, 0);
	for (struct direntry *de = NEXTENTRY((struct direntry *)((dirblock_t *)res[21])->entries); de->next; de = NEXTENTRY(de))
		de->type = ST_SOFTLINK;
	pass(10, 0);
	CHECK(anodes[10].blocknr == 21 && !strcmp(names(21), "20 21 "), "a soft link has one block: entries %s", names(21));
	/* another anode goes on with 25: it is the end of a file without a name now, not the head of the one in the copy. Only when that chain does not come back to it */
	for (int loops = 0; loops < 2; loops++)
	{
		fresh();
		set(25, 1, 125, loops ? 25 : 0);
		block(21, 9, 10, 5, 20, 25, 0);
		tail = 25;
		pass(10, 0);
		CHECK(anodes[10].blocknr == 21 && !strcmp(names(21), loops ? "20 25 " : "20 ") && !ss.behind, "the end of another file (%d): entries %s", loops, names(21));
		tail = 0;
	}
	/* the directory 25 has the anode of a file, and the file 26 that of a directory: others have these numbers now. An anode from an older copy of its block does not tell */
	for (int older = 0; older < 2; older++)
	{
		fresh();
		set(26, 1, 28, 0);
		block(21, 9, 10, 5, 20, 125, 26, 0);
		inuse(2, 0);
		anodesat = older ? 3 : 2;
		pass(10, 0);
		CHECK(anodes[10].blocknr == 21 && !strcmp(names(21), older ? "20 25 26 " : "20 "), "anodes of the other kind, from an older copy %d: entries %s", older, names(21));
		anodesat = 2;
	}

	/* The anode of the directory that waits is that of a file of today nobody has found yet (0), or of an empty one (1): no copy of the directory goes there. It is
	 * the directory's and damaged when the data block was free then (2), or is another file's (3), or not known when the anode is from an older copy (4)
	 */
	for (int i = 0; i < 5; i++)
	{
		fresh();
		set(10, i == 1 ? 0 : 3, i == 1 ? 0xffffffff : 130, 0);
		block(21, 9, 10, 5, 20, 0);
		if (i == 2)
			databits[(130 - 40) / 32] = 0x80000000U >> (130 - 40) % 32;
		inuse(2, 0);
		anodesat = i == 4 ? 3 : 2;
		r = pass(10, i == 3 ? 130 : 0, 0);
		CHECK(anodes[10].blocknr == (i > 1 ? 21 : i ? 0xffffffff : 130) && !anodes[10].next, "the anode of a file (%d): block %u, next %u", i, anodes[10].blocknr, anodes[10].next);
		CHECK(r == (i > 1 ? e_none : e_remove) && anodeused[10] == (i > 1), "the entry goes at once and does not count the anode (%d): error %d, counted %d", i, r, anodeused[10]);
		CHECK(anodes[6].blocknr == (i == 4 ? 130 : 0), "what the anode had goes on under another number only when it is of today and nobody has it (%d): block %u", i, anodes[6].blocknr);
		anodesat = 2;
	}
	/* a block of the directory is in use: that anode is from an older copy of its block, a write got lost, or damaged (0). It is the file's when the block of the directory
	 * was free (1) or is another directory's (2)
	 */
	for (int i = 0; i < 3; i++)
	{
		fresh();
		set(10, 3, 130, 0);
		block(21, 9, i == 2 ? 11 : 10, 5, 20, 0);
		inuse(2, i == 1 ? 0 : 21, 0);
		r = pass(10, 0);
		CHECK(anodes[10].blocknr == (i ? 130 : 21) && r == (i ? e_remove : e_none), "a data block in the anode of a directory (%d): it names block %u, error %d", i, anodes[10].blocknr, r);
		CHECK(i ? !anodes[6].blocknr : anodes[6].clustersize == 3 && anodes[6].blocknr == 130 && !nameddirty, "a file that lost its name goes on under another number (%d): %u blocks from %u", i, anodes[6].clustersize, anodes[6].blocknr);
	}
	/* no file has the anode of the root: the number of its block is damaged, the block is in use */
	fresh();
	set(5, 1, 130, 0);
	block(21, 9, 5, 0, 20, 0);
	inuse(2, 21, 0);
	pass(5, 0);
	CHECK(anodes[5].blocknr == 21, "the root directory with the anode of a file: block %u", anodes[5].blocknr);
	/* a file that came before the entry of the directory has it: the entry goes, and no copy comes */
	fresh();
	set(10, 3, 130, 0);
	block(21, 9, 10, 5, 20, 0);
	inuse(2, 0);
	r = pass(10, 10, 130, 0);
	CHECK(r == e_remove && anodes[10].blocknr == 130, "the anode of a file found before (error %d): block %u", r, anodes[10].blocknr);
	/* that file has 14: a newer date does not save the entry (0). An anode from an older copy does not tell, then it does (1) */
	for (int i = 0; i < 2; i++)
	{
		fresh();
		set(14, 3, 130, 0);
		inuse(2, 0);
		anodesat = i ? 3 : 2; waited = 0;
		r = pass(14, 14, 130, 0);
		CHECK(r == (i ? e_none : e_remove) && waited == (i ? 2 : 0), "a newer entry with the anode of a file found before, that anode from an older copy %d: error %d, waited %u", i, r, waited);
		anodesat = 2;
	}
	/* Directory 14 has lost its entry: the one with the anode of a file, found before (0) or not (1), gets it. Not in CHECK (2), in a later stage (3), or when the anode is from an older copy (4) */
	for (int i = 0; i < 5; i++)
	{
		fresh();
		set(10, 3, 130, 0); set(14, 1, 27, 0);
		block(27, 8, 14, 5, 26, 0);
		inuse(2, 27, 0);
		lostentry = 14;
		mode = i == 2 ? check : repair;
		ss.stage = i == 3 ? mainbitmap : syntax;
		anodesat = i == 4 ? 3 : 2;
		pass(10, i ? 0 : 10, 130, 0);
		CHECK(dir.anodenr == (i < 2 ? 14 : 10) && anodeused[14] == (i < 2) && anodeused[26] == (i < 2) && (i > 1 || (anodes[10].blocknr == 130 && anodeused[10] == !i)),
			"a directory with the anode of a file, another one here has no entry (%d): it has %u now", i, dir.anodenr);
		lostentry = 0; anodesat = 2;
	}
	/* the same for its second anode: it goes out of the chain, unchanged, and the copy gets another one */
	fresh();
	set(10, 1, 20, 11); set(11, 2, 130, 0);
	block(20, 10, 10, 5, 23, 0); block(21, 9, 10, 5, 24, 0);
	inuse(2, 20, 0);
	pass(10, 0);
	CHECK(anodes[11].blocknr == 130 && anodes[11].clustersize == 2 && !anodes[11].next && anodes[10].next != 11 && anodes[anodes[10].next].blocknr == 21,
		"the second anode of a directory is a file's: it names %u, the copy has %u", anodes[11].blocknr, anodes[10].next);

	/* the last block of the reserved area has no bit in it */
	fresh();
	set(14, 1, LASTRES, 0);
	block(20, 10, 10, 5, 23, 0); block(LASTRES, 10, 14, 10, 26, 0);
	block(21, 8, 10, 5, 114, 0);
	inuse(2, 20, LASTRES, 0);
	memset(databits, 0xff, sizeof(databits));
	databits[(126 - 40) / 32] = 0;
	pass(10, 0);
	CHECK(RestoreDirs(true) && anodes[10].next == 6 && !strcmp(names(21), "14 "), "a directory has no blocks in that bitmap (next %u, entries %s)", anodes[10].next, names(21));

	/* Directory 14 is in 10, its anode is empty, its block 27 whole. The block 21 of 10 was in use at the last write, then 14 lost its anode; it was free, or that
	 * is not known: 14 was deleted
	 */
	for (int i = 0; i < 3; i++)
	{
		fresh();
		block(21, 9, 10, 5, 23, 114, 0); block(27, 8, 14, 10, 26, 0);
		if (i < 2)
			inuse(2, 27, i ? 0 : 21, 0);
		pass(10, 0);
		CHECK(anodes[10].blocknr == 21 && !strcmp(names(21), i ? "23 " : "23 14 ") && anodes[14].blocknr == (i ? 0 : 27) && anodeused[26] == !i && ss.lastpass == 1,
			"a directory without its anode (%d): entries %s, its block %u", i, names(21), anodes[14].blocknr);
		CHECK(FindLostDir(10, 5)->older == !!i, "its files are of today (%d)", i);
	}
	/* Block 22 of today, or an older copy: others have its only file; it has five files of others and one more, and 21 is an older copy; its file goes when it is checked */
	for (int i = 0; i < 2; i++)
	{
		fresh();
		block(22, 7, 10, 5, 31, 0);
		inuse(2, i ? 0 : 22, 0);
		pass(10, 31, 0);
		CHECK(anodes[10].blocknr == (i ? 20 : 22) && !strcmp(names(22), "31 "), "a lost block without free files (%d): the directory has block %u, entries %s", i, anodes[10].blocknr, names(22));
		fresh();
		block(20, 10, 10, 5, 23, 0); block(22, 7, 10, 5, 31, 0);
		inuse(2, 20, i ? 0 : 22, 0);
		pass(10, 31, 0);
		CHECK(!RestoreDirs(true) && !anodes[10].next, "the directory lost no block (%d): none is added (%u)", i, anodes[10].next);
		fresh();
		block(22, 7, 10, 5, 25, 31, 32, 33, 34, 35, 0); block(21, 6, 10, 5, 26, 0);
		inuse(2, i ? 0 : 22, 0);
		pass(10, 31, 32, 33, 34, 35, 0);
		CHECK(anodes[10].blocknr == (i ? 21 : 22) && anodes[anodes[10].next].blocknr == (i ? 22 : 21), "mostly of others (%d): block %u comes first", i, anodes[10].blocknr);
		fresh();
		block(22, 7, 10, 5, 25, 0);
		inuse(2, i ? 0 : 22, 0);
		refused = 25;
		pass(10, 0);
		CHECK(anodes[10].blocknr == (i ? 20 : 22) && !*names(22), "nothing left (%d): the directory has block %u, entries %s", i, anodes[10].blocknr, names(22));
		refused = 0;
	}
	fresh();
	block(21, 9, 10, 5, 26, 0); block(22, 7, 10, 5, 25, 0);
	inuse(2, 22, 0);
	pass(10, 0);
	CHECK(anodes[10].blocknr == 21 && anodes[6].blocknr == 22 && FindLostDir(10, 5)->older, "an older copy with a newer date comes first, the directory has older entries then (%u, %u)", anodes[10].blocknr, anodes[6].blocknr);

	/* another entry claims the anode of 10 too: it gets no copy before that is decided, then it waits anew. 13 is not concerned */
	fresh();
	{
		struct twice two = { NULL, 10, 9, 1 };

		set(13, 1, 30, 0);
		block(21, 8, 10, 5, 25, 0); block(31, 8, 13, 5, 26, 0); block(2, 10, 5, 0, 110, 113, 0);
		ss.twice = &two; ss.pass = 1;
		pass(5, 0);
		CHECK(anodes[10].blocknr == 20 && !anodes[10].next && !anodeused[25] && !FindLostDir(10, 5) && anodes[13].blocknr == 31 && FindLostDir(13, 5) && !FindLostDir(13, 5)->waits,
			"a directory whose anode somebody else claims waits (block %u), the other one gets block %u", anodes[10].blocknr, anodes[13].blocknr);
		ss.pass = 2;
		pass(5, 0);
		CHECK(anodes[10].blocknr == 21 && anodeused[25] && !FindLostDir(10, 5)->waits, "in the next pass it gets its copy (block %u)", anodes[10].blocknr);
		ss.twice = NULL; ss.pass = 0;
	}

	/* two anodes of the directory name the same block: the second goes, the entries stay */
	fresh();
	set(10, 1, 20, 11); set(11, 1, 20, 0);
	block(20, 9, 10, 5, 23, 24, 0);
	pass(10, 0);
	CHECK(!doubles && !strcmp(names(20), "23 24 "), "a block that two anodes name is checked once (%d doubles), and has no name twice (%s)", doubles, names(20));
	r = pass(10, 0);
	CHECK(r == e_none && removed == 1 && anodes[10].blocknr == 20 && !anodes[10].next && anodeused[23] && anodeused[24] && !doubles && !redosyntax,
		"the second of them goes in the next pass (error %d, next %u, %d doubles)", r, anodes[10].next, doubles);
	/* in a later stage all blocks are in use already */
	fresh();
	block(20, 9, 10, 5, 23, 0);
	resused[20] = true;
	ss.stage = mainbitmap;
	r = pass(10, 0);
	CHECK(r == e_none && !removed && !reported && anodeused[23], "a whole directory in a later stage (error %d, %d removed)", r, removed);

	/* the anode names an older block, 20: file 30 was moved away since, file 32 and link 36 are new. 21 is the block of today */
	for (int bitmap = 1; bitmap >= 0; bitmap--)
	{
		fresh();
		set(35, 5, 10, 0); set(36, 5, 10, 0);
		block(20, 7, 10, 5, 30, 31, -35, 0);
		block(21, 9, 10, 5, 31, 32, -35, -36, 0);
		block(22, 6, 10, 5, 31, 60, 0);
		if (bitmap)
			inuse(2, 21, 0);
		r = pass(10, 30, 0);
		if (bitmap)
			CHECK(r == e_none && anodes[10].blocknr == 21 && !strcmp(names(21), "31 32 35 36 ") && redosyntax && !doubles && !strcmp(said, "Replaced block 20 with backup 21"),
				"an older block: that of today takes its place, with all links (block %u, entries %s, %d doubles)", anodes[10].blocknr, names(21), doubles);
		else
			CHECK(r == e_none && anodes[10].blocknr == 20 && !ss.lostdirs, "without the bitmap the block named stays (block %u)", anodes[10].blocknr);
	}
	fresh();
	set(10, 1, 20, 11); set(11, 1, 28, 0);
	block(20, 6, 10, 5, 40, 0); block(28, 5, 10, 5, 43, 0);
	block(21, 4, 10, 5, 40, 60, 0); block(22, 8, 10, 5, 43, 44, 0);
	inuse(2, 20, 22, 0);
	r = pass(10, 0);
	CHECK(r == e_none && anodes[10].blocknr == 20 && anodes[11].blocknr == 22 && replaced == 1,
		"of two blocks the second is an older one: only that is replaced (%u, %u)", anodes[10].blocknr, anodes[11].blocknr);
	r = pass(10, 0);
	CHECK(r == e_none && !redosyntax && anodeused[40] && anodeused[43] && anodeused[44] && !doubles, "the next pass finds it whole (error %d)", r);
	fresh();
	block(20, 7, 10, 5, 30, 31, 0);
	inuse(2, 0);
	r = pass(10, 30, 0);
	CHECK(r == e_none && anodes[10].blocknr == 20 && !strcmp(names(20), "31 ") && !doubles, "that of today is lost: the older one stays, without what others have (entries %s)", names(20));
	/* a wrong bitmap: the block of today is free in it, an older one in use */
	fresh();
	set(35, 5, 10, 0);
	block(20, 9, 10, 5, 31, 32, -35, 0);
	block(21, 7, 10, 5, 30, 31, -35, 0);
	inuse(2, 21, 0);
	r = pass(10, 30, 0);
	CHECK(r == e_none && anodes[10].blocknr == 20 && !strcmp(names(20), "31 32 35 ") && replaced == 1 && !*said, "a wrong bitmap: nothing is lost (block %u, entries %s, said: %s)", anodes[10].blocknr, names(20), said);
	r = pass(10, 30, 0);
	CHECK(r == e_none && !redosyntax && !reported && anodeused[31] && anodeused[32] && anodeused[35], "and the directory does not wait again (error %d, %d)", r, reported);

	/* CTRL-C in the search */
	fresh();
	block(21, 9, 10, 5, 20, 0);
	abortat = 25;
	pass(10, 0);
	CHECK(anodes[10].blocknr == 20 && !replaced && FindLostDir(10, 5)->waits, "CTRL-C in the search: nothing changed");

	/* directory 10 has two blocks of today that lost the entries of 25 and 26: the newest copy knows one of them, the one before both. Anode 6 is an empty file's */
	fresh();
	set(10, 1, 20, 11); set(11, 1, 28, 0);
	block(20, 10, 10, 5, 23, -30, 0); block(28, 9, 10, 5, 24, 0);
	block(21, 8, 10, 5, 23, -30, 25, 60, -31, 32, 0);
	block(22, 7, 10, 5, 24, 25, 26, 0);
	pass(10, 6, 32, 0);
	CHECK(!redosyntax && RestoreDirs(true) && redosyntax && replaced == 2 && !*said && cuts == 2 && ss.lastpass == 1, "entries lost: two copies taken, one more pass (%d, %d, %d)", replaced, cuts, ss.lastpass);
	CHECK(anodes[10].next == 11 && anodes[11].blocknr == 28 && anodes[11].next == 7 && anodes[7].blocknr == 21 && anodes[7].clustersize == 1 && anodes[7].next == 8 && anodes[8].blocknr == 22 && !anodes[8].next,
		"they are the blocks at the end of the directory, the newest first (%u -> %u, %u -> %u)", anodes[11].next, anodes[7].blocknr, anodes[7].next, anodes[8].blocknr);
	CHECK(!strcmp(names(21), "25 ") && !strcmp(names(22), "26 ") && !strcmp(names(20), "23 30 "), "only with what nobody had: %s, %s", names(21), names(22));
	CHECK(!nameddirty, "the copy and its anode are on the disk before the directory names them");
	r = pass(10, 6, 32, 0);
	CHECK(r == e_none && !redosyntax && !reported && anodeused[25] && anodeused[26] && anodeused[8] && !doubles && FindLostDir(10, 5)->older, "the next pass finds them (error %d, %d)", r, reported);
	CHECK(!RestoreDirs(true) && !redosyntax && !anodes[8].next && ss.lastpass == 1, "and there is no more to find (%d)", ss.lastpass);

	/* 21 is from before a format, with a newer date: five files of others. In 22 as many are the directory's own */
	for (int both = 1; both >= 0; both--)
	{
		fresh();
		block(20, 10, 10, 5, 23, 24, 27, 28, 29, 0);
		block(21, 9, 10, 5, 25, 31, 32, 33, 34, 35, 0);
		if (both)
			block(22, 7, 10, 5, 23, 24, 25, 27, 28, 29, 0);
		pass(10, 31, 32, 33, 34, 35, 0);
		builds = 0;
		CHECK(RestoreDirs(true) && anodes[10].next == 6 && anodes[6].blocknr == (both ? 22 : 21) && !anodes[6].next && !strcmp(names(both ? 22 : 21), "25 "),
			"a copy from before a format %s: block %u", both ? "comes last" : "is better than none", anodes[6].blocknr);
		CHECK(builds == 1, "the directory is read once for all copies of its blocks (%d)", builds);
	}
	/* directory 14 has five of the entries in its copy 22, nobody 26, that an older copy of 10 has too: the newer copy is as good as those of 10 */
	fresh();
	set(14, 1, 27, 0);
	block(20, 10, 10, 5, 23, 24, 0); block(27, 10, 14, 5, 28, 31, 32, 33, 34, 35, 0);
	block(21, 9, 10, 5, 25, 23, 24, 0); block(22, 8, 14, 5, 26, 31, 32, 33, 34, 35, 0); block(29, 7, 10, 5, 26, 23, 0);
	pass(10, 28, 31, 32, 33, 34, 35, 14, 0);
	resused[27] = true;
	RestoreDirs(true);
	CHECK(!strcmp(names(22), "26 ") && anodes[14].next, "each directory counts what it has itself: 22 keeps %s, 29 has %s", names(22), names(29));

	/* of a deleted directory, of 10 when it was elsewhere, of a number that is a file's now, of one whose anode names a block of 10, of 14 that this pass did not come to; a link */
	fresh();
	set(13, 1, 20, 0); set(14, 1, 27, 0);
	block(20, 10, 10, 5, 23, 40, 0); block(27, 10, 14, 5, 60, 0);
	block(21, 8, 12, 5, 25, 0); block(22, 8, 10, 6, 25, 0); block(23, 8, 40, 5, 25, 0); block(24, 8, 13, 5, 25, 0); block(28, 8, 14, 5, 25, 0); block(26, 8, 10, 5, 23, -30, 0);
	pass(10, 0);
	CHECK(!RestoreDirs(true) && !anodes[10].next && !anodeused[25] && !ss.lostdirs && !ss.lastpass && !replaced && !outside,
		"no copy of a directory of today: nothing changes (next %u, %d, %d reads outside)", anodes[10].next, replaced, outside);

	/* the directories 10 and 13 in the root; 25 was a file of 10 once, its number is that of a file of 13 now: the newer copy has it, also when 10 lost a block */
	for (int lost = 0; lost < 2; lost++)
	{
		fresh();
		set(13, 1, 30, 0);
		block(2, 10, 5, 0, 110, 113, 0);
		block(30, 10, 13, 5, 24, 0);
		if (!lost)
			block(20, 10, 10, 5, 23, 0);
		block(21, 7, 10, 5, 25, 0); block(31, 9, 13, 5, 25, 26, 0);
		pass(5, 0);
		CHECK((lost || RestoreDirs(true)) && anodes[13].next == 6 && anodes[6].blocknr == 31 && !strcmp(names(31), "25 26 ") && anodes[10].blocknr == 20 && !anodes[10].next && !strcmp(names(21), "25 ") && !doubles,
			"the newest entry is the right one, in any directory (%d): 13 has block %u with %s, 10 the block %u and %u", lost, anodes[6].blocknr, names(31), anodes[10].blocknr, anodes[10].next);
	}
	/* the entry of directory 14, with file 25, comes back to 10 with copy 21. Newer than that is a copy of 14, with file 26. Copy 32 of 13 is older than both and names 25 and 26:
	 * they are of 14 by now. The block 27 of 14 is whole, or lost: then copy 28 takes its place
	 */
	for (int lost = 0; lost < 2; lost++)
	{
		fresh();
		set(13, 1, 30, 0); set(14, 1, 27, 0);
		block(2, 10, 5, 0, 110, 113, 0);
		block(20, 10, 10, 5, 23, 0); block(30, 10, 13, 5, 24, 0);
		if (!lost)
			block(27, 10, 14, 10, 25, 0);
		block(21, 8, 10, 5, 114, 0); block(28, 9, 14, 10, 25, 26, 0); block(32, 7, 13, 5, 25, 26, 0);
		pass(5, 0);
		CHECK(RestoreDirs(true) && anodes[10].next == 6 && anodes[6].blocknr == 21 && !strcmp(names(21), "14 ") && !anodes[13].next && !doubles,
			"a directory comes back with all in it (%d): 10 has block %u, 13 the block %u", lost, anodes[6].blocknr, anodes[13].next);
		if (lost)
			CHECK(anodes[14].blocknr == 28 && !anodes[14].next && !strcmp(names(28), "25 26 "), "its lost block too (block %u, entries %s)", anodes[14].blocknr, names(28));
		else
			CHECK(anodes[14].blocknr == 27 && anodes[14].next == 7 && anodes[7].blocknr == 28 && !strcmp(names(28), "26 "), "and gets its own copy before an older one of another (next %u, entries %s)", anodes[14].next, names(28));
		CHECK(!FindLostDir(14, 10)->waits && ss.lastpass == 1, "in one go (%d)", ss.lastpass);
	}
	/* directory 14 was in 10 (copy 21) and is in 15 now (block 28). 15 comes back with the even older copy 22 of 10: its entry for 14 waits. Without copies 10 lost
	 * a block (29) and has an entry for both: the second one for 14 waits, too
	 */
	for (int copies = 0; copies < 2; copies++)
	{
		fresh();
		set(14, 1, 27, 0); set(15, 1, 28, 0);
		block(27, 10, 14, 15, 25, 0); block(28, 10, 15, 10, 114, 26, 0);
		if (copies)
			block(21, 8, 10, 5, 114, 0), block(22, 6, 10, 5, 115, 0);
		else
			set(10, 1, 29, 11), set(11, 1, 20, 0), block(20, 10, 10, 5, 114, 115, 0);
		waited = 0;
		pass(10, 0);
		CHECK(anodes[10].blocknr == (copies ? 21 : 29) && anodeused[25] && anodeused[26] && waited == 28 && doubles == !copies,
			"a directory that was moved since (%d): the entry of today waits (block %u, %d doubles)", copies, waited, doubles);
	}
	/* the block 27 of 14 is in use from then on, also when the check leaves an entry of it out */
	fresh();
	set(14, 1, 27, 0);
	block(20, 10, 10, 5, 23, 0); block(27, 10, 14, 10, 25, 26, 0);
	block(21, 8, 10, 5, 114, 0);
	uncounted = 25;
	pass(10, 0);
	CHECK(RestoreDirs(true) && replaced == 1 && !anodes[14].next && !strcmp(names(27), "25 26 "), "the block of a directory that came back is no copy any more (next %u, entries %s)", anodes[14].next, names(27));
	uncounted = 0;
	/* the anode of a new block is in use: 6 in the older copy 22 was a file; and so is that of a lost one, 11 */
	for (int lost = 0; lost < 2; lost++)
	{
		fresh();
		set(10, 1, 20, lost ? 11 : 0); set(11, lost, 28, 0);
		block(20, 10, 10, 5, 23, 0);
		block(21, 8, 10, 5, 25, 0); block(22, 7, 10, 5, lost ? 11 : 6, 26, 0);
		pass(10, 0);
		CHECK((lost || RestoreDirs(true)) && anodes[lost ? 11 : 6].blocknr == 21 && !strcmp(names(22), "26 ") && !doubles, "no entry gets the anode of another block (%d): entries %s", lost, names(22));
	}
	/* a directory that comes back with a lost block, without a copy of that: it goes in the next pass */
	fresh();
	block(20, 10, 10, 5, 23, 0);
	block(21, 8, 10, 5, 125, 0);
	set(25, 1, 26, 0);
	pass(10, 0);
	CHECK(RestoreDirs(true) && anodes[10].next == 6 && FindLostDir(25, 10) && !FindLostDir(25, 10)->waits, "a directory that comes back without its block had its turn");
	/* a copy of which the check leaves nothing is no block of the directory: the whole one 20 gets none, the lost one the next copy */
	for (int lost = 0; lost < 2; lost++)
	{
		fresh();
		if (!lost)
			block(20, 10, 10, 5, 23, 0);
		block(21, 8, 10, 5, 25, 0);
		if (lost)
			block(22, 7, 10, 5, 26, 0);
		refused = 25;
		pass(10, 0);
		CHECK((lost || RestoreDirs(true)) && replaced == lost && anodes[10].blocknr == (lost ? 22 : 20) && !anodes[10].next, "a copy with nothing left (%d): block %u, next %u", lost, anodes[10].blocknr, anodes[10].next);
		pass(10, 0);
		CHECK(!RestoreDirs(true) && !replaced && anodes[10].blocknr == (lost ? 22 : 20), "it is not taken again (%d)", lost);
		refused = 0;
	}
	/* the anode it would have got is for the next copy */
	fresh();
	block(20, 10, 10, 5, 23, 0); block(21, 8, 10, 5, 25, 0); block(22, 7, 10, 5, 26, 0);
	refused = 25;
	pass(10, 0);
	CHECK(RestoreDirs(true) && anodes[10].next == 6 && anodes[6].blocknr == 22, "the copy behind one with nothing left: next %u, block %u", anodes[10].next, anodes[6].blocknr);
	refused = 0;
	/* without an empty anode the search for one goes over all anodes once, not for each copy */
	{
		int one = 0;

		for (int n = 1; n <= 3; n++)
		{
			fresh();
			for (int i = 6; i < NANODES; i++)
				if (!anodes[i].blocknr)
					set(i, 1, 1, 0);
			block(20, 10, 10, 5, 23, 0);
			for (int i = 0; i < n; i++)
				block(21 + i, 8 - i, 10, 5, 25 + i, 0);
			pass(10, 0);
			lookups = 0;
			CHECK(!RestoreDirs(true) && lookups > NANODES / 2 && lookups < 2 * NANODES, "%d copies, no empty anode: nothing changes (%d lookups)", n, lookups);
			one = n == 1 ? lookups : one;
			CHECK(lookups - one < NANODES / 2, "%d copies: %d lookups, one copy: %d", n, lookups, one);
		}
	}
	/* the root directory; without an empty anode */
	for (int full = 0; full < 2; full++)
	{
		fresh();
		block(2, 10, 5, 0, 23, 0);
		block(21, 8, 5, 0, 23, 25, 0);
		for (int i = 6; full && i < NANODES; i++)
			if (!anodes[i].blocknr)
				set(i, 1, 1, 0);
		pass(5, 0);
		CHECK(RestoreDirs(true) == !full && anodes[5].next == (full ? 0 : 6) && anodeused[25] == !full, "the root directory, %s empty anode: next %u", full ? "without an" : "an", anodes[5].next);
		CHECK(!strcmp(names(21), full ? "23 25 " : "25 "), "the root directory, %s empty anode: entries %s", full ? "without an" : "an", names(21));
	}

	/* The older copy 21 has file 25 with the name of file 23 of today, in other letters, and file 26; the even older one 22 has file 27 with the name of 26 and that
	 * of a file in the lost block 28, which does not count. Then 21 has only 25
	 */
	for (int i = 0; i < 2; i++)
	{
		fresh();
		set(10, 1, 20, 11); set(11, 1, 28, 0);
		block(20, 10, 10, 5, 23, 0);
		block(21, 8, 10, 5, 25, i ? 0 : 26, 0); rename1(21, 'a' + 23);
		block(22, 7, 10, 5, 27, 0); rename1(22, 'A' + 26);
		block(28, 5, 10, 5, 30, 0); rename1(28, 'A' + 26);
		inuse(2, 20, 0);
		pass(10, 30, 0);
		CHECK(anodes[10].blocknr == 20 && anodes[11].blocknr == (i ? 22 : 21) && !anodes[11].next && !strcmp(names(i ? 22 : 21), i ? "27 " : "26 "),
			"a name that the directory has is not taken (%d): block %u, entries %s, next %u", i, anodes[11].blocknr, names(anodes[11].blocknr), anodes[11].next);
	}

	/* directory 10 has the blocks 20, 28 and 29; the file 25, the first one in 28, has the name of 24, the second one in 20, in other letters. Block 20 is from day 8. Which of them goes */
	{
		static const struct { int mode; ULONG date; const char *first, *second; } t[] = {
			{ repair, 9, "23 ", "25 26 " }, { repair, 7, "23 24 ", "26 " }, { repair, 8, "23 24 ", "26 " }, { repair, 11, "23 24 ", "26 " }, { check, 9, "23 24 ", "25 26 " } };

		for (unsigned i = 0; i < 5; i++)
		{
			fresh();
			set(10, 1, 20, 11); set(11, 1, 28, 12); set(12, 1, 29, 0);
			block(20, 8, 10, 5, 23, 24, 0); block(28, t[i].date, 10, 5, 25, 26, 0); rename1(28, 'a' + 24); block(29, 10, 10, 5, 27, 0);
			mode = t[i].mode;
			twins = 0;
			pass(10, 0);
			CHECK(twins == 1 && !strcmp(names(20), t[i].first) && !strcmp(names(28), t[i].second) && !strcmp(names(29), "27 ") && ss.lastpass == (mode == repair) && redosyntax == (mode == repair),
				"two files with one name (%u): %d found, %s, %s, %s, one more pass %d", i, twins, names(20), names(28), names(29), ss.lastpass);
		}
		/* two names with the same hash; the same name in a block that waits for its older copy, that one is not looked at */
		for (int i = 0; i < 2; i++)
		{
			fresh();
			set(10, 1, 20, 11); set(11, 1, 28, 0);
			spare = 2;
			block(20, 8, 10, 5, 23, 24, 0); block(28, 9, 10, 5, 25, 26, 0);
			spare = 0;
			rename2(20, "AZ"); rename2(28, i ? "AZ" : "B;");
			if (i)
				inuse(2, 20, 0);
			twins = 0;
			pass(10, 25, 26, 0);
			CHECK(!twins && !strcmp(names(20), "23 24 ") && !strcmp(names(28), "25 26 "), "no two files with one name (%d): %d found, %s, %s", i, twins, names(20), names(28));
		}
		/* a later stage does not look; CHECK ends in a chain that loops, and at a name that runs out of its block */
		fresh();
		set(10, 1, 20, 11); set(11, 1, 28, 10);
		block(20, 8, 10, 5, 23, 0); block(28, 9, 10, 5, 23, 0);
		mode = check;
		twins = 0;
		pass(10, 0);
		CHECK(!twins, "CHECK, a chain that loops");
		set(11, 1, 28, 0);
		ss.stage = mainbitmap;
		pass(10, 0);
		CHECK(!twins, "a later stage");
		ss.stage = syntax;
		((struct direntry *)((dirblock_t *)res[20])->entries)->nlength = ((struct direntry *)((dirblock_t *)res[28])->entries)->nlength = 255;
		pass(10, 0);
		CHECK(!twins, "CHECK, names longer than their entries");
		((struct direntry *)((dirblock_t *)res[20])->entries)->nlength = ((struct direntry *)((dirblock_t *)res[28])->entries)->nlength = 1;
		pass(10, 0);
		CHECK(twins == 1, "CHECK finds it");
	}

	/* names as the handler compares them (intltoupper), and only of blocks that this pass found */
	{
		static const char *const same[][2] = { { "Disk.info", "dISK.INFO" }, { "a", "A" }, { "Z", "z" }, { "\xe0", "\xc0" }, { "\xd6", "\xf6" }, { "\xf8", "\xd8" }, { "\xfe", "\xde" }, { "\xff", "\xff" } };
		static const char *const other[][2] = { { "@", "`" }, { "[", "{" }, { "\xf7", "\xd7" }, { "\xff", "\xdf" }, { "ab", "abc" }, { "abc", "ab" }, { "abc", "abd" }, { "bbc", "abc" } };
		char hundred[101], fewer[69];
		struct direntry de = { 0 };

		for (unsigned i = 0; i < 8; i++)
			CHECK(taken(same[i][0], same[i][1]) && !taken(other[i][0], other[i][1]), "names %u: the same, and others", i);
		memset(hundred, 'n', 100); hundred[100] = 0;
		memcpy(fewer, hundred, 68); fewer[68] = 0;
		CHECK(taken(hundred, hundred) && !taken(hundred, fewer), "100 characters, and the first 68 of them");
		de.nlength = 1; de.startofname = 'A' + 23;
		CHECK(NameTaken(10, &de), "a name in the first block");
		taken("q", "q");
		de.startofname = 'q';
		resused[28] = false;
		CHECK(!NameTaken(10, &de), "a block that this pass did not find");
		resused[28] = true; ((dirblock_t *)res[28])->anodenr = 13;
		CHECK(!NameTaken(10, &de), "a block of another directory");
		((dirblock_t *)res[28])->anodenr = 10; ((dirblock_t *)res[28])->id = ABLKID;
		CHECK(!NameTaken(10, &de), "a block that is no directory block");
		((dirblock_t *)res[28])->id = DBLKID; unreadable = 28;
		CHECK(!NameTaken(10, &de), "a block that cannot be read");
		unreadable = 20;
		CHECK(NameTaken(10, &de), "behind one that cannot be read");
	}

	/* CTRL-C in this search */
	fresh();
	block(20, 10, 10, 5, 23, 0); block(21, 8, 10, 5, 25, 0);
	pass(10, 0);
	abortat = 25;
	CHECK(!RestoreDirs(true) && aborting && !anodes[10].next && !anodeused[25], "CTRL-C in the search for entries: nothing changed (next %u)", anodes[10].next);

	if (fails) { printf("pfsdoctor_lostdir_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a directory that lost a block or entries gets them from its older copies, without what others have\n");
	return 0;
}
