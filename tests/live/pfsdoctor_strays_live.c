/* LIVE @src pfsdoctor/standardscan.c @func DirEntryFits @func CountEntries @func EntryLengthFits @func RepairEntryLength @func RemoveDirEntry @func AddExtraFields @func SetExtraFields @func GetExtraFields @func FindInDir @func Chained @func ChainLinks @func LinkType
 *
 * A hard link names its object, and the object has a chain of all its links: when
 * it is deleted the first of them becomes the file. After REPAIR gave a directory
 * the older copy of a block the object can have the chain of that day, without the
 * links made since. They open the file, but who deletes the object would lose it, and
 * the link would name blocks that are free, or those of the next file.
 * Such a link gets into the chain at the end of the pass, in front of the others,
 * once also when it was found twice. The entry of the object can grow by the field
 * for that: the entries behind it stay whole. When its block has no room for it the
 * entry of the link goes, the file stays under its own name.
 * An older entry of a link can name another object than the one that has the link in
 * its chain today. The newer of the two entries is right: the link leaves this chain,
 * or its entry goes in the next pass. Until then it gets into no other chain.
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
enum { e_none, e_direntry_error, e_fatal_error, e_read_error };
#define ST_USERDIR 2					/* dos/dosextens.h */
#define ST_SOFTLINK 3
#define ST_LINKDIR 4
#define ST_FILE (-3)
#define ST_LINKFILE (-4)
#define ST_ROLLOVERFILE (-16)
#define MAX_ENTRYSIZE 254				/* doctor.h */
#define SIZEOF_RESBLOCK 1024
#define FNSIZE 108
#define CMSIZE 80
#define FIRSTENTRY(blok) ((struct direntry*)((blok)->data->entries))
#define pfscalloc calloc
#define pfsfree free
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
typedef struct { uint32 blocknr; dirblock_t *data; } c_dirblock_t, cachedblock_t;

struct stray { struct stray *next; uint32 link, object; };
static struct { struct stray *strays; } ss;
static rootblock_t root;
static rootblock_t *rbl = &root;

/* directory 10 has the blocks 20 and 21, directory 11 the block 22; the anodes 30 to 39 are links in directory 11 to an object in 10 */
#define NANODES 64
static uint8 res[3][SIZEOF_RESBLOCK], before[3][SIZEOF_RESBLOCK];
static canode_t anodes[NANODES], old[NANODES];
static int lookups;
static bool GetAnode(canode_t *a, uint32 nr, bool fix)
{
	(void)fix;
	if (++lookups > 100000)
	{
		printf("  FAIL: a search without end\n");
		exit(1);
	}
	if (nr >= NANODES)
		return false;
	*a = anodes[nr];
	a->nr = nr;
	return true;
}
static bool SaveAnode(canode_t *a, uint32 nr) { anodes[nr] = *a; anodes[nr].nr = 0; return true; }
static uint32 MaxAnodeChain(void) { return NANODES; }
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	if (nr < 20 || nr > 22)
		return e_fatal_error;
	memcpy(b->data, res[nr - 20], SIZEOF_RESBLOCK);
	b->blocknr = nr;
	return e_none;
}
static error_t writeblock(cachedblock_t *b) { memcpy(res[b->blocknr - 20], b->data, SIZEOF_RESBLOCK); return e_none; }
static struct { error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); } volume = { getblock, writeblock };
static uint32 ReadFront(void *data, uint32 nr) { (void)data; (void)nr; return 0; }
static void addfileerror(char *t, ...) { (void)t; }

#include "gen/DirEntryFits.c"
#include "gen/CountEntries.c"
#include "gen/EntryLengthFits.c"
#include "gen/RepairEntryLength.c"
#include "gen/RemoveDirEntry.c"
#include "gen/AddExtraFields.c"
#include "gen/SetExtraFields.c"
#include "gen/GetExtraFields.c"
#define ANODES_PER_BLOCK 84
typedef int bitmap_t;
static error_t bg_ItemUsed(bitmap_t *b, uint32 nr) { (void)b; (void)nr; return e_none; }
#include "gen/FindInDir.c"
#include "gen/Chained.c"
static uint32 claimed;				/* somebody else wants the anode of this link too */
static bool Contested(uint32 nr) { return nr == claimed; }	/* pfsdoctor_lostdir_live.c */
static uint32 waited;				/* the older entry of this link goes in the next pass, once */
static bool once;
static bool NewerWaits(uint32 nr, c_dirblock_t *b) { waited = nr; return once && b->blocknr == 21; }	/* pfsdoctor_entry_live.c */
#include "gen/ChainLinks.c"
#include "gen/LinkType.c"

static void set(uint32 nr, ULONG size, ULONG blocknr, ULONG next) { anodes[nr].clustersize = size; anodes[nr].blocknr = blocknr; anodes[nr].next = next; }

