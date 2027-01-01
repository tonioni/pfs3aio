/* LIVE @src pfsdoctor/standardscan.c @func AddExtraFields @func SetExtraFields @func GetExtraFields @func DirEntryFits @func RepairDirEntry
 *
 * pfsdoctor rebuilds an entry in a stack buffer to drop its extra fields.
 *  - a 192 byte entry loses its link, the next entry moves up intact;
 *  - an entry whose rebuilt length would not fit the one byte next is left alone,
 *    and one whose new fields would push the last entry out of the block;
 *  - GetExtraFields: flags that claim more fields than fit give none, as in the handler;
 *  - RepairDirEntry: a comment over 80 characters or past its entry is cut and the
 *    file kept; an entry without room for its name and comment length is not a file;
 *    an odd next is made even and the file kept; a name is refused only where the
 *    handler refuses it, and one over the limit of the volume raises that: the
 *    handler would list the file, but not find it.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
#include <stddef.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_direntry_error, e_empty, e_remove };
#define MAX_ENTRYSIZE 254				/* doctor.h */
#define SIZEOF_RESBLOCK 1024
#define FNSIZE 108
#define CMSIZE 80
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define ST_USERDIR 2					/* dos/dosextens.h */
#define ST_SOFTLINK 3
#define ST_LINKDIR 4
#define ST_ROOT 1
#define ST_FILE (-3)
#define ST_LINKFILE (-4)
#define ST_PIPEFILE (-5)
typedef struct { uint8 *data; } cachedblock_t, c_dirblock_t;
static int writes;
static cachedblock_t *written;
static uint8 blk[SIZEOF_RESBLOCK];
static extensionblock_t ext;
static error_t wb(cachedblock_t *b) { written = b; writes += b && (b->data == blk || b->data == (uint8 *)&ext); return e_none; }
static void progress(int a, int b) { (void)a; (void)b; }
static struct { error_t (*writeblock)(cachedblock_t *); void (*progress)(int, int); } volume = { wb, progress };
static extensionblock_t ext = { .fnsize = 107 };
static struct { extensionblock_t *data; } rext = { &ext };
static int reported, fixed, descended;
static void addfileerror(char *text, ...) { (void)text; reported++; }
static void fixedfileerror(char *text, ...) { (void)text; fixed++; }
static struct { enum { syntax } stage; } ss;
static bool redosyntax;
struct dirstack { char name[FNSIZE]; uint32 anodenr; char *objecttype; };
#define pushdirstack(item)
#define popdirstack()
static char dirtype[1], filetype[1], hardlinktype[1], softlinktype[1], rollovertype[1], unknowntype[1];
static error_t RepairFile(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; descended++; return e_none; }
#define RepairDir RepairFile
#define RepairSoftLink RepairFile
#define RepairHardLink RepairFile
#define RepairRollover RepairFile
static int typed;
static void RepairEntryType(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; typed++; }
static bool aborting;
static uint8 *BadName(struct direntry *de) { (void)de; return NULL; }	/* pfsdoctor_name_live.c */
static bool RepairName(struct direntry *de, c_dirblock_t *b, uint8 *gone) { (void)de; (void)b; (void)gone; return false; }
static bool IsOlder(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; return false; }

#include "gen/DirEntryFits.c"
#include "gen/AddExtraFields.c"
#include "gen/SetExtraFields.c"
#include "gen/GetExtraFields.c"
#include "gen/RepairDirEntry.c"

static uint8 blk[SIZEOF_RESBLOCK], before[SIZEOF_RESBLOCK];

static struct direntry *mk(uint8 *at, int name, int comment, int next)
{
	struct direntry *de = (struct direntry *)at;

	de->type = -3; de->nlength = name;
	memset(&de->startofname, 'n', name);
	*FILENOTE(de) = comment;
	memset(FILENOTE(de) + 1, 'c', comment);
	de->next = next;
	return de;
}

