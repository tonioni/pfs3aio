/* LIVE @src pfsdoctor/access.c @macro PART @func Foreign @func FillHole @func GetAnode
 *
 * An anode block of which 512 bytes or more read as zeros still has its header, but the
 * files with an anode in there would be cut or removed, although an older copy of the
 * block has it. REPAIR takes the lost anodes from the newest older copy when
 * something names an empty anode and all of its 512 bytes are zero; what can be read
 * of the block stays. An empty anode among others is no hole, CHECK changes nothing,
 * and a block without a copy is searched once. A part with something of another block
 * in it is a hole too: an anode in there names a block outside the volume, and is not
 * that of a hard link, which has numbers of anodes in it. When most are like that the whole
 * part comes from the copy, before anything uses an anode of it that looks right.
 */
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_not_found };
enum mode { check, info, build, repair };
#define MAXRESBLOCKSIZE 4096
#define max(a, b) ((a) > (b) ? (a) : (b))
#define SIZEOF_RESBLOCK (rbl->reserved_blksize)
#define ANODES_PER_BLOCK ((SIZEOF_RESBLOCK - 4*4) / sizeof(anode_t))
#define AN(block, slot) ((uint32)(slot) << 16 | (block))	/* anodenr_t on this machine: its first word is the low one */
#define pfsmalloc malloc
#define pfsfree free
typedef struct { uint32 blocknr; enum mode mode; void *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; anodeblock_t *data; } c_anodeblock_t;
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;

static rootblock_t root, *rbl = &root;
static enum mode mode = repair;
static union { anodeblock_t b; uint8 raw[MAXRESBLOCKSIZE]; } disk[8];
static int searches, writes, messages;
static uint32 copy, wantseq;

static error_t getblock(cachedblock_t *b, uint32 nr) { b->blocknr = nr; b->mode = check; memcpy(b->data, &disk[nr], SIZEOF_RESBLOCK); return e_none; }
static error_t writeblock(cachedblock_t *b) { memcpy(&disk[b->blocknr], b->data, SIZEOF_RESBLOCK); writes++; return e_none; }
static void status(int level, char *t, long n) { }
static struct { error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); void (*status)(int, char *, long); uint32 disksize, oldsize; }
	volume = { getblock, writeblock, status, 1340 };
static void fixederror(char *t, ...) { messages++; }
/* anode block n is block n, there are four */
static error_t GetResBlock(cachedblock_t *b, uint16 type, uint32 seqnr, bool fix) { return seqnr < 4 ? getblock(b, seqnr) : e_not_found; }
static uint32 SearchBlock(uint16 type, uint32 seqnr, uint32 last, uint32 datestamp, uint32 anodenr, uint32 parent)
{
	searches++;
	CHECK(type == ABLKID && seqnr == wantseq && last == wantseq && datestamp == 49, "searched: type %x, number %u, near %u, date %u", type, seqnr, last, datestamp);
	return copy;
}

static c_anodeblock_t tablk = { 0 };
static ULONG tanodedata[MAXRESBLOCKSIZE / 4];
static anodeblock_t *tanodeblk = (anodeblock_t *)tanodedata;
#include "gen/PART.c"
#include "gen/Foreign.c"
#include "gen/FillHole.c"
#include "gen/GetAnode.c"

/* a block full of anodes: clustersize v, block 1000 + n, next v * 1000 + n */
static void fill(int nr, uint32 seqnr, uint32 date, uint32 v)
{
	uint32 i;

	memset(&disk[nr], 0, sizeof(disk[nr]));
	disk[nr].b.id = ABLKID; disk[nr].b.seqnr = seqnr; disk[nr].b.datestamp = date;
	for (i = 0; i < ANODES_PER_BLOCK; i++)
		disk[nr].b.nodes[i] = (struct anode){ v, 1000 + i, v * 1000 + i };
}

/* anode block [seqnr] of [size] bytes with the date 50; block 7 is its copy of date 40 */
static void start(int size, uint32 seqnr)
{
	root.reserved_blksize = size;
	fill(seqnr, seqnr, 50, 5);
	fill(7, seqnr, 40, 4);
	copy = 7; wantseq = seqnr;
	mode = repair; tablk.data = NULL;
	searches = writes = messages = 0;
}

/* the anodes [from] to [to] of a block on the disk: those of fill with v, 0: empty */
static bool have(uint32 seqnr, uint32 from, uint32 to, uint32 v)
{
	struct anode *a;

	for (; from <= to; from++)
	{
		a = &disk[seqnr].b.nodes[from];
		if (a->clustersize != v || a->blocknr != (v ? 1000 + from : 0) || a->next != (v ? v * 1000 + from : 0))
			return false;
	}
	return true;
}

