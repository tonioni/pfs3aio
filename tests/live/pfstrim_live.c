/* LIVE @src pfsdoctor/trim.c @macro FREEBIT @func TrimDevice @func KeepDeldir @func TrimSend @func TrimFree @src pfsdoctor/standardscan.c @func bg_ItemUsed @src pfsdoctor/console.c @func TrimVerdict @func guiAskUser
 *
 * pfstrim sends each run of free blocks past the reserved area to
 * nvme.device as one range of sectors of the drive, at most 256 ranges a
 * request: the runs end at the end of the bitmap and at its words, the
 * blocks of the files in .DELDIR stay, and with TEST nothing is sent. It
 * trims nothing after an error of the check, of the drive or of a read,
 * and CTRL-C stops between two requests. Only nvme.device that lists TRIM,
 * has the sector size of the partition and ends it below sector 2^32 is
 * taken. The last line and the return code tell which of these happened,
 * and pfstrim answers no question of the check.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <stdbool.h>
#include <unistd.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint32_t uint32; typedef int16_t int16; typedef void *APTR; typedef int error_t;
enum { e_none, e_outside_bitmap_error, e_double_allocation };
#define min(a, b) ((a) < (b) ? (a) : (b))
#define stricmp strcasecmp
#define RETURN_OK 0
#define RETURN_WARN 5
#define RETURN_FAIL 20
#define IOERR_NOCMD (-3)
#define IOERR_BADLENGTH (-4)
#define TD_GETGEOMETRY 22
#define NSCMD_DEVICEQUERY 0x4000
#define MAXDELDIRSEQNR 31			/* pfs3.h */
#define SIZEOF_RESBLOCK 1024
#define PFSTRIM

/* the top of trim.c */
#define NSCMD_NVME_TRIM 0x8022
#define TRIM_MAXRANGES 256
struct trimrange { ULONG sectorhi, sectorlo, count; };
static struct trimstate { bool test, done; const char *refused; BYTE error; ULONG blocks, ranges; } trim;
static struct trimrange ranges[TRIM_MAXRANGES];
static uint32 nranges;

struct IORequest { int unused; };
struct IOExtTD { struct { UWORD io_Command; ULONG io_Length, io_Actual; APTR io_Data; } iotd_Req; };
struct DosEnvec { ULONG de_SizeBlock, de_Surfaces, de_BlocksPerTrack, de_HighCyl; };
struct NSDeviceQueryResult { ULONG DevQueryFormat, SizeAvailable; UWORD DeviceType, DeviceSubType; UWORD *SupportedCommands; };
struct DriveGeometry { ULONG dg_SectorSize, dg_TotalSectors; };
typedef struct { uint32 blocknr; int mode; void *data; } cachedblock_t;
typedef struct { uint32 blocknr; int mode; deldirblock_t *data; } c_deldirblock_t;
typedef struct { ULONG clustersize, blocknr, next, nr; } canode_t;
typedef struct { uint32 start, stop, step; uint32 *map; } bitmap_t;

/* %lu of the Amiga formats takes a 32 bit ULONG here */
static char out[256], lines[4][64];
static int nlines;
static void vfmt(const char *f, va_list ap)
{
	char h[128], *d = h;

	for (; *f && d < h + sizeof(h) - 1; f++)
	{
		*d++ = *f;
		if (f[0] == '%' && f[1] == 'l' && f[2] == 'u')
			f++;	/* drop the l */
	}
	*d = 0;
	vsnprintf(out, sizeof(out), h, ap);
}
static void guiMsg(const char *f, ...) { va_list ap; va_start(ap, f); vfmt(f, ap); va_end(ap); }
static void showmsg(const char *f, ...)
{
	va_list ap;

	va_start(ap, f); vfmt(f, ap); va_end(ap);
	if (nlines < 4) strcpy(lines[nlines], out);
	nlines++;
}
static void clearProgress(void) { }
static BOOL noninteractive;
static int ReadKey(void) { return 0; }	/* guiAskUser names it, but does not come to it here */

