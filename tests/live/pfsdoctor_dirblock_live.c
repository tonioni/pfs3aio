/* LIVE @src pfsdoctor/standardscan.c @func ReadFront @func DirEntryFits @func CountEntries @func EntryLengthFits @func RepairEntryLength @func OnlyIdLost @func KeepEntries @func RepairDirBlock @func FindInDir @func SearchInDir
 *
 * The handler refuses a directory block whose entry chain leaves no room for
 * the zero 'next' byte; pfsdoctor cuts the chain at the first entry that does
 * not fit. Cases: an entry ending at the block end or past it is cut (repair
 * rechecks links to it), a chain ending inside is kept, a search still finds
 * an entry at the block end and one behind an entry of odd length, and stops
 * at a next of 1 and in an anode chain that loops back. A block of this
 * directory with only a wrong parent field gets the field fixed and keeps its
 * entries. So does a block that lost only its id (of an update the rootblock
 * knows) and one that only names an anode no volume can have; any other number
 * may be that of another directory or of a deleted one, the block goes, as
 * with two wrong marks. After CTRL-C no further entry is checked, and the
 * syntax pass has to run again should the repair go on; a search still finds
 * its entry: a hard link to it would be taken for a dangling one. A damaged
 * length byte is put right from the name, the filenote and the extra fields,
 * so the entries behind stay; a damaged name or filenote leaves the length
 * alone. Of a block with a sector that cannot be read REPAIR keeps the entries
 * in front of it, when they are this directory's and the disk takes the block
 * back; a search finds them too, and those of the blocks behind. It does not matter
 * whether the volume has blocks of one sector or of more.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stddef.h>
#include <unistd.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_direntry_error, e_remove, e_empty, e_fatal_error, e_read_error };
enum mode { check, repair };
#define SIZEOF_RESBLOCK 1024
#define ANODES_PER_BLOCK 84
#define FIRSTENTRY(blok) ((struct direntry*)((blok)->data->entries))	/* doctor.h */
typedef struct { uint32 blocknr; enum mode mode; uint8 *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; dirblock_t *data; } c_dirblock_t;
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
static uint8 disk[SIZEOF_RESBLOCK], behind[SIZEOF_RESBLOCK];	/* blocks 100 and 102 of the partition, which starts with block 1000 */
static uint32 badsector;		/* 1100 or 1101, 0: none */
static bool once;				/* only its first read fails */
static bool dead;				/* the disk does not take it back */
static int writes, fixed, reported, entries;
static error_t c_GetBlock(uint8 *data, uint32 nr, uint32 bytes)
{
	for (; bytes; nr++, data += 512, bytes -= 512)
	{
		if (nr == badsector)
		{
			if (once)
				badsector = 0;
			return e_read_error;
		}
		memcpy(data, (nr < 1102 ? disk : behind) + (nr & 1) * 512, 512);
	}
	return e_none;
}
static error_t getblock(cachedblock_t *b, uint32 nr) { return c_GetBlock(b->data, 1000 + nr, SIZEOF_RESBLOCK); }
static error_t writeblock(cachedblock_t *b) { memcpy(disk, b->data, SIZEOF_RESBLOCK); writes++; return e_none; }
static struct {
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *);
	uint32 firstblock, blocksize;		/* 512, or 1024: then block 1100 is both sectors */
} volume = { getblock, writeblock, 1000, 512 };
static uint32 c_GetFront(uint8 *data, uint32 nr)
{
	uint32 front = (badsector - nr) * 512;

	memcpy(data, disk, volume.blocksize);
	memset(data + front, 0, 512);
	return front;
}
static bool c_ClearBlock(uint32 nr, uint32 bytes)
{
	if (dead)
		return false;
	if (bytes)
	{
		CHECK(nr == 1100 + (badsector - 1100) * 512 / volume.blocksize, "blocks of %u bytes: cleared from block %u on", volume.blocksize, nr);
		memset(disk + (badsector - 1100) * 512, 0, bytes);
	}
	badsector = 0;
	return true;
}
#define FNSIZE 108							/* doctor.h */
#define CMSIZE 80
static enum mode mode = repair;
static bool redosyntax, aborting;
static struct { enum { syntax, later } stage; } ss = { later };
static rootblock_t root;
static rootblock_t *rbl = &root;
#define MAX_ENTRYSIZE 254					/* doctor.h */
#define ST_USERDIR 2						/* dos/dosextens.h */
#define ST_SOFTLINK 3
#define ST_LINKDIR 4
#define ST_FILE (-3)
#define ST_LINKFILE (-4)
#define ST_ROLLOVERFILE (-16)
#define pfscalloc calloc
#define pfsfree free
static void addfileerror(char *text, ...) { (void)text; reported++; }
static void fixedfileerror(char *text, ...) { (void)text; fixed++; }
static void fixederror(char *text) { (void)text; fixed++; }
static error_t RepairDirEntry(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; entries++; return e_none; }
static bool RepairName(struct direntry *de, c_dirblock_t *b, uint8 *gone) { (void)de; (void)b; (void)gone; return false; }	/* pfsdoctor_name_live.c */
static error_t RemoveDirEntry(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; return e_none; }
/* the volume has anodes up to 99, all with block 100; looping: 5, 6, 7, 8, 9, 6, 7...; two: 5 and behind it 6 with block 102 */
static bool looping, two;
static int anodereads;
static bool GetAnode(canode_t *a, uint32 nr, bool fix)
{
	(void)fix;
	anodereads++;
	a->nr = nr; a->blocknr = 100; a->next = !looping ? 0 : nr == 9 ? 6 : nr + 1;
	if (two)
	{
		a->blocknr = nr == 5 ? 100 : 102;
		a->next = nr == 5 ? 6 : 0;
	}
	return nr < 100 && anodereads < 100;
}