/* what RepairAnodeBlock does with a block that has the right number */
static void look(uint32 seqnr)
{
	static ULONG data[MAXRESBLOCKSIZE / 4];
	c_anodeblock_t blk = { 0, check, (anodeblock_t *)data };

	getblock((cachedblock_t *)&blk, seqnr);
	FillHole(&blk, ANODES_PER_BLOCK);
}

int main(void)
{
	canode_t n;
	int i;

	/* 1024 bytes: of anode 41 the first long is before the middle. The copy has the last one empty */
	start(1024, 0);
	memset(disk[0].raw + 512, 0, 512);
	memset(&disk[0].b.nodes[3], 0, sizeof(struct anode));
	memset(&disk[7].b.nodes[83], 0, sizeof(struct anode));
	CHECK(GetAnode(&n, AN(0, 60), true) && n.nr == AN(0, 60) && n.clustersize == 4 && n.blocknr == 1060 && n.next == 4060,
		"the anode of the copy at once: %u blocks from %u", n.clustersize, n.blocknr);
	CHECK(have(0, 0, 2, 5) && have(0, 3, 3, 0) && have(0, 4, 40, 5) && have(0, 41, 82, 4) && have(0, 83, 83, 0),
		"the lost anodes come from the copy, the others stay, also the empty one before the hole");
	CHECK(disk[0].b.datestamp == 50 && searches == 1 && writes == 1 && messages == 1, "%d searches, %d writes, %d messages", searches, writes, messages);
	GetAnode(&n, AN(0, 83), true);
	CHECK(!n.blocknr && searches == 1 && writes == 1, "nothing more for an anode the copy does not have");

	/* CHECK, or an anode that nothing names */
	start(1024, 1);
	memset(disk[1].raw + 512, 0, 512);
	GetAnode(&n, AN(1, 60), false);
	mode = check;
	GetAnode(&n, AN(1, 60), true);
	CHECK(!n.blocknr && !searches && !writes, "CHECK, or nothing names it: %d searches, %d writes", searches, writes);

	/* an empty anode among others */
	start(1024, 1);
	memset(&disk[1].b.nodes[50], 0, sizeof(struct anode));
	GetAnode(&n, AN(1, 50), true);
	CHECK(!n.blocknr && !searches && !writes, "an empty anode among others: %d searches, %d writes", searches, writes);

	/* 4096 bytes with two holes, 1024 to 1535 and 3072 to 4095. Anode 126 ends behind the first one,
	 * 254 begins before the second and has its block number: it is left alone */
	start(4096, 2);
	memset(disk[2].raw + 1024, 0, 512);
	memset(disk[2].raw + 3072, 0, 1024);
	CHECK(GetAnode(&n, AN(2, 126), true) && n.clustersize == 4, "4096 bytes: the anode of the copy");
	CHECK(have(2, 0, 83, 5) && have(2, 84, 126, 4) && have(2, 127, 253, 5) && disk[2].b.nodes[254].clustersize == 5 && have(2, 255, 339, 4) &&
		writes == 1, "4096 bytes: both holes and nothing else (%d writes)", writes);

	/* a copy with nothing in the hole, and none */
	start(1024, 3);
	memset(disk[3].raw + 512, 0, 512);
	memset(disk[7].raw + 512, 0, 512);
	GetAnode(&n, AN(3, 60), true);
	GetAnode(&n, AN(3, 61), true);
	CHECK(!n.blocknr && searches == 1 && !writes && !messages, "an empty copy: %d searches, %d writes, %d messages", searches, writes, messages);
	start(1024, 2);
	memset(disk[2].raw + 512, 0, 512);
	copy = 0;
	CHECK(GetAnode(&n, AN(2, 60), true) && !n.blocknr && searches == 1 && !writes && !messages, "no copy: %d searches, %d writes", searches, writes);

	/* the second half is old data of a directory: text, some zeros, and one anode that could be right. The
	 * hard link in the first half names an anode of a number higher than the volume has blocks */
	start(1024, 1);
	memset(disk[1].raw + 512, 'a', 512);
	memset(&disk[1].b.nodes[70], 0, sizeof(struct anode));
	disk[1].b.nodes[72] = (struct anode){ 5, 1072, 5072 };
	disk[1].b.nodes[10] = (struct anode){ 5, 3UL << 16 | 9, 0 };
	memset(&disk[1].b.nodes[20], 0, sizeof(struct anode));
	GetAnode(&n, AN(1, 60), true);
	CHECK(n.clustersize == 4 && n.blocknr == 1060 && n.next == 4060, "old data: the anode of the copy: %u blocks from %u", n.clustersize, n.blocknr);
	CHECK(have(1, 0, 9, 5) && disk[1].b.nodes[10].blocknr == (3UL << 16 | 9) && have(1, 11, 19, 5) && have(1, 20, 20, 0) && have(1, 21, 40, 5) &&
		have(1, 41, 83, 4) && writes == 1 && messages == 1,
		"old data: all of that half, also the anode that could be right, and nothing else (%d writes)", writes);
	start(1024, 2);
	memset(disk[2].raw + 512, 0xff, 512);
	GetAnode(&n, AN(2, 60), true);
	CHECK(n.clustersize == 4 && have(2, 0, 40, 5) && have(2, 41, 83, 4), "a piece of a bitmap: %u blocks from %u", n.clustersize, n.blocknr);

	/* a hard link, an anode in use without blocks and the last blocks of the volume are right */
	start(1024, 1);
	disk[1].b.nodes[10] = (struct anode){ 5, 3UL << 16 | 9, 0 };
	disk[1].b.nodes[11] = (struct anode){ 0, 0xffffffff, 0 };
	disk[1].b.nodes[12] = (struct anode){ 1, 1339, 0 };
	GetAnode(&n, AN(1, 10), true); GetAnode(&n, AN(1, 11), true); GetAnode(&n, AN(1, 12), true);
	CHECK(!searches && !writes, "right anodes: %d searches, %d writes", searches, writes);
	disk[1].b.nodes[12].blocknr = 1340;
	tablk.data = NULL;
	volume.oldsize = 1341;
	GetAnode(&n, AN(1, 12), true);
	CHECK(!searches && !writes, "the volume was larger before it was cut to the partition: %d searches", searches);
	volume.oldsize = 0;
	tablk.data = NULL;
	GetAnode(&n, AN(1, 12), true);
	CHECK(n.blocknr == 1012 && n.clustersize == 4 && have(1, 13, 83, 5) && disk[1].b.nodes[11].clustersize == 0 && writes == 1,
		"one anode behind the end: from the copy, alone: block %u, %d writes", n.blocknr, writes);

	/* the look at a whole block (RepairAnodeBlock): old data goes before something names an anode there,
	 * one that the copy has empty is empty then, and GetAnode forgets the block it has read */
	start(1024, 2);
	memset(disk[2].raw + 512, 'a', 512);
	disk[2].b.nodes[72] = (struct anode){ 5, 1072, 5072 };
	memset(&disk[7].b.nodes[73], 0, sizeof(struct anode));
	GetAnode(&n, AN(2, 72), true);
	CHECK(n.clustersize == 5 && !searches, "an anode that could be right does not tell");
	look(2);
	CHECK(have(2, 0, 40, 5) && have(2, 41, 72, 4) && have(2, 73, 73, 0) && have(2, 74, 83, 4) && searches == 1 && writes == 1 && messages == 1,
		"old data in a half: that half is the copy's (%d searches, %d writes)", searches, writes);
	GetAnode(&n, AN(2, 72), true);
	CHECK(n.clustersize == 4, "read again behind it");
	/* 4096 bytes, old data in 1536 to 2047: of anode 126 the last number is in there, of 169 the first */
	start(4096, 1);
	memset(disk[1].raw + 1536, 'a', 512);
	look(1);
	CHECK(have(1, 0, 125, 5) && have(1, 126, 169, 4) && have(1, 170, 339, 5) && writes == 1,
		"4096 bytes: the anodes at the edges, too, and nothing else (%d writes)", writes);
	/* no more than half of them, or zeros: nothing is known before one of them is named */
	start(1024, 3);
	for (i = 41; i < 62; i++)
		disk[3].b.nodes[i].blocknr = 0x61616161;
	look(3);
	memset(disk[3].raw + 512, 0, 512);
	look(3);
	CHECK(!searches && !writes, "half of them, zeros: %d searches, %d writes", searches, writes);
	start(1024, 3);
	for (i = 41; i < 63; i++)
		disk[3].b.nodes[i].blocknr = 0x61616161;
	copy = 0;
	look(3);
	look(3);
	CHECK(searches == 1 && !writes && !messages, "one more than half, no copy: %d searches, %d writes", searches, writes);

	if (fails) { printf("pfsdoctor_hole_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor takes the anodes lost in a hole of their block from its older copy\n");
	return 0;
}
