/* LIVE @src pfsdoctor/standardscan.c @func DirEntryFits @func CountEntries @func EntryLengthFits @func RepairEntryLength @func BadName @func RepairName @func KeepEntries @func RepairDirBlock @func RemoveDirEntry @func RepairDirEntry
 *
 * A bad sector, a hole (zeros) or old data that starts with a sector cuts a directory
 * block, often in the middle of a name. No program can open a file with a zero byte in
 * its name, but its anode and its size are whole. The rest of the entry comes from the
 * newest older copy of the block that has it: the same directory, a whole entry chain, and
 * the type, anode and what is left of the name the same; only the name when the entry has
 * another length there. What is in front of the cut stays as it is today. Without such a
 * copy '_' takes the place of each lost character. So it does for a character that
 * separates names.
 * An entry cut in front of its name gets its name from a copy too, or '_'. Without its
 * anode, or a file without its size, it goes: RestoreDirs looks for all of it.
 * CTRL-C in the search leaves the entry alone. An entry that names nothing is not searched.
 * A name from a copy that is over the limit of the volume raises the limit.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stddef.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_direntry_error, e_remove, e_empty, e_fatal_error, e_read_error };
enum mode { check, repair };
#define ST_ROOT 1						/* dos/dosextens.h */
#define ST_USERDIR 2
#define ST_SOFTLINK 3
#define ST_LINKDIR 4
#define ST_FILE (-3)
#define ST_LINKFILE (-4)
#define ST_PIPEFILE (-5)
#define FNSIZE 108						/* doctor.h */
#define CMSIZE 80
#define MAX_ENTRYSIZE 254
#define ROOTBLOCK 2
#define SIZEOF_RESBLOCK 1024
#define ANODES_PER_BLOCK 84
#define FIRSTENTRY(blok) ((struct direntry*)((blok)->data->entries))
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define pfscalloc calloc
#define pfsfree free
typedef struct { uint32 blocknr; enum mode mode; dirblock_t *data; } c_dirblock_t, cachedblock_t;
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;

/* reserved blocks 2, 4 .. 16; the one under test is block 8 */
#define BLOCKS 8
#define TODAY 3
static uint8 disk[BLOCKS][SIZEOF_RESBLOCK];
static bool badsector;					/* the second one of block 8 */
static int reads, writes, fixed, reported, stopat;
static bool aborting, redosyntax;
static enum mode mode = repair;
static struct { enum { syntax } stage; } ss;
static rootblock_t root = { .options = MODE_DIR_EXTENSION, .lastreserved = 2 + 2 * BLOCKS - 1 }, *rbl = &root;

static error_t getblock(cachedblock_t *b, uint32 nr)
{
	if (++reads == stopat)
		aborting = true;
	if (nr & 1 || nr < 2 || nr > 2 * BLOCKS)
		return e_fatal_error;
	if (nr == 2 + 2 * TODAY && badsector)
		return e_read_error;
	memcpy(b->data, disk[nr / 2 - 1], SIZEOF_RESBLOCK);
	b->blocknr = nr;
	return e_none;
}
static extensionblock_t ext = { .fnsize = FNSIZE - 1 };
static struct { extensionblock_t *data; } rext = { &ext };
static error_t writeblock(cachedblock_t *b)
{
	if (b != (cachedblock_t *)&rext)
		memcpy(disk[b->blocknr / 2 - 1], b->data, SIZEOF_RESBLOCK);
	writes++;
	return e_none;
}
static void progress(int a, int b) { (void)a; (void)b; }
static struct {
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); void (*progress)(int, int);
	uint32 rescluster, firstblock, blocksize;
} volume = { getblock, writeblock, progress, 2, 0, 512 };
static uint32 ReadFront(void *data, uint32 nr) { memcpy(data, disk[nr / 2 - 1], 512); memset((uint8 *)data + 512, 0, 512); return 512; }
static bool c_ClearBlock(uint32 nr, uint32 bytes) { CHECK(nr == 9 && bytes == 512, "cleared: %u bytes from sector %u", bytes, nr); badsector = false; return true; }
static bool OnlyIdLost(uint16 id, uint32 date) { (void)id; (void)date; return false; }
/* anode 99 is empty */
static error_t CheckAnode(canode_t *a, uint32 nr, bool fix) { (void)a; (void)fix; return nr == 99 ? e_empty : e_none; }