/* the drive: what DEVICEQUERY and TD_GETGEOMETRY answer, the TRIM requests it got */
static UWORD withtrim[] = { 0x4000, 0x8021, 0x8022, 0 }, notrim[] = { 0x4000, 0x8021, 0x8023, 0 };
static UWORD *cmds;
static int qerr, qsize, gerr, failat, requests, doios, nsent, maxreq, badreq;
static ULONG gsector;
static struct trimrange sent[1024];
static BYTE DoIO(struct IORequest *r)
{
	struct IOExtTD *x = (struct IOExtTD *)r;

	doios++;
	if (x->iotd_Req.io_Command == NSCMD_DEVICEQUERY)
	{
		struct NSDeviceQueryResult *q = x->iotd_Req.io_Data;

		q->SizeAvailable = qsize; q->SupportedCommands = cmds; x->iotd_Req.io_Actual = 16;
		return qerr;
	}
	if (x->iotd_Req.io_Command == TD_GETGEOMETRY)
	{
		((struct DriveGeometry *)x->iotd_Req.io_Data)->dg_SectorSize = gsector;
		return gerr;
	}
	if (x->iotd_Req.io_Command == NSCMD_NVME_TRIM)
	{
		ULONG n = x->iotd_Req.io_Length / 12, i;
		struct trimrange *t = x->iotd_Req.io_Data;

		requests++;
		if (x->iotd_Req.io_Length != n * 12 || !n || n > TRIM_MAXRANGES)
			badreq++;
		for (i = 0; i < n && n <= TRIM_MAXRANGES && nsent < 1024; i++)
		{
			badreq += t[i].sectorhi != 0;
			sent[nsent++] = t[i];
		}
		if ((int)n > maxreq)
			maxreq = n;
		return requests == failat ? IOERR_BADLENGTH : 0;
	}
	return IOERR_NOCMD;
}
static char *FilePart(char *p)
{
	char *s = p;

	for (; *p; p++)
		if (*p == ':' || *p == '/')
			s = p + 1;
	return s;
}

/* the volume: bitmap bits 0..BITS-1 are blocks START.. of the partition */
#define START 10
#define BITS 2000
static uint32 map[BITS / 32 + 2];
static bitmap_t bm = { START, START + BITS - 1, 1, map };
static struct IOExtTD io;
static struct DosEnvec env;
static rootblock_t root;
static rootblock_t *rbl = &root;
static extensionblock_t ext;
static struct { extensionblock_t *data; } rext = { &ext };
static struct { int numerrors; } stats;
static bool aborting;
static int chk, breakat, reads;
#define pfscalloc calloc
#define pfsfree free

/* deldir blocks 5 to 8, anodes 20 to 25; block 9 cannot be read */
static uint8_t dd[4][SIZEOF_RESBLOCK];
static const uint8_t zero[SIZEOF_RESBLOCK];
static error_t getblock(cachedblock_t *b, uint32 nr)
{
	reads++;
	if (nr == 9)
		return 1;
	memcpy(b->data, nr >= 5 && nr <= 8 ? dd[nr - 5] : zero, SIZEOF_RESBLOCK);
	return e_none;
}
static void ddentry(uint32 blk, int e, ULONG anodenr) { ((deldirblock_t *)dd[blk - 5])->entries[e].anodenr = anodenr; }
static const canode_t anodes[] = {
	{ 3, START + 100, 21, 20 }, { 1, START + 150, 0, 21 }, { 2, START + 190, 22, 22 },
	{ 1, START + 120, 0, 23 }, { 1, START + 130, 0, 24 }, { 1, START + 140, 0, 25 } };
static int anodereads;
static bool GetAnode(canode_t *a, uint32 nr, bool fix)
{
	(void)fix;
	anodereads++;
	if (nr < 20 || nr > 25)
		return false;
	*a = anodes[nr - 20];
	return true;
}
static uint32 MaxAnodeChain(void) { return 8; }
static void __chkabort(void) { if (++chk == breakat) aborting = true; }

static struct {
	struct IOExtTD *request;
	struct DosEnvec *dosenvec;
	char execdevice[108];
	uint32 firstblock;
	int16 blocklogshift;
	bitmap_t *mainbitmap;
	error_t (*getblock)(cachedblock_t *, uint32);
	void (*showmsg)(const char *, ...);
} volume = { &io, &env, "", 1000, 0, &bm, getblock, showmsg };

#include "gen/FREEBIT.c"
#include "gen/bg_ItemUsed.c"
#include "gen/TrimDevice.c"
#include "gen/KeepDeldir.c"
#include "gen/TrimSend.c"
#include "gen/TrimFree.c"
#include "gen/TrimVerdict.c"
#include "gen/guiAskUser.c"