int main(void)
{
	c_dirblock_t d = { blk };
	struct direntry *de, *behind;
	struct extrafields extra;
	UWORD *end;
	error_t r;

	/* 186 bytes of name and comment, then the link (2 words) and the flags */
	de = mk(blk + 20, 106, 60, 192);
	end = (UWORD *)((uint8 *)de + 192);
	end[-1] = 3; end[-3] = 0x1234;
	mk(blk + 20 + 192, 1, 0, 22);
	memset(&extra, 0, sizeof(extra));
	r = SetExtraFields(&extra, de, &d);
	behind = (struct direntry *)(blk + 20 + 188);
	CHECK(r == e_none && writes == 1 && de->next == 188 && *(UWORD *)(blk + 20 + 186) == 0,
		  "large entry: link dropped (r=%d writes=%d next=%d)", r, writes, de->next);
	CHECK(de->nlength == 106 && *FILENOTE(de) == 60, "large entry: name and comment kept");
	CHECK(behind->next == 22 && behind->nlength == 1 && behind->startofname == 'n' && blk[20 + 188 + 22] == 0,
		  "the entry behind moved up (next=%d)", behind->next);

	/* name 106 + comment 130: the fields do not fit behind them */
	memset(blk, 0, sizeof(blk));
	de = mk(blk + 20, 106, 130, 254);
	memcpy(before, blk, sizeof(blk));
	writes = 0;
	r = SetExtraFields(&extra, de, &d);
	CHECK(r == e_direntry_error && writes == 0 && !memcmp(before, blk, sizeof(blk)),
		  "no room for the fields: refused, block untouched (r=%d writes=%d next=%d)", r, writes, de->next);

	/* a link of two words for one of one word, in a full block (the end mark in its last word) and in one with two bytes left */
	{
		int at, left;

		for (left = 0; left <= 2; left += 2)
		{
			memset(blk, 0, sizeof(blk));
			de = mk(blk + 20, 1, 0, 24);
			*(UWORD *)((uint8 *)de + 20) = 7; *(UWORD *)((uint8 *)de + 22) = 2;
			for (at = 44; at < 998; at += 22)
				mk(blk + at, 1, 0, 22);
			behind = mk(blk + at - 22, 1, 0, SIZEOF_RESBLOCK - 2 - left - (at - 22));
			memcpy(before, blk, sizeof(blk));
			memset(&extra, 0, sizeof(extra));
			extra.link = 0x30007;
			writes = 0;
			r = SetExtraFields(&extra, de, &d);
			if (!left)
				CHECK(r == e_direntry_error && !writes && !memcmp(before, blk, sizeof(blk)), "full block: refused, block untouched (r=%d)", r);
			else
			{
				memset(&extra, 0, sizeof(extra));
				GetExtraFields(&extra, de);
				CHECK(r == e_none && writes == 1 && de->next == 26 && extra.link == 0x30007 &&
					  !memcmp((uint8 *)behind + 2, before + ((uint8 *)behind - blk), 20) && !blk[SIZEOF_RESBLOCK - 2],
					  "two bytes left: the entries behind moved, all inside the block (r=%d next=%d)", r, de->next);
			}
		}
	}

	/* 22 bytes: a one character name, no comment, room for the flags word only */
	memset(blk, 0x77, sizeof(blk));
	de = mk(blk + 20, 1, 0, 22);
	de->protection = 0;
	*(UWORD *)((uint8 *)de + 20) = 0x7ff;
	memset(&extra, 0x55, sizeof(extra));
	GetExtraFields(&extra, de);
	memset(before, 0, sizeof(extra));
	CHECK(!memcmp(&extra, before, sizeof(extra)), "flags without room for the fields: nothing read from the entry header");

	/* flags that claim two fields where the comment lies; then the same entry without a flags word */
	memset(blk, 0, sizeof(blk));
	de = mk(blk + 20, 1, 4, 26);
	*(UWORD *)((uint8 *)de + 24) = 3;
	memset(&extra, 0x55, sizeof(extra));
	GetExtraFields(&extra, de);
	CHECK(!memcmp(&extra, before, sizeof(extra)), "flags claiming fields inside the comment: nothing read from it");
	de->next = 24;
	reported = 0;
	memset(&extra, 0x55, sizeof(extra));
	GetExtraFields(&extra, de);
	CHECK(!memcmp(&extra, before, sizeof(extra)) && !reported, "no flags word: the comment is not taken for one");

	/* flags naming the two link words where one fits: none of them, as the handler reads it */
	de = mk(blk + 20, 1, 0, 24);
	*(UWORD *)((uint8 *)de + 20) = 3; *(UWORD *)((uint8 *)de + 22) = 3;
	memset(&extra, 0x55, sizeof(extra));
	reported = 0;
	GetExtraFields(&extra, de);
	CHECK(!memcmp(&extra, before, sizeof(extra)) && !reported, "flags naming a field the entry has no room for: none read, no error");

	/* the link of the first case is still read */
	de = mk(blk + 20, 106, 60, 192);
	end = (UWORD *)((uint8 *)de + 192);
	end[-1] = 3; end[-2] = 0; end[-3] = 0x1234;
	GetExtraFields(&extra, de);
	CHECK(((UWORD *)&extra)[0] == 0 && ((UWORD *)&extra)[1] == 0x1234, "fields behind the comment are read");

	/* a comment of 81 is cut to 80, the file is kept and looked into */
	memset(blk, 0, sizeof(blk));
	de = mk(blk + 20, 3, 81, 106);
	writes = reported = fixed = descended = 0;
	r = RepairDirEntry(de, &d);
	CHECK(r == e_none && fixed == 1 && !reported && descended == 1 && writes == 1 && *FILENOTE(de) == 80 && de->next == 106 && de->nlength == 3,
		  "comment of 81: cut to 80, the file kept (r=%d comment=%d)", r, *FILENOTE(de));
	writes = fixed = 0;
	r = RepairDirEntry(de, &d);
	CHECK(r == e_none && !fixed && !writes, "comment of 80: left alone");
	CHECK(typed == 2, "the type of an entry is checked against its anode once a pass (%d)", typed);

	/* a comment that runs two bytes past its entry is cut to what the entry holds */
	memset(blk, 0, sizeof(blk));
	de = mk(blk + 20, 3, 10, 30);
	writes = fixed = descended = 0;
	r = RepairDirEntry(de, &d);
	CHECK(r == e_none && fixed == 1 && descended == 1 && writes == 1 && *FILENOTE(de) == 8,
		  "comment past the entry: cut to fit (r=%d comment=%d)", r, *FILENOTE(de));

	/* no room for the comment length byte, and an entry shorter than its header: not files */
	memset(blk, 0, sizeof(blk));
	de = mk(blk + 20, 4, 0, 22);
	writes = reported = descended = 0;
	r = RepairDirEntry(de, &d);
	CHECK(r == e_direntry_error && reported == 1 && !descended && !writes, "name up to the end of the entry: refused (r=%d)", r);
	de = mk(blk + 20, 0, 0, 18);
	r = RepairDirEntry(de, &d);
	CHECK(r == e_direntry_error && !descended && !writes, "entry of 18 bytes: refused (r=%d)", r);

	/* the longest name the handler reads, whatever the limit of the volume, and one more */
	memset(blk, 0, sizeof(blk));
	de = mk(blk + 20, 107, 0, 126);
	reported = descended = 0;
	r = RepairDirEntry(de, &d);
	CHECK(r == e_none && !reported && descended == 1, "name of 107: kept (r=%d)", r);
	de = mk(blk + 20, 108, 0, 128);
	r = RepairDirEntry(de, &d);
	CHECK(r == e_direntry_error && reported == 1 && descended == 1, "name of 108: refused (r=%d)", r);

	/* a name over the limit of the volume: the limit goes up, once. For the handler less than 30 is 32 */
	for (int i = 0; i < 10; i++)
	{
		static const struct { int name, limit, after; } n[] = { { 31, 32, 32 }, { 32, 32, 33 }, { 29, 30, 30 }, { 30, 30, 31 }, { 31, 0, 0 },
			{ 32, 0, 33 }, { 105, 50, 106 }, { 106, 50, 107 }, { 107, 50, 107 }, { 107, 107, 107 } };

		memset(blk, 0, sizeof(blk));
		de = mk(blk + 20, n[i].name, 0, (20 + n[i].name) & ~1);
		ext.fnsize = n[i].limit;
		writes = fixed = reported = descended = 0;
		r = RepairDirEntry(de, &d);
		RepairDirEntry(de, &d);
		CHECK(r == e_none && ext.fnsize == n[i].after && writes == (n[i].after != n[i].limit) && (!writes || written == (cachedblock_t *)&rext) &&
			  fixed == writes && !reported && descended == 2,
			  "name of %d, limit %d: now %d (%d writes)", n[i].name, n[i].limit, ext.fnsize, writes);
	}

	/* one flipped low bit of next: made even, the file kept */
	memset(blk, 0, sizeof(blk));
	de = mk(blk + 20, 3, 0, 23);
	writes = reported = fixed = descended = 0;
	r = RepairDirEntry(de, &d);
	CHECK(r == e_none && de->next == 22 && fixed == 1 && !reported && writes == 1 && descended == 1,
		  "odd next: made even, the file kept (r=%d next=%d)", r, de->next);

	if (fails) { printf("pfsdoctor_setextra_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor rebuilds large entries, reads only real fields and cuts an overlong comment\n");
	return 0;
}