struct dirstack { char name[FNSIZE]; uint32 anodenr; char *objecttype; };
static struct dirstack *currentobject;
#define pushdirstack(item) (currentobject = (item))
#define popdirstack() (currentobject = NULL)
static char dirtype[1], filetype[1], hardlinktype[1], softlinktype[1], rollovertype[1], unknowntype[1];
static char told[FNSIZE], seen[FNSIZE];	/* the name in the message about a name; the one with which anode 100 is checked */
static void addfileerror(char *t, ...) { (void)t; reported++; }
static void fixederror(char *t) { (void)t; fixed++; }
static void fixedfileerror(char *t, ...) { fixed++; if (!strcmp(t, "Invalid filename")) strcpy(told, currentobject->name); }
static void RepairEntryType(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; }
static error_t RepairFile(struct direntry *de, c_dirblock_t *b) { (void)b; if (de->anode == 100) strcpy(seen, currentobject->name); return e_none; }
#define RepairDir RepairFile
#define RepairSoftLink RepairFile
#define RepairHardLink RepairFile
#define RepairRollover RepairFile

#include "gen/DirEntryFits.c"
#include "gen/CountEntries.c"
#include "gen/EntryLengthFits.c"
#include "gen/RepairEntryLength.c"
#include "gen/BadName.c"
#include "gen/RepairName.c"
#include "gen/KeepEntries.c"
#include "gen/RemoveDirEntry.c"
static error_t RepairDirEntry(struct direntry *de, c_dirblock_t *dirblk);
static uint32 older;					/* a newer entry has the object of this one (pfsdoctor_entry_live.c) */
static bool IsOlder(struct direntry *de, c_dirblock_t *b) { (void)b; return de->anode == older; }
#include "gen/RepairDirBlock.c"
#include "gen/RepairDirEntry.c"

#define SIZE 0x1234
#define NAME "Kickstart.info"
#define LONGNAME "Kickstart.with.32.characters.inf"

/* an entry with the comment and the link [tag], its time too; returns where the next one goes. A name
 * of 14 characters takes the comment to byte 32 and the link to 34 of 38, one of 13 has the same length.
 * With a tag above 50 the comment has two characters more
 */
static int put(uint8 *raw, int at, int type, uint32 anode, uint32 size, const char *name, uint8 tag)
{
	struct direntry *de = (struct direntry *)(raw + at);
	int len, note = tag > 50 ? 3 : 1;

	memset(de, 0, sizeof(*de));
	de->type = type; de->anode = anode; de->fsize = size;
	de->creationday = de->creationminute = de->creationtick = tag;
	de->nlength = strlen(name);
	memcpy(&de->startofname, name, de->nlength);
	FILENOTE(de)[0] = note;
	memset(FILENOTE(de) + 1, tag, note);
	len = (sizeof(struct direntry) + de->nlength + note) & ~1;
	*(uint16 *)(raw + at + len) = tag;
	*(uint16 *)(raw + at + len + 2) = 1;
	de->next = len + 4;
	return at + de->next;
}

static int start(int i, uint32 anodenr, uint32 date)
{
	dirblock_t *d = (dirblock_t *)disk[i];

	memset(d, 0, SIZEOF_RESBLOCK);
	d->id = DBLKID; d->anodenr = anodenr; d->parent = 5; d->datestamp = date;
	return offsetof(dirblock_t, entries);
}

/* the block of today: files up to where [left] bytes of the entry of [anode] are in the first
 * sector, that entry, and one more. No copies. Returns where the entry is
 */