static void reset(int shift)
{
	memset(&trim, 0, sizeof(trim));
	memset(ranges, 0xff, sizeof(ranges));
	memset(map, 0, sizeof(map));
	map[BITS / 32] = 0xffffffffUL >> (BITS % 32);	/* the bits past the end are set */
	memset(dd, 0, sizeof(dd));
	memset(&root, 0, sizeof(root));
	memset(&ext, 0, sizeof(ext));
	nranges = requests = doios = nsent = maxreq = badreq = failat = 0;
	chk = breakat = reads = anodereads = nlines = stats.numerrors = 0;
	aborting = false;
	volume.blocklogshift = shift;
	out[0] = 0;
}
static void setfree(uint32 from, uint32 to)
{
	for (; from <= to; from++)
		map[from >> 5] |= 0x80000000UL >> (from & 31);
}
/* range k: the first block (relative to START) and the number of blocks */
static void expect(int k, uint32 first, uint32 count)
{
	int s = volume.blocklogshift;

	CHECK(k < nsent && sent[k].sectorlo == (1000 + START + first) << s && sent[k].count == count << s,
		"range %d: sector %u, %u sectors, not %u, %u", k, k < nsent ? sent[k].sectorlo : 0,
		k < nsent ? sent[k].count : 0, (1000 + START + first) << s, count << s);
}
static void edges(void)
{
	setfree(0, 0); setfree(30, 33); setfree(63, 64); setfree(100, 195); setfree(BITS - 10, BITS - 3);
	setfree(BITS - 1, BITS - 1);
}
static void runs(int n)
{
	int i;

	for (i = 0; i < n; i++)
		setfree(2 * i, 2 * i);
}
static void verdict(const char *text, LONG rc)
{
	LONG r = TrimVerdict();

	CHECK(r == rc && !strcmp(out, text), "verdict %d \"%s\", not %d \"%s\"", r, out, rc, text);
}
static void device(const char *name, const char *refused)
{
	BOOL ok;

	strcpy(volume.execdevice, name);
	trim.refused = NULL;
	ok = TrimDevice();
	CHECK(ok == !refused && (refused ? trim.refused && !strcmp(trim.refused, refused) : !trim.refused),
		"%s: %s, not %s", name, ok ? "taken" : trim.refused, refused ? refused : "taken");
}