#include "gen/ReadFront.c"
#include "gen/DirEntryFits.c"
#include "gen/CountEntries.c"
#include "gen/EntryLengthFits.c"
#include "gen/RepairEntryLength.c"
#include "gen/OnlyIdLost.c"
#include "gen/KeepEntries.c"
#include "gen/RepairDirBlock.c"
typedef struct { bool of[6 * 84]; } bitmap_t;	/* by the number of the anode */
static error_t bg_ItemUsed(bitmap_t *b, uint32 nr) { b->of[nr] = true; return e_none; }
#include "gen/FindInDir.c"
#include "gen/SearchInDir.c"

/* a directory block of entries with these lengths, behind it a zero byte if there is room */
static void block(const int *next, int n)
{
	dirblock_t *d = (dirblock_t *)disk;
	int i, at = offsetof(dirblock_t, entries);

	memset(disk, 0, sizeof(disk));
	d->id = DBLKID; d->anodenr = 7; d->parent = 5;
	for (i = 0; i < n; at += next[i++])
		disk[at] = next[i];
}

static void run(const int *next, int n)
{
	block(next, n);
	writes = fixed = reported = entries = 0;
	redosyntax = false;
	RepairDirBlock(100, 7, 5);
}

/* four files: plain, with a filenote, the last two with a link as extra field; at[] is where they start */
static int at[5];

static void files(void)
{
	static const char *const names[] = { "one", "second", "three", "four" };
	int i, o = offsetof(dirblock_t, entries);

	block(NULL, 0);
	for (i = 0; i < 4; i++)
	{
		struct direntry *de = (struct direntry *)(disk + o);
		int note = i == 1 ? 5 : 0, size;

		at[i] = o;
		de->type = ST_FILE;
		de->anode = 100 + i;
		de->fsize = 0x00010203;
		de->nlength = strlen(names[i]);
		memcpy(&de->startofname, names[i], de->nlength);
		*FILENOTE(de) = note;
		memset(FILENOTE(de) + 1, 'n', note);
		size = (sizeof(struct direntry) + de->nlength + note) & ~1;
		if (i >= 2)
		{
			disk[o + size + 3] = 8;		/* link 8: three zero bytes first, as on the Amiga */
			*(uint16 *)(disk + o + size + 4) = 3;
			size += 4;
		}
		de->next = size + 2;
		o += de->next;
	}
	at[4] = o;
}