static int today(int left, int type, uint32 anode, const char *name)
{
	uint8 *raw = disk[TODAY];
	int at, n, room, to = 512 - left;

	memset(disk, 0, sizeof(disk));
	for (at = start(TODAY, 7, 10); (room = to - at); at += n)
	{
		/* 22 bytes and a comment */
		n = room <= 102 ? room : room < 124 ? 60 : 102;
		raw[at] = n; raw[at + 1] = (uint8)ST_FILE; raw[at + 5] = 1; raw[at + 17] = 1; raw[at + 18] = 'f'; raw[at + 19] = n - 22;
		memset(raw + at + 20, 'c', n - 22);
	}
	put(raw, put(raw, at, type, anode, SIZE, name, 1), ST_FILE, 200, 1, "behind", 1);
	reads = writes = fixed = reported = stopat = 0;
	aborting = redosyntax = badsector = false;
	told[0] = seen[0] = 0;
	return at;
}

/* block [i] is a copy of directory [dir] with the date [date]: a file, and the entry of [anode] with an older size */
static void copy(int i, uint32 dir, uint32 date, int type, uint32 anode, const char *name, uint8 tag)
{
	put(disk[i], put(disk[i], start(i, dir, date), ST_FILE, 201, 1, "first", tag), type, anode, SIZE - 1, name, tag);
}

static struct direntry *find(uint32 anode)
{
	struct direntry *de = (struct direntry *)(disk[TODAY] + offsetof(dirblock_t, entries));

	while (de->next && de->anode != anode)
		de = NEXTENTRY(de);
	return de->next ? de : NULL;
}

/* the entry of anode 100 as it is on the disk now: its name, its comment and its link (0: gone), its hour; it was checked so */
static bool is(const char *name, uint8 comment, uint8 link, uint8 hour)
{
	struct direntry *de = find(100);
	uint16 *end = de ? (uint16 *)NEXTENTRY(de) : NULL;

	return de && de->nlength == strlen(name) && !memcmp(&de->startofname, name, de->nlength) && de->fsize == SIZE &&
		FILENOTE(de)[0] == (comment ? 1 : 0) && (!comment || FILENOTE(de)[1] == comment) && end[-1] == (link ? 1 : 0) && end[-2] == link &&
		de->creationminute == hour && !strcmp(seen, name);
}
static const char *how = "";
#define SHOW(text) text ": \"%.*s\" checked as \"%s\", told of \"%s\", fixed %d, reported %d, written %d, read %d (%s)", find(100) ? find(100)->nlength : 0, \
	find(100) ? (char *)&find(100)->startofname : "", seen, told, fixed, reported, writes, reads, how

static error_t run(void) { return RepairDirBlock(2 + 2 * TODAY, 7, 5); }

/* the second sector is lost: zeros, or it cannot be read */
static error_t cut(bool bad)
{
	badsector = bad;
	if (!bad)
		memset(disk[TODAY] + 512, 0, 512);
	return run();
}