int main(void)
{
	int s;
	const char *notrim_ = "this nvme.device has no TRIM", *size = "BlockSize of the partition is not the drive's sector size";

	/* the device */
	reset(0);
	env = (struct DosEnvec){ 128, 16, 63, 1000 };
	cmds = withtrim; qsize = 16; gsector = 512;
	device("scsi.device", "TRIM needs nvme.device");
	CHECK(!doios, "scsi.device was asked %d times", doios);
	device("DEVS:NVMe.device", NULL);
	device("nvme.device", NULL);
	qerr = IOERR_NOCMD; device("nvme.device", notrim_); qerr = 0;
	qsize = 0; device("nvme.device", notrim_); qsize = 16;
	cmds = notrim; device("nvme.device", notrim_); cmds = withtrim;
	gerr = 1; device("nvme.device", size); gerr = 0;
	gsector = 4096; device("nvme.device", size);
	env.de_SizeBlock = 1024; device("nvme.device", NULL);
	gsector = 512; env.de_SizeBlock = 128;
	env.de_HighCyl = 0xFFFFFFFFUL / 1008 - 1; device("nvme.device", NULL);
	env.de_HighCyl++; device("nvme.device", "the partition ends past sector 2^32 of the drive");
	env.de_HighCyl = 1000;

	/* runs at the edges of the words and of the bitmap, blocks of 1 and 4 sectors */
	for (s = 0; s <= 2; s += 2)
	{
		reset(s);
		edges();
		TrimFree();
		CHECK(trim.done && requests == 1 && nsent == 6 && !badreq, "shift %d: done %d, %d requests, %d ranges, %d bad",
			s, trim.done, requests, nsent, badreq);
		expect(0, 0, 1); expect(1, 30, 4); expect(2, 63, 2); expect(3, 100, 96); expect(4, BITS - 10, 8);
		expect(5, BITS - 1, 1);
		CHECK(trim.blocks == 112 && trim.ranges == 6, "shift %d: %u blocks, %u ranges", s, trim.blocks, trim.ranges);
		verdict("Trimmed 112 free blocks in 6 ranges.\n", RETURN_OK);
	}

	/* TEST lists the same runs, in block numbers of the volume, and sends nothing */
	reset(0);
	edges();
	trim.test = true;
	TrimFree();
	CHECK(trim.done && !requests && nlines == 6 && !strcmp(lines[0], "Free blocks 10 to 10\n") &&
		!strcmp(lines[1], "Free blocks 40 to 43\n"), "TEST: %d requests, %d lines: %s", requests, nlines, lines[1]);
	CHECK(!strcmp(out, "Free blocks 2009 to 2009\n"), "TEST: last line %s", out);
	verdict("TEST: 112 free blocks in 6 ranges, nothing sent.\n", RETURN_OK);

	/* no free block */
	reset(0);
	TrimFree();
	CHECK(trim.done && !requests, "no free block: done %d, %d requests", trim.done, requests);

	/* the files of .DELDIR keep their blocks: a chain with a cluster of 3, a chain that loops */
	reset(0);
	setfree(100, 195);
	root.options = MODE_DELDIR; root.deldir = 5;
	ddentry(5, 0, 20); ddentry(5, 3, 22);
	TrimFree();
	CHECK(trim.done && nsent == 3 && anodereads <= 2 + 8, "deldir: done %d, %d ranges, %d anodes read",
		trim.done, nsent, anodereads);
	expect(0, 103, 47); expect(1, 151, 39); expect(2, 192, 4);

	/* the blocks of a superdeldir: a block 0 is skipped, the last entry counts, a block past its size does not */
	reset(0);
	setfree(100, 195);
	root.options = MODE_DELDIR | MODE_SUPERDELDIR;
	ext.deldirsize = 3; ext.deldir[1] = 6; ext.deldir[2] = 7; ext.deldir[3] = 8;
	ddentry(6, DELENTRIES_PER_BLOCK - 1, 23); ddentry(7, 0, 24); ddentry(8, 0, 25);
	TrimFree();
	CHECK(trim.done && nsent == 3 && reads == 2, "superdeldir: done %d, %d ranges, %d reads", trim.done, nsent, reads);
	expect(0, 100, 20); expect(1, 121, 9); expect(2, 131, 65);

	/* a deldir block that cannot be read, an error of the check: nothing is sent */
	reset(0);
	setfree(100, 195);
	root.options = MODE_DELDIR; root.deldir = 9;
	TrimFree();
	CHECK(!trim.done && !requests, "unread deldir: done %d, %d requests", trim.done, requests);
	verdict("Nothing trimmed.\n", RETURN_FAIL);
	reset(0);
	setfree(100, 195);
	root.options = MODE_DELDIR; root.deldir = 5;
	stats.numerrors = 1;
	TrimFree();
	CHECK(!trim.done && !requests && !reads, "check error: done %d, %d requests", trim.done, requests);
	verdict("Nothing trimmed: run pfsdoctor REPAIR first.\n", RETURN_WARN);

	/* 256 ranges a request, no empty request */
	reset(0);
	runs(300);
	TrimFree();
	CHECK(trim.done && requests == 2 && maxreq == 256 && nsent == 300 && trim.ranges == 300 && !badreq,
		"300 runs: %d requests, at most %d, %d ranges, %d bad", requests, maxreq, nsent, badreq);
	expect(299, 598, 1);
	reset(0);
	runs(256);
	TrimFree();
	CHECK(trim.done && requests == 1 && !badreq, "256 runs: %d requests, %d bad", requests, badreq);

	/* an error of the drive stops, in the middle and in the last request */
	reset(0);
	runs(600);
	failat = 2;
	TrimFree();
	CHECK(!trim.done && requests == 2 && trim.error == IOERR_BADLENGTH && trim.blocks == 256,
		"error: done %d, %d requests, error %d, %u blocks", trim.done, requests, trim.error, trim.blocks);
	verdict("TRIM failed (error -4) after 256 blocks.\n", RETURN_FAIL);
	reset(0);
	runs(300);
	failat = 2;
	TrimFree();
	CHECK(!trim.done && trim.error == IOERR_BADLENGTH, "error at the end: done %d", trim.done);

	/* CTRL-C between two requests */
	reset(0);
	runs(600);
	breakat = 1;
	TrimFree();
	CHECK(!trim.done && requests == 1 && trim.blocks == 256, "CTRL-C: done %d, %d requests", trim.done, requests);
	verdict("Stopped after 256 blocks.\n", RETURN_WARN);

	/* refused before the check */
	reset(0);
	trim.refused = "TRIM needs nvme.device";
	verdict("Nothing trimmed: TRIM needs nvme.device.\n", RETURN_WARN);

	/* a question of the check: pfstrim says no and reads nothing. The choice is
	 * about a missing rootblock: no advice to REPAIR what may be another file system */
	reset(0);
	stats.numerrors = 1;
	{
		int p[2];

		if (pipe(p) == 0 && write(p[1], "1\n", 2) == 2 && dup2(p[0], 0) == 0)
		{
			close(p[1]);
			CHECK(guiAskUser("Wrong size.", "CONTINUE", NULL) == 0 && !trim.refused, "no choice: refused as %s", trim.refused);
			CHECK(guiAskUser("Rootblock not found.", "ok", "cancel") == 0, "a question was answered");
			CHECK(getchar() == '1', "the answer was read");
			verdict("Nothing trimmed: no PFS3 rootblock on this partition.\n", RETURN_WARN);
		}
		else
			CHECK(0, "no pipe");
	}

	if (fails)
		fprintf(stderr, "pfstrim_live: %d FAILED\n", fails);
	else
		fprintf(stderr, "pfstrim_live: ok\n");
	return fails != 0;
}