/* byte 'where' of the block becomes 'value'; TRUE when the repair puts the old one back and nothing else changes */
static bool restored(int where, int value)
{
	uint8 good[SIZEOF_RESBLOCK];

	files();
	memcpy(good, disk, sizeof(disk));
	disk[where] = value;
	writes = fixed = reported = entries = 0;
	RepairDirBlock(100, 7, 5);
	return entries == 4 && writes == 1 && fixed == 1 && !memcmp(good, disk, sizeof(disk));
}

/* as restored(), but the repair has to leave the length of every entry alone */
static bool lengthsleft(int where, int value)
{
	files();
	disk[where] = value;
	writes = fixed = reported = entries = 0;
	RepairDirBlock(100, 7, 5);
	return entries == 4 && !writes && !fixed && disk[where] == value;
}

static void lengths(void)
{
	int i, good;

	ss.stage = syntax;
	root.options = MODE_DIR_EXTENSION;
	files();
	CHECK(lengthsleft(at[0] + 2, 0), "healthy entries: left alone (writes=%d entries=%d)", writes, entries);
	for (i = 0; i < 4; i++)
	{
		files();
		good = disk[at[i]];
		CHECK(restored(at[i], 6), "entry %d, length 6: put right (entries=%d writes=%d)", i, entries, writes);
		CHECK(restored(at[i], good ^ 1), "entry %d, odd length: put right (entries=%d writes=%d)", i, entries, writes);
		/* too long a last entry loses nothing: the chain ends behind it all the same */
		CHECK(i == 3 || restored(at[i], 254), "entry %d, length 254: put right (entries=%d writes=%d)", i, entries, writes);
		CHECK(i == 3 || restored(at[i], good + 4), "entry %d, 4 too long: put right (entries=%d writes=%d)", i, entries, writes);
		CHECK(lengthsleft(at[i] + offsetof(struct direntry, nlength), 1), "entry %d, name cut: length kept (entries=%d)", i, entries);
		CHECK(lengthsleft(at[i] + offsetof(struct direntry, nlength), 200), "entry %d, name too long: length kept (entries=%d)", i, entries);
	}
	CHECK(lengthsleft(at[1] + offsetof(struct direntry, startofname) + 6, 60), "filenote too long: length kept (entries=%d)", entries);

	/* two damaged entries: the sound one between them survives */
	files();
	disk[at[0]] = 6;
	disk[at[2]] = 6;
	writes = fixed = reported = entries = 0;
	RepairDirBlock(100, 7, 5);
	CHECK(fixed == 2 && entries == 4, "two lengths damaged: both put right (fixed=%d entries=%d)", fixed, entries);

	/* longer than needed and a damaged entry behind: not shortened, that would end the chain */
	files();
	good = at[1] - at[0];
	memmove(disk + at[1] + 4, disk + at[1], at[4] - at[1]);
	memset(disk + at[1] - 2, 0, 6);
	disk[at[0]] = good + 4;
	disk[at[1] + 4 + 1] = 99;
	writes = fixed = reported = entries = 0;
	RepairDirBlock(100, 7, 5);
	CHECK(!writes && entries == 4, "padded entry: left alone (writes=%d entries=%d)", writes, entries);

	/* 4 too long, and the bytes there would be an entry up to the next one but for their type */
	files();
	good = at[1] - at[0];
	disk[at[0]] = good + 4;
	disk[at[1] + 4] = at[2] - at[1] - 4;
	disk[at[1] + 4 + offsetof(struct direntry, nlength)] = 1;
	disk[at[1] + 4 + offsetof(struct direntry, startofname) + 1] = 0;
	writes = fixed = reported = entries = 0;
	RepairDirBlock(100, 7, 5);
	CHECK(disk[at[0]] == good && entries == 4, "garbage like an entry: its type tells (length=%d entries=%d)", disk[at[0]], entries);

	/* a link is looked up before its directory is repaired: not found, it would leave the link chain */
	files();
	disk[at[2]] = 6;
	writes = fixed = reported = 0;
	i = SearchInDir(5, 103);
	CHECK(i == ST_FILE && !writes && !fixed && !reported, "search: an entry behind a damaged length is found (type=%d writes=%d)", i, writes);

	mode = check;
	files();
	disk[at[1]] = 6;
	writes = fixed = reported = entries = 0;
	RepairDirBlock(100, 7, 5);
	CHECK(fixed == 1 && entries == 4, "check mode: reported once, the entries behind are checked (fixed=%d entries=%d)", fixed, entries);
	mode = repair;
	ss.stage = later;
}