int main(void)
{
	int bad, at, i;
	error_t r;

	for (bad = 0; bad < 2; bad++)
	{
		how = bad ? "bad sector" : "hole";

		/* four characters of the name are left. One copy is newer than the block, one of another directory, one broken, one without its id */
		today(22, ST_FILE, 100, NAME);
		copy(0, 7, 5, ST_FILE, 100, NAME, 5);
		copy(1, 7, 7, ST_FILE, 100, NAME, 7);
		copy(2, 7, 6, ST_FILE, 100, NAME, 6);
		copy(4, 7, 11, ST_FILE, 100, NAME, 11);
		copy(5, 8, 9, ST_FILE, 100, NAME, 9);
		copy(6, 7, 8, ST_FILE, 100, NAME, 8);
		disk[6][offsetof(dirblock_t, entries) + 1] = 99;
		copy(7, 7, 9, ST_FILE, 100, NAME, 9);
		disk[7][0] = 0;
		r = cut(bad);
		CHECK(r == e_none && is(NAME, 7, 7, 1) && !reported && (bad || (writes == 1 && fixed == 1 && !strcmp(told, NAME))), SHOW("in the name: the rest from the newest copy"));

		/* copies with another name, another length of it, another type or anode, and one as old as the block: none is of this entry */
		today(22, ST_FILE, 100, NAME);
		copy(0, 7, 5, ST_FILE, 100, "Kicxstart.info", 5);
		copy(1, 7, 5, ST_FILE, 100, "Kickstart.inf", 5);
		copy(2, 7, 5, ST_LINKFILE, 100, NAME, 5);
		copy(4, 7, 5, ST_FILE, 102, NAME, 5);
		copy(5, 7, 10, ST_FILE, 100, NAME, 5);
		r = cut(bad);
		CHECK(r == e_none && is("Kick__________", 0, 0, 1) && !reported, SHOW("in the name, no copy of it: '_' for each lost character"));

		/* the comment has another length in the copy */
		today(22, ST_FILE, 100, NAME);
		copy(0, 7, 5, ST_FILE, 100, NAME, 55);
		r = cut(bad);
		CHECK(r == e_none && is(NAME, 0, 0, 1), SHOW("in the name, the entry has another length in the copy: only the name"));
		today(12, ST_FILE, 100, NAME);
		copy(0, 7, 5, ST_FILE, 100, NAME, 55);
		r = cut(bad);
		CHECK(r == e_none && is("_", 0, 0, 0), SHOW("behind the date, another length in the copy: nothing tells that it is this entry"));

		/* only the length of the name is left */
		today(18, ST_FILE, 100, NAME);
		copy(1, 7, 5, ST_FILE, 100, "Kickstart.inf", 5);
		r = cut(bad);
		CHECK(r == e_none && is("______________", 0, 0, 1), SHOW("in front of the name: no copy with one of this length"));

		/* cut behind the date: the size and the date stay */
		today(12, ST_FILE, 100, NAME);
		copy(0, 7, 5, ST_FILE, 100, NAME, 5);
		r = cut(bad);
		CHECK(r == e_none && is(NAME, 5, 5, 5) && find(100)->creationday == 1, SHOW("behind the date: from the copy"));
		today(12, ST_FILE, 100, NAME);
		copy(0, 7, 5, ST_FILE, 100, "Kick", 5);
		r = cut(bad);
		CHECK(r == e_none && is("_", 0, 0, 0), SHOW("behind the date, a copy with an entry of another length"));

		/* cut in the size: a file goes, a directory needs none */
		today(8, ST_FILE, 100, NAME);
		copy(0, 7, 5, ST_FILE, 100, NAME, 5);
		r = cut(bad);
		CHECK(r == e_none && !find(100) && !*seen && !*told && redosyntax, SHOW("in the size of a file: the entry goes"));
		today(8, ST_USERDIR, 100, NAME);
		copy(0, 7, 5, ST_USERDIR, 100, NAME, 5);
		r = cut(bad);
		CHECK(r == e_none && is(NAME, 5, 5, 5), SHOW("in the size of a directory: from the copy"));
		today(4, ST_USERDIR, 100, NAME);
		copy(0, 7, 5, ST_USERDIR, 100, NAME, 5);
		r = cut(bad);
		CHECK(r == e_none && !*seen && !*told && redosyntax && writes, SHOW("in the anode: the entry goes"));

		/* what the entry names is not there: no search */
		today(22, ST_FILE, 99, NAME);
		copy(0, 7, 5, ST_FILE, 99, NAME, 5);
		r = cut(bad);
		CHECK(r == e_none && !find(99) && reads == 1 + bad, SHOW("an empty anode: the entry goes without a search"));

		/* the length of the name is damaged too */
		at = today(22, ST_FILE, 100, NAME);
		disk[TODAY][at + 17] = 90;
		r = cut(bad);
		CHECK(r == e_none && !find(100) && !*seen, SHOW("a name longer than the entry: it goes"));

		/* CTRL-C in the search */
		today(22, ST_FILE, 100, NAME);
		copy(6, 7, 5, ST_FILE, 100, NAME, 5);
		stopat = 4 + bad;
		cut(bad);
		CHECK(redosyntax && !*told && !*seen && (bad || (!writes && !fixed)) && find(100) && !memcmp(&find(100)->startofname, "Kick\0", 5), SHOW("CTRL-C: nothing decided"));
	}

	/* the name is whole, what follows is not: only a bad sector tells. Of a name that is whole all is compared */
	today(32, ST_FILE, 100, NAME);
	copy(0, 7, 5, ST_FILE, 100, NAME, 5);
	cut(true);
	CHECK(is(NAME, 5, 5, 1), SHOW("behind the name: the comment and the link from the copy"));
	today(32, ST_FILE, 100, NAME);
	copy(0, 7, 5, ST_FILE, 100, "Kickstart.inf0", 5);
	cut(true);
	CHECK(is(NAME, 0, 0, 1), SHOW("behind the name, no copy: only they go"));
	today(34, ST_FILE, 100, NAME);
	copy(0, 7, 5, ST_FILE, 100, NAME, 5);
	cut(true);
	CHECK(is(NAME, 1, 5, 1), SHOW("behind the comment, another one in the copy: the link from it"));
	today(34, ST_FILE, 100, NAME);
	copy(0, 7, 5, ST_FILE, 100, NAME, 55);
	cut(true);
	CHECK(is(NAME, 1, 0, 1), SHOW("behind the comment, one of another length in the copy: nothing from it"));

	/* a name that comes back from a copy can be over the limit of the volume, and the limit goes up behind that */
	how = "limit of 32";
	ext.fnsize = 32;
	today(12, ST_FILE, 100, LONGNAME);
	copy(0, 7, 5, ST_FILE, 100, LONGNAME, 5);
	cut(false);
	CHECK(is(LONGNAME, 5, 5, 5) && ext.fnsize == 33, SHOW("a name of 32 characters from the copy"));
	ext.fnsize = FNSIZE - 1;

	/* old data instead of zeros: two characters and a zero, twice */
	how = "old data";
	for (i = 0; i < 2; i++)
	{
		today(22, ST_FILE, 100, NAME);
		memset(disk[TODAY] + 512, 0, 512);
		memcpy(disk[TODAY] + 512, "zz\0zz", 5);
		if (i)
			copy(0, 7, 5, ST_FILE, 100, NAME, 5);
		run();
		CHECK((i ? is(NAME, 5, 5, 1) : is("Kickzz_zz_____", 0, 0, 1)) && writes == 1, SHOW("from the start of the sector on"));
	}

	/* one wrong character, all else is whole. The sector that starts in the header has nothing to do with it */
	how = "one character";
	for (i = 0; i < 6; i++)
	{
		at = today(4, ST_FILE, 100, NAME);
		disk[TODAY][at + 18 + 3] = "\0/:"[i / 2];
		if (i & 1)
			copy(0, 7, 5, ST_FILE, 100, NAME, 5);
		run();
		CHECK((i & 1 ? is(NAME, 5, 5, 1) : is("Kic_start.info", 1, 1, 1)) && fixed == 1 && writes == 1 && !redosyntax && find(200), SHOW("zero, slash or colon"));
	}

	today(22, ST_FILE, 100, NAME);
	run();
	CHECK(is(NAME, 1, 1, 1) && find(200) && !fixed && !reported && !writes && reads == 1, SHOW("a healthy block: left alone, nothing searched"));

	today(22, ST_FILE, 100, NAME);
	older = 100;
	run();
	CHECK(!find(100) && find(200) && !*seen, SHOW("an entry whose object a newer one has: it goes, unchecked"));
	older = 0;

	mode = check;
	today(22, ST_FILE, 100, NAME);
	copy(0, 7, 5, ST_FILE, 100, NAME, 5);
	cut(false);
	CHECK(fixed == 1 && !strcmp(told, NAME), SHOW("CHECK tells, with the whole name"));

	if (fails) { printf("pfsdoctor_name_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor gives an entry that was cut in its name the whole name back, or one that can be opened\n");
	return 0;
}