static int longer;			/* so many characters more in the name; and the bytes that the block has left then */
static int room;

/* one more entry of a block, with this link field; 0 without room */
static bool entry(int nr, int type, uint32 anode, uint32 link)
{
	uint8 space[MAX_ENTRYSIZE] = { 0 };
	struct direntry *de = (struct direntry *)space, *to;
	struct extrafields extra = { 0 };
	c_dirblock_t b = { nr, (dirblock_t *)res[nr - 20] };

	b.data->id = DBLKID;
	for (to = FIRSTENTRY(&b); to->next; to = NEXTENTRY(to));
	de->type = type; de->anode = anode; de->fsize = 1000 + anode;
	de->nlength = 4 + longer;
	memcpy(&de->startofname, "name of a file that is long", 4 + longer);
	extra.link = link;
	AddExtraFields(de, &extra);
	room = res[nr - 20] + SIZEOF_RESBLOCK - 1 - (uint8 *)to;
	if (room < de->next)
		return false;
	memcpy(to, de, de->next);
	return true;
}

/* the entries of a block as a text: anode and link field of each; with a chain that is broken "!" */
static const char *names(int nr)
{
	static char text[4][2000];
	static int n;
	char *t = text[n = (n + 1) & 3];
	c_dirblock_t b = { nr, (dirblock_t *)res[nr - 20] };
	struct direntry *de = FIRSTENTRY(&b);
	struct extrafields extra;

	*t = 0;
	if (!(CountEntries(de, &b) & 1))
		return "!";
	for (; de->next; de = NEXTENTRY(de))
	{
		GetExtraFields(&extra, de);
		sprintf(t + strlen(t), "%u:%u ", (unsigned)de->anode, (unsigned)extra.link);
		if (de->fsize != 1000 + de->anode || memcmp(&de->startofname, "name", 4))
			strcat(t, "? ");
	}
	return t;
}

/* object 40 in directory 10, block 21, between two others, with [link]; the links 30 to 32 in directory 11 */
static void fresh(uint32 link)
{
	memset(res, 0, sizeof(res));
	memset(anodes, 0, sizeof(anodes));
	root.options = MODE_DIR_EXTENSION;
	set(10, 1, 20, 12); set(12, 1, 21, 0); set(11, 1, 22, 0);
	entry(20, ST_FILE, 50, 0);
	entry(21, ST_FILE, 51, 0); entry(21, ST_FILE, 40, link); entry(21, ST_FILE, 52, 0);
	entry(22, ST_LINKFILE, 30, 40); entry(22, ST_LINKFILE, 31, 40); entry(22, ST_LINKFILE, 32, 40);
	set(30, 10, 11, 0); set(31, 10, 11, 0); set(32, 10, 11, 0);
}
static void stray(uint32 link, uint32 object)
{
	struct stray *s = malloc(sizeof(*s));

	s->next = ss.strays; s->link = link; s->object = object;
	ss.strays = s;
}
/* is this the chain from here on? up to a 0 */
static bool chain(uint32 nr, ...)
{
	va_list list;
	uint32 want;

	va_start(list, nr);
	while ((want = va_arg(list, int)) && nr == want && nr < NANODES)
		nr = anodes[nr].next;
	va_end(list);
	return nr == want;
}