/* block 100 of directory 7 in directory 5 with these marks, written with update [stamp] of 5; -> the result of its check */
static error_t marked(uint16 id, uint32 anodenr, uint32 parent, uint32 stamp)
{
	static const int fits[] = { 250, 250, 250, 252 };
	dirblock_t *d = (dirblock_t *)disk;

	block(fits, 4);
	d->id = id; d->anodenr = anodenr; d->parent = parent; d->datestamp = stamp;
	root.datestamp = 5;
	writes = fixed = reported = entries = anodereads = 0;
	return RepairDirBlock(100, 7, 5);
}

/* the block with one mark restored, its four entries checked */
static bool kept(error_t r)
{
	dirblock_t *d = (dirblock_t *)disk;

	return r == e_none && entries == 4 && writes == 1 && fixed == 1 && d->id == DBLKID && d->anodenr == 7 && d->parent == 5;
}
#define GONE(r) ((r) == e_remove && !entries && !writes && !fixed)

static void marks(void)
{
	error_t r;

	r = marked(DBLKID, 7, 5, 3);
	CHECK(r == e_none && entries == 4 && !writes && !fixed && !anodereads, "healthy block: left alone, no anode read (reads=%d)", anodereads);

	r = marked(0, 7, 5, 3);
	CHECK(kept(r), "id lost: restored, the entries kept (error=%d entries=%d writes=%d)", r, entries, writes);
	r = marked(0x1234, 7, 5, 5);
	CHECK(kept(r), "unknown id, written with the last update: restored (error=%d)", r);
	r = marked(0, 7, 5, 6);
	CHECK(GONE(r), "id lost, newer than the rootblock: the block goes (error=%d writes=%d)", r, writes);
	r = marked(0, 7, 5, 0);
	CHECK(GONE(r), "id lost, no datestamp: the block goes (error=%d)", r);
	r = marked(ABLKID, 7, 5, 3);
	CHECK(GONE(r), "id of an anode block: the block goes (error=%d)", r);
	r = marked(0, 7, 9, 3);
	CHECK(GONE(r), "id lost and another parent: the block goes (error=%d)", r);
	r = marked(0, 0x7fff, 5, 3);
	CHECK(GONE(r), "id lost and another anode: the block goes (error=%d)", r);

	r = marked(DBLKID, 0x7fff, 5, 3);
	CHECK(kept(r), "an anode no volume has: anode restored (error=%d entries=%d)", r, entries);
	r = marked(DBLKID, 0x50000 + ANODES_PER_BLOCK, 5, 3);
	CHECK(kept(r), "a slot past the last one of an anode block: anode restored (error=%d entries=%d)", r, entries);
	r = marked(DBLKID, 8, 5, 3);
	CHECK(GONE(r), "an anode the volume has, maybe an old copy of its block: the block goes, unchanged (error=%d writes=%d)", r, writes);
	r = marked(DBLKID, 0x50000 + ANODES_PER_BLOCK - 1, 5, 3);
	CHECK(GONE(r), "an anode the volume has no more, maybe that of a deleted directory: the block goes (error=%d writes=%d)", r, writes);
	r = marked(DBLKID, 0x7fff, 9, 3);
	CHECK(GONE(r), "another anode and another parent: the block goes (error=%d)", r);

	mode = check;
	r = marked(0, 7, 5, 3);
	CHECK(r == e_none && fixed == 1 && entries == 4, "id lost in check mode: reported, the entries checked (fixed=%d entries=%d)", fixed, entries);
	mode = repair;
}

/* the check of the block on the disk with sector [bad] of it unreadable */
static error_t damaged(int bad)
{
	writes = fixed = reported = entries = 0;
	redosyntax = false;
	badsector = 1100 + bad;
	return RepairDirBlock(100, 7, 5);
}