int main(void)
{
	c_dirblock_t b;
	struct direntry *de;
	int n;

	/* the object without a link, then with one */
	fresh(0);
	anodes[30].next = 99;
	stray(30, 40);
	ChainLinks();
	CHECK(!strcmp(names(21), "51:0 40:30 52:0 ") && chain(30, 30, 0) && !ss.strays, "the first link: the object gets it, its neighbours stay (%s, next %u)", names(21), anodes[30].next);
	CHECK(!strcmp(names(20), "50:0 ") && !strcmp(names(22), "30:40 31:40 32:40 "), "the other blocks stay (%s, %s)", names(20), names(22));
	fresh(30);
	stray(31, 40);
	ChainLinks();
	CHECK(!strcmp(names(21), "51:0 40:31 52:0 ") && chain(31, 31, 30, 0), "one more: in front of the others (%s, next %u)", names(21), anodes[31].next);

	/* all three, one of them twice; an old chain that went on from one to the other makes no loop */
	fresh(32);
	set(30, 10, 11, 31); set(31, 10, 11, 32);
	stray(30, 40); stray(31, 40); stray(30, 40);
	ChainLinks();
	CHECK(!strcmp(names(21), "51:0 40:31 52:0 ") && chain(31, 31, 30, 32, 0), "three links, one found twice: each is in the chain once (%s, %u, %u, %u)", names(21), anodes[31].next, anodes[30].next, anodes[32].next);

	/* object and link in the same block */
	fresh(0);
	entry(21, ST_LINKFILE, 33, 40); set(33, 10, 10, 0);
	stray(33, 40);
	ChainLinks();
	CHECK(!strcmp(names(21), "51:0 40:33 52:0 33:40 ") && chain(33, 33, 0), "a link in the block of its object (%s)", names(21));

	/* the block of the object is full: the link goes; an object that has a link already needs no room */
	for (int full = 0; full < 2; full++)
	{
		for (int i = 0, left = 99; i < 24 && left > 1; i += 2)
		{
			fresh(full ? 30 : 0);
			longer = i;
			entry(21, ST_FILE, 53, 0);
			longer = 0;
			while (entry(21, ST_FILE, 53, 0));
			left = room;
		}
		CHECK(room < 2, "a full block (%d bytes left)", room);
		memcpy(before, res, sizeof(res)); memcpy(old, anodes, sizeof(old));
		stray(31, 40);
		ChainLinks();
		if (full)
			CHECK(!strncmp(names(21), "51:0 40:31 52:0 53:0 ", 21) && chain(31, 31, 30, 0) && !strcmp(names(22), "30:40 31:40 32:40 "), "a full block, one more link (%.30s)", names(21));
		else
			CHECK(!memcmp(before[1], res[1], SIZEOF_RESBLOCK) && !memcmp(old, anodes, sizeof(old)) && !strcmp(names(22), "30:40 32:40 "), "a full block: the link goes, the object stays as it is (%s)", names(22));
	}

	/* the object, or the anode of the link, went meanwhile */
	fresh(0);
	memcpy(before, res, sizeof(res)); memcpy(old, anodes, sizeof(old));
	stray(99, 40); stray(30, 41);
	ChainLinks();
	CHECK(!memcmp(before, res, sizeof(res)) && !memcmp(old, anodes, sizeof(old)) && !ss.strays, "without its object, or its anode: nothing changes");

	/* somebody else wants the link: nothing before that is decided */
	stray(30, 40);
	claimed = 30;
	ChainLinks();
	CHECK(!memcmp(before, res, sizeof(res)) && !memcmp(old, anodes, sizeof(old)) && !ss.strays, "a link of two objects: nothing changes");
	claimed = 0;

	/* the link 30 is in the chain of object 40, whose block is from day 7. Its own entry, in block 22, names that or another object: which one is right? */
	{
		static const struct { uint32 object; ULONG date; bool once; int type; uint32 waited; } t[] = {
			{ 40, 5, true, ST_LINKFILE, 0 }, { 40, 9, true, ST_LINKFILE, 0 }, { 41, 9, true, 0, 0 }, { 41, 7, true, 0, 0 }, { 41, 6, true, ST_LINKFILE, 30 }, { 41, 6, false, 0, 30 } };
		canode_t link;

		b.blocknr = 21; b.data = (dirblock_t *)res[1];
		for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		{
			fresh(30);
			memset(res[2], 0, SIZEOF_RESBLOCK);
			entry(22, ST_LINKFILE, 30, t[i].object); entry(22, ST_FILE, 33, 0);
			((dirblock_t *)res[1])->datestamp = 7; ((dirblock_t *)res[2])->datestamp = t[i].date;
			waited = 0; once = t[i].once;
			GetAnode(&link, 30, false);
			n = LinkType(&link, 40, &b);
			CHECK(n == t[i].type && waited == t[i].waited, "a link of object %u, its entry is from day %u: type %d, %u waits", t[i].object, (unsigned)t[i].date, n, waited);
		}
		link.nr = 34;
		CHECK(!LinkType(&link, 40, &b), "without an entry");
		link.nr = 33;
		CHECK(LinkType(&link, 40, &b) == ST_FILE, "the entry of a file");
	}

	/* in the chain or not */
	fresh(30);
	set(30, 10, 11, 31); set(31, 10, 11, 32);
	b.data = calloc(1, SIZEOF_RESBLOCK);
	de = FindInDir(10, 40, &b, NULL);
	CHECK(de && b.blocknr == 21 && Chained(de, 30) && Chained(de, 31) && Chained(de, 32) && !Chained(de, 33), "a chain of three: these are in it, another one is not");
	set(32, 10, 11, 31);
	lookups = 0;
	n = Chained(de, 33);
	CHECK(!n && lookups <= NANODES, "a chain that loops ends (%d lookups)", lookups);
	set(32, 10, 11, 99);
	CHECK(!Chained(de, 33) && !Chained(FindInDir(10, 51, &b, NULL), 30), "one into nothing, and none");
	free(b.data);

	if (fails) { printf("pfsdoctor_strays_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a hard link that its object does not know gets into its chain\n");
	return 0;
}