static void badsectors(void)
{
	static const int fits[] = { 250, 250, 250, 252 }, three[] = { 22, 22, 22 }, flush[] = { 246, 246, 100 };
	struct direntry *de;
	uint8 data[SIZEOF_RESBLOCK];
	uint32 n;
	error_t r;
	int i;

	memset(disk, 0x55, sizeof(disk));
	for (badsector = 1100; badsector < 1102; badsector++)
	{
		memset(data, 0xee, sizeof(data));
		n = ReadFront(data, 100);
		for (i = SIZEOF_RESBLOCK; i-- && data[i] == (i < n ? 0x55 : 0); );
		CHECK(n == (badsector - 1100) * 512 && i < 0, "sector %u bad, blocks of %u bytes: %u bytes in front of it, wrong at %d", badsector, volume.blocksize, n, i);
	}

	block(fits, 4);
	r = damaged(1);
	CHECK(r == e_none && entries == 1 && writes == 1 && fixed == 1 && redosyntax && disk[20] == 250 && !disk[270] && !disk[520] && !badsector,
		  "an entry runs into the bad sector, too little is left of it: that one goes, links are checked again (error=%d entries=%d writes=%d)", r, entries, writes);
	block(three, 3);
	r = damaged(1);
	CHECK(r == e_none && entries == 3 && writes == 1 && fixed == 1 && !redosyntax && !badsector, "all entries in front of it: nothing goes (error=%d entries=%d writes=%d)", r, entries, writes);
	block(flush, 3);
	r = damaged(1);
	CHECK(r == e_none && entries == 2 && writes == 1 && fixed == 1 && redosyntax && disk[266] == 246, "an entry ends right in front of it: more may have followed (error=%d entries=%d)", r, entries);
	block(three, 3);
	disk[20] = 23;		/* with a name too long the length tells nothing */
	disk[20 + offsetof(struct direntry, nlength)] = 200;
	r = damaged(1);
	CHECK(r == e_none && entries == 3 && disk[20] == 22, "an odd length: evened, the entries behind it stay (error=%d entries=%d)", r, entries);
	block(fits, 4);
	once = true;
	r = damaged(1);
	once = false;
	CHECK(r == e_none && entries == 4 && !redosyntax, "the second read works: nothing goes (error=%d entries=%d)", r, entries);

	block(fits, 4);
	r = damaged(0);
	CHECK(GONE(r) && badsector, "the sector with the marks: the block goes (error=%d writes=%d)", r, writes);
	((dirblock_t *)disk)->anodenr = 8;
	r = damaged(1);
	CHECK(GONE(r) && badsector, "a block of another directory: it goes, nothing is written (error=%d writes=%d)", r, writes);
	block(fits, 4);
	dead = true;
	r = damaged(1);
	CHECK(GONE(r), "the disk does not take it back: the block goes (error=%d writes=%d)", r, writes);
	dead = false;
	mode = check;
	r = damaged(1);
	CHECK(GONE(r) && badsector, "check mode: nothing is written (error=%d writes=%d)", r, writes);
	mode = repair;

	/* files of 28 bytes from 20 on, 17 of them in the first sector, the length of the 15th is damaged */
	block(NULL, 0);
	for (i = 0; i < 35; i++)
	{
		de = (struct direntry *)(disk + 20 + 28 * i);
		de->next = i == 14 ? 254 : 28;
		de->type = ST_FILE;
		de->nlength = 6;
		memset(&de->startofname, 'a', 6);
	}
	ss.stage = syntax;
	r = damaged(1);
	ss.stage = later;
	CHECK(r == e_none && entries == 17 && disk[20 + 28 * 14] == 28 && !disk[20 + 28 * 17], "a damaged length in front of it: put right, no whole entry goes (error=%d entries=%d)", r, entries);

	/* directory 5 has a second block: entries in front of the bad sector, in it and in that block */
	block(fits, 4);
	((struct direntry *)(disk + 20))->anode = 100; ((struct direntry *)(disk + 20))->type = 2;
	((struct direntry *)(disk + 770))->anode = 102; ((struct direntry *)(disk + 770))->type = 2;
	memset(behind, 0, sizeof(behind));
	de = (struct direntry *)(behind + 20);
	de->next = 250; de->anode = 101; de->type = -3;
	two = true;
	badsector = 1101;
	CHECK(SearchInDir(5, 100) == 2 && SearchInDir(5, 101) == -3 && !SearchInDir(5, 102), "search: a bad sector hides its own entries only");
	{
		uint8 data[SIZEOF_RESBLOCK];
		c_dirblock_t found = { 0 };
		bitmap_t all = { 0 };

		found.data = (dirblock_t *)data;
		CHECK(FindInDir(5, 100, &found, NULL) == (struct direntry *)(data + 20) && found.blocknr == 100, "the entry in such a block: a change is written to block %u", found.blocknr);
		((struct direntry *)(behind + 20))->anode = 0x50003;
		CHECK(!FindInDir(5, 100, &found, &all) && all.of[100] && all.of[5 * ANODES_PER_BLOCK + 3] && !all.of[101] && !all.of[102], "all anodes of a directory are marked, none is searched");
	}
	two = false;
	badsector = 0;
}

int main(void)
{
	static const int fits[] = { 250, 250, 250, 252 }, flush[] = { 250, 250, 250, 254 }, past[] = { 250, 250, 250, 250, 20 };
	static const int three[] = { 22, 22, 22 };
	uint8 before[SIZEOF_RESBLOCK];
	struct direntry *last = (struct direntry *)(disk + 20 + 750);

	lengths();

	block(fits, 4);
	memcpy(before, disk, sizeof(disk));
	run(fits, 4);
	CHECK(!writes && !fixed && !reported && entries == 4 && !redosyntax && !memcmp(before, disk, sizeof(disk)),
		  "chain ending inside the block: left alone (writes=%d entries=%d)", writes, entries);

	run(flush, 4);
	CHECK(writes == 1 && fixed == 1 && entries == 3 && disk[20 + 750] == 0 && disk[20] == 250 && redosyntax,
		  "last entry ending at the end of the block: cut, syntax pass again (writes=%d entries=%d)", writes, entries);

	run(past, 5);
	CHECK(writes == 1 && fixed == 1 && entries == 4 && disk[20 + 1000] == 0 && disk[20 + 750] == 250,
		  "entry running past the end of the block: cut (writes=%d entries=%d)", writes, entries);

	block(flush, 4);
	last->anode = 100; last->type = 2;
	CHECK(SearchInDir(5, 100) == 2, "search: the entry at the end of the block is found");

	block(fits, 4);
	((dirblock_t *)disk)->parent = 9;
	writes = fixed = reported = entries = 0;
	CHECK(RepairDirBlock(100, 7, 5) == e_none && entries == 4 && writes == 1 && fixed == 1 && ((dirblock_t *)disk)->parent == 5,
		  "wrong parent: fixed, the block and its entries kept (entries=%d writes=%d)", entries, writes);

	marks();
	badsectors();
	volume.blocksize = 1024;
	badsectors();
	volume.blocksize = 512;

	aborting = true;
	run(fits, 4);
	CHECK(!entries && !writes && redosyntax, "CTRL-C: the rest is skipped, not forgotten (entries=%d writes=%d)", entries, writes);
	block(fits, 4);
	last->anode = 100; last->type = 2;
	CHECK(SearchInDir(5, 100) == 2, "CTRL-C: a search still finds the entry");
	aborting = false;

	mode = check;
	run(past, 5);
	CHECK(fixed == 1 && entries == 4 && !redosyntax, "check mode: the cut is reported (fixed=%d)", fixed);

	block(three, 3);
	disk[20 + 22] = 23;
	/* damaged names, so the lengths stay as they are */
	disk[20 + offsetof(struct direntry, nlength)] = disk[20 + 22 + offsetof(struct direntry, nlength)] = 200;
	last = (struct direntry *)(disk + 20 + 44);
	last->anode = 100; last->type = -3;
	CHECK(SearchInDir(5, 100) == -3, "search: an entry behind one of odd length is found");

	disk[20] = 1;
	alarm(5);	/* a step of 0 would loop for ever */
	CHECK(SearchInDir(5, 100) == 0, "search: a next of 1 ends the chain");
	alarm(0);

	looping = true;
	anodereads = 0;
	CHECK(SearchInDir(5, 100) == 0 && anodereads >= 5 && anodereads <= 15, "search: an anode chain that loops back ends (reads=%d)", anodereads);

	if (fails) { printf("pfsdoctor_dirblock_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor ends a directory entry chain the handler would refuse\n");
	return 0;
}
