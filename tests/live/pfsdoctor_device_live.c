/* LIVE @src pfsdoctor/device.c @func InitCache @func c_GetBlock @func c_GetFront @func c_WriteBlock @func WriteLine @func BadSectors @func BadBlock @func c_GetCacheLine @func c_ClearBlock @func UpdateCache @func FreeCache @func DoSCSICommand @func dev_GetBlocksDS @func dev_GetBlocks @func dev_WriteBlocks @func dev_WriteBlocksDS @func fillbuffer @func testbuffer @func testread_ds @func testread_td
 *
 * A read that fails can leave half a cache line overwritten, so the line is
 * no longer found under its old number. One bad sector costs only its own
 * block: the others of the line are read and written, the bad one is written
 * once it has new contents. When the disk does not take them the others of the line
 * are written all the same, and whether it does take a bad one back is found out by
 * writing zeros there. Of a bad block of several sectors the good ones are read, once,
 * and what is in front of the bad one stays in its place. A disk that answers only after
 * some time has no bad sectors: its healthy rootblock must not be built anew. Nor has one
 * that stops answering or takes no more writes: the scan ends there, before a repair
 * removes what it could not read. The first line of a partition can start with blocks of
 * the partition before it, which may be in use: they are never written back. Direct SCSI
 * works in native sectors, with any MaxTransfer that holds a logical block; with a smaller
 * one every access mode answers with an error, a write of nothing would go on for ever.
 * Past 4 GB each part of a transfer goes with the high half of its own offset. An access
 * mode that reports a read but changes nothing in the buffer is not taken. A transfer that
 * failed without an error, with only -1 in io_Actual or scsi_Actual, is tried again; a device
 * that never sets these is not taken for one. A cache that gets no memory answers with an error and
 * its lists name no freed line. Its lines do not take the memory the scan needs. What was
 * written is on the disk when the cache was updated or freed, also when the drive has a
 * cache of its own.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <setjmp.h>
#include "live.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int32_t int32; typedef int error_t; typedef void *APTR;
enum { e_none, e_out_of_memory, e_read_error, e_write_error };
#define min(a, b) ((a) < (b) ? (a) : (b))
#define BLOCKSHIFT (volume.blockshift)
#define BLOCKSIZE (volume.blocksize)
#define BLOCKNATIVESHIFT (volume.blockshift - volume.blocklogshift)
#define CL_UNUSED 1		/* doctor.h */
#define ACCESS_STD 1
#define ACCESS_TD64 3
#define ACCESS_NSD 4
#define CMD_READ 2
#define CMD_WRITE 3
#define CMD_UPDATE 4
#define TD_READ64 24
#define NSCMD_DEVICEQUERY 0x4000
#define NSCMD_TD_READ64 0xc000
#define NSCMD_TD_WRITE64 0xc001
#define TD_WRITE64 25
#define NSDEVTYPE_TRACKDISK 5
#define IOERR_BADLENGTH (-4)
#define IOERR_BADADDRESS (-5)
#define SCSIF_READ 1
#define SCSIF_WRITE 0
#define SCSIF_AUTOSENSE 2
#define HD_SCSICMD 28

/* exec lists, as doctor.h uses them */
struct MinNode { struct MinNode *mln_Succ, *mln_Pred; };
struct MinList { struct MinNode *mlh_Head, *mlh_Tail, *mlh_TailPred; };
struct List { struct MinList l; };
static void NewList(struct List *list)
{
	struct MinList *l = &list->l;

	l->mlh_Head = (struct MinNode *)&l->mlh_Tail;
	l->mlh_Tail = NULL;
	l->mlh_TailPred = (struct MinNode *)&l->mlh_Head;
}
static void MinAddHead(struct MinList *l, void *node)
{
	struct MinNode *n = node;

	n->mln_Succ = l->mlh_Head;
	n->mln_Pred = (struct MinNode *)&l->mlh_Head;
	l->mlh_Head->mln_Pred = n;
	l->mlh_Head = n;
}
static void MinRemove(void *node)
{
	struct MinNode *n = node;

	n->mln_Pred->mln_Succ = n->mln_Succ;
	n->mln_Succ->mln_Pred = n->mln_Pred;
}
#define HeadOf(list) ((void *)((list)->mlh_Head))
#define IsMinListEmpty(x) ((x)->mlh_TailPred == (struct MinNode *)(x))

struct cacheline { struct cacheline *next, *prev; uint32 blocknr; bool dirty; uint16 bad[64]; uint8 *data; };
static struct { struct MinList LRUqueue, LRUpool; uint32 linesize, nolines, blocksize, good; struct cacheline *cachelines; } cache;
static jmp_buf giveup;
struct NSDeviceQueryResult { ULONG DevQueryFormat, SizeAvailable; UWORD DeviceType, DeviceSubType; UWORD *SupportedCommands; };
struct IORequest { int unused; };
struct IOExtTD { struct req { UWORD io_Command; ULONG io_Length, io_Offset, io_Actual; APTR io_Data; } iotd_Req; };

static int bufs = 1000;		/* buffers there is memory for */
static size_t freemem = ~(size_t)0 / 2, aside, last;	/* free memory, what the cache puts aside, what it put aside */
static bool lineswithout, tight;	/* a line was allocated without it; what is put aside leaves nothing for a line */
static void *AllocVec(size_t n, ULONG f) { (void)f; if (n > freemem) return NULL; aside = last = n; return malloc(1); }
static void FreeVec(void *p) { aside = 0; free(p); }
static void *AllocBufMem(size_t n) { lineswithout |= !aside && n == cache.linesize * cache.blocksize; return !(tight && aside) && bufs > 0 && bufs-- ? calloc(1, n) : NULL; }
#define FreeBufMem free
static void __chkabort(void) { }
static void adderror(char *t, ...) { (void)t; }
static void showmsg(const char *t, ...) { (void)t; }

static struct env { ULONG de_MaxTransfer; } env;
static struct IOExtTD io;
static struct volume {
	uint32 firstblock, lastblock, lastblocknative, blocksize;
	int blockshift, blocklogshift, accessmode;
	uint32 disksize;
	void (*showmsg)(const char *, ...);
	error_t (*getrawblocks)(uint8 *, int32, uint32);
	error_t (*writerawblocks)(uint8 *, int32, uint32);
	struct IOExtTD *request;
	struct env *dosenvec;
	bool td64mode, nsdmode;
} volume;

/* the disk has sectors of 512 bytes, the functions get blocks of volume.blocksize */
#define BLOCKS 64
static uint8 disk[BLOCKS][512];
static uint32 badblock = BLOCKS, badblock2 = BLOCKS, wfirst, wcount;
static int badfor = -1;		/* reads of badblock that fail until it is good, -1: all */
static int gone;			/* reads that fail from now on, -1: all */
static bool readonly;
static uint32 badwrite = BLOCKS;	/* cannot be written */
static bool heals;			/* a write makes the bad block good */
static int reads, tries;	/* reads and writes the disk got */
static error_t getraw(uint8 *data, int32 n, uint32 nr)
{
	uint32 sectors = volume.blocksize / 512;

	reads++;
	if (gone)
	{
		gone -= gone > 0;
		return e_read_error;
	}
	for (n *= sectors, nr *= sectors; n--; nr++, data += 512)
	{
		if ((nr == badblock && badfor) || nr == badblock2)
		{
			memset(data, 0x99, 512);	/* what came before the error */
			badfor -= badfor > 0;
			return e_read_error;
		}
		memcpy(data, disk[nr], 512);
	}
	return e_none;
}
static error_t putraw(uint8 *data, int32 n, uint32 nr)
{
	n *= volume.blocksize / 512; nr *= volume.blocksize / 512;
	tries++;
	if (readonly || (badwrite >= nr && badwrite < nr + n))
		return e_write_error;
	wfirst = nr; wcount = n;
	memcpy(disk[nr], data, n * 512);
	if (heals && badblock >= nr && badblock < nr + n)
		badblock = BLOCKS;
	return e_none;
}
static struct volume volume = { 6, BLOCKS - 1, BLOCKS - 1, 512, 9, 0, ACCESS_STD, 8000000, showmsg, getraw, putraw, &io, &env };

/* dead: the driver reports success and transfers nothing */
static bool dead;
static struct { int count; ULONG op, lba, sectors, len, capacity; } scsi;
static struct SCSICmd {
	UWORD *scsi_Data; ULONG scsi_Length, scsi_Actual; UBYTE *scsi_Command; UWORD scsi_CmdLength, scsi_CmdActual;
	UBYTE scsi_Flags, scsi_Status; UBYTE *scsi_SenseData; UWORD scsi_SenseLength, scsi_SenseActual;
} scsicmd;
static UBYTE sense[20];
static int transfers;
static struct req sent[2];	/* the last two */
static int stored;			/* of the writes in tries */
static int hides;			/* the next transfers fail without an error: only -1 in io_Actual or scsi_Actual, no data. -1: this device never sets them */
static void scsido(void)
{
	UBYTE *cmd = scsicmd.scsi_Command;

	if (*(UWORD *)cmd == 0x2500)
	{
		*(ULONG *)scsicmd.scsi_Data = scsi.capacity;
		return;
	}
	scsi.count++;
	scsi.op = *(UWORD *)cmd; scsi.lba = *(ULONG *)(cmd + 2); scsi.sectors = *(ULONG *)(cmd + 6) >> 8; scsi.len = scsicmd.scsi_Length;
	if (hides > 0)
	{
		hides--;
		scsicmd.scsi_Actual = -1;
		return;
	}
	if (scsi.op == 0x2800 && !dead)
		memset(scsicmd.scsi_Data, 0x77, scsi.len);
	if (!hides)
		scsicmd.scsi_Actual = scsi.len;
}
static int DoIO(struct IORequest *r)
{
	(void)r;
	if (io.iotd_Req.io_Command == CMD_UPDATE)
	{
		stored = tries;
		return 0;
	}
	if (io.iotd_Req.io_Command == HD_SCSICMD)
	{
		scsido();
		return 0;
	}
	sent[transfers & 1] = io.iotd_Req;
	if (++transfers > 100)		/* it goes on for ever */
		longjmp(giveup, 1);
	if (hides > 0)
	{
		hides--;
		io.iotd_Req.io_Actual = -1;
		return 0;
	}
	if (!dead)
		memset(io.iotd_Req.io_Data, 0x77, io.iotd_Req.io_Length);
	if (!hides)
		io.iotd_Req.io_Actual = io.iotd_Req.io_Length;
	return 0;
}

static struct cacheline *c_GetCacheLine(uint32 bloknr);
void FreeCache(void);
#include "gen/InitCache.c"
#include "gen/c_GetBlock.c"
#include "gen/c_GetFront.c"
#include "gen/c_WriteBlock.c"
#include "gen/WriteLine.c"
#include "gen/BadSectors.c"
#include "gen/BadBlock.c"
#include "gen/c_GetCacheLine.c"
#include "gen/c_ClearBlock.c"
#include "gen/UpdateCache.c"
#include "gen/FreeCache.c"
#include "gen/DoSCSICommand.c"
#include "gen/dev_GetBlocksDS.c"
#include "gen/dev_WriteBlocksDS.c"
#include "gen/dev_GetBlocks.c"
#include "gen/dev_WriteBlocks.c"
#include "gen/fillbuffer.c"
#include "gen/testbuffer.c"
#include "gen/testread_ds.c"
#include "gen/testread_td.c"

/* the first byte of a block, or the error of the read or -error of the end of the scan, both times 1000 */
static int first(uint32 nr)
{
	static uint8 buf[512];
	int e;

	if ((e = setjmp(giveup)))
		return -1000 * e;
	return (e = c_GetBlock(buf, nr, 512)) ? 1000 * e : buf[0];
}

/* whether [n] blocks from [nr] on can be cleared, or as first() the end of the scan */
static int cleared(uint32 nr, uint32 n)
{
	int e = setjmp(giveup);

	return e ? -1000 * e : c_ClearBlock(nr, n * 512);
}

/* blocks of eight sectors. Sector 19 is bad, and 21: block 2 has 16 to 18 in front */
static void bigblocks(uint8 *buf)
{
	error_t e;
	uint32 n;
	int i;

	volume.blocksize = 4096; volume.blockshift = 12; volume.blocklogshift = 3;
	volume.firstblock = 0;
	for (i = 0; i < BLOCKS; i++)
		memset(disk[i], i, 512);
	InitCache(2, 2, 4096);
	badblock = 19; badblock2 = 21;
	e = c_GetBlock(buf, 2, 4096);
	reads = 0;
	memset(buf, 0xee, 4096);
	n = c_GetFront(buf, 2);
	for (i = 8 * 512; i-- && buf[i] == (i / 512 == 3 || i / 512 == 5 ? 0 : 16 + i / 512); );
	CHECK(e == e_read_error && n == 3 * 512 && i < 0 && !reads, "two of eight sectors bad: %u bytes in front of them, wrong at %d (error %d, read again %d)", n, i, e, reads);
	CHECK(volume.blocksize == 4096 && volume.blockshift == 12 && volume.blocklogshift == 3 && !c_GetBlock(buf, 3, 4096) && buf[0] == 24,
		"the next block is read as a whole again (blocks of %u, shift %d, %d)", volume.blocksize, volume.blockshift, volume.blocklogshift);

	/* to clear it writes only behind the front */
	badblock2 = BLOCKS; badwrite = 19;
	CHECK(!c_ClearBlock(2, 4096) && c_GetBlock(buf, 2, 4096) && c_GetFront(buf, 2) == 3 * 512 && disk[16][0] == 16, "the disk does not take it: bad as before");
	badwrite = BLOCKS; heals = true;
	CHECK(c_ClearBlock(2, 4096) && !c_GetBlock(buf, 2, 4096) && disk[16][0] == 16 && disk[18][511] == 18 && !disk[19][0] && !disk[23][511] && disk[24][0] == 24 &&
		buf[0] == 16 && !buf[3 * 512], "the disk takes it: the front stays, zeros behind it (%d %d %d %d)", disk[16][0], disk[18][511], disk[19][0], disk[23][511]);
	CHECK(c_ClearBlock(3, 4096) && !disk[24][0] && !disk[31][511], "a good block: all zeros");
	heals = false;

	/* it fails with the line, alone and once more, then its sectors can be read */
	badblock = 12; badfor = 3;
	InitCache(2, 2, 4096);
	CHECK(!c_GetBlock(buf, 1, 4096) && buf[0] == 8 && buf[4 * 512] == 12 && buf[4095] == 15 && !badfor, "a block that can be read sector by sector is good (%d %d)", buf[0], buf[4 * 512]);
	badblock = BLOCKS; badfor = -1;
	FreeCache();
	volume.firstblock = 6;
}

int main(void)
{
	static uint8 buf[65536];
	error_t e;
	int i;

	for (i = 0; i < BLOCKS; i++)
		memset(disk[i], i, 512);
	InitCache(4, 1, 512);

	/* line 4 to 7 is cached, the read of line 8 to 11 breaks off at 10 */
	badblock = 10;
	c_GetBlock(buf, 5, 512);
	reads = 0;
	e = c_GetBlock(buf, 10, 512);
	CHECK(reads == 7 && !c_GetFront(buf, 10) && !buf[0] && !buf[511] && reads == 7, "the line, its blocks, for the bad one a good one and it again: %d reads", reads);
	CHECK(e && !c_GetBlock(buf, 5, 512) && buf[0] == 5, "after a read error block 5 is still block 5 (error %d, reads %d)", e, buf[0]);
	for (i = 8; i < 12; i++)
	{
		e = c_GetBlock(buf, i, 512);
		CHECK(i == 10 ? e : !e && buf[0] == i, "block %d beside bad block 10 (error %d, reads %d)", i, e, buf[0]);
	}
	memset(buf, 0xcc, 512);
	c_WriteBlock(buf, 9, 512);
	UpdateCache();
	CHECK(disk[8][0] == 8 && disk[9][0] == 0xcc && disk[10][0] == 10 && disk[11][0] == 11, "written without the bad block (%x %x %x %x)",
		  disk[8][0], disk[9][0], disk[10][0], disk[11][0]);
	wcount = 0;
	stored = 0;
	UpdateCache();
	CHECK(!wcount && tries && stored == tries, "a line that was written is not written again, the drive stores it (%d of %d writes)", stored, tries);
	c_WriteBlock(buf, 10, 512);
	UpdateCache();
	CHECK(!c_GetBlock(buf, 10, 512) && disk[10][0] == 0xcc && wcount == 4, "new contents for the bad block are written (%x, %u blocks)", disk[10][0], wcount);
	c_GetBlock(buf, 5, 512);
	c_GetBlock(buf, 10, 512);
	badblock = BLOCKS;
	CHECK(!c_GetBlock(buf, 14, 512) && buf[0] == 14, "the line read after it has no bad block (%d)", buf[0]);

	/* the partition starts with block 6, block 5 changes on the disk meanwhile */
	memset(buf, 0xaa, 512);
	c_WriteBlock(buf, 7, 512);
	memset(disk[5], 0xee, 512);
	c_GetBlock(buf, 20, 512);
	CHECK(wfirst == 6 && wcount == 2 && disk[7][0] == 0xaa && disk[6][0] == 6 && disk[5][0] == 0xee,
		  "line of the partition start reused: written from block 6 (from %u, %u blocks)", wfirst, wcount);
	memset(buf, 0xbb, 512);
	c_WriteBlock(buf, 6, 512);
	UpdateCache();
	CHECK(wfirst == 6 && wcount == 2 && disk[6][0] == 0xbb && disk[7][0] == 0xaa, "UpdateCache: the same (from %u, %u blocks)", wfirst, wcount);
	c_WriteBlock(buf, 9, 512);
	FreeCache();
	CHECK(wfirst == 8 && wcount == 4 && disk[9][0] == 0xbb && disk[8][0] == 8 && stored == tries, "another line: written whole and stored (from %u, %u blocks, %d of %d writes)", wfirst, wcount, stored, tries);

	/* the disk stops answering: the block read before tells it from a bad sector */
	InitCache(4, 2, 512);
	gone = -1;
	CHECK((i = first(20)) == 1000 * e_read_error, "nothing read before: only an error (%d)", i);
	/* the drive has just started, and answers from the last block of the line on: only the bad sector is bad */
	for (int bad = 0; bad < 2; bad++)
	{
		InitCache(4, 2, 512);
		gone = 4; badblock = bad ? 21 : BLOCKS;
		CHECK((i = first(20)) == 20 && (i = first(21)) == (bad ? 1000 * e_read_error : 21) && (i = first(22)) == 22, "a drive that starts late, %d sectors bad (%d)", bad, i);
	}
	badblock = BLOCKS;
	InitCache(4, 2, 512);
	gone = 5; reads = 0;
	CHECK((i = first(22)) == 1000 * e_read_error && reads == 5 && (i = first(24)) == 24, "no answer for all of the line: not tried again (%d, reads %d)", i, reads);
	gone = 0;
	InitCache(4, 2, 512);
	CHECK((i = first(20)) == 20, "block 20 (%d)", i);
	gone = 2;	/* the line and its first block */
	CHECK((i = first(24)) == 24, "answers again for the next read: block 24 is not bad (%d)", i);
	gone = -1;
	CHECK((i = first(28)) == -1000 * e_read_error, "gone: the scan ends (%d)", i);
	gone = 0;
	badblock = 28;
	CHECK((i = first(28)) == 1000 * e_read_error && (i = first(29)) == 29, "a bad sector: only an error (%d)", i);

	/* clearing blocks 25 to 27, 26 is bad: a write that fails, one that changes nothing, one that heals it */
	badblock = badwrite = 26;
	InitCache(4, 2, 512);
	CHECK((i = first(26)) == 1000 * e_read_error && !(i = cleared(25, 3)) && (i = first(26)) == 1000 * e_read_error, "a bad sector the disk does not take: stays bad (%d)", i);
	badwrite = BLOCKS;
	CHECK(!(i = cleared(25, 3)) && (i = first(26)) == 1000 * e_read_error && disk[27][0] == 27, "nor is it good because it was written (%d)", i);
	heals = true;
	CHECK((i = cleared(25, 3)) == 1 && !(i = first(26)) && !disk[25][0] && !disk[26][0] && !disk[27][511] && disk[24][0] == 24 && disk[28][0] == 28,
		  "one the disk takes: zeros in all three blocks and only there (%d)", i);
	heals = false;
	gone = -1;
	CHECK((i = cleared(25, 3)) == -1000 * e_read_error, "gone: the scan ends here too (%d)", i);
	gone = 0;
	badblock = BLOCKS;

	/* a block that cannot be written: the others of its line are */
	memset(buf, 0xbb, 4 * 512);
	c_WriteBlock(buf, 44, 4 * 512);
	badwrite = 45;
	UpdateCache();
	CHECK(disk[44][0] == 0xbb && disk[45][0] == 45 && disk[46][0] == 0xbb && disk[47][0] == 0xbb, "written without block 45 (%x %x %x %x)",
		  disk[44][0], disk[45][0], disk[46][0], disk[47][0]);
	badwrite = BLOCKS;
	UpdateCache();
	CHECK(disk[45][0] == 0xbb, "and that one as soon as the disk takes it (%x)", disk[45][0]);
	c_WriteBlock(buf, 48, 512);
	readonly = true;
	tries = 0;
	UpdateCache();
	CHECK(tries == 3, "nothing can be written: %d writes tried, not one for each block", tries);
	readonly = false;
	UpdateCache();

	/* and when neither of the two lines can be written */
	c_WriteBlock(buf, 32, 512);
	c_WriteBlock(buf, 36, 512);
	readonly = true;
	CHECK((i = first(36)) == 0xbb && (i = first(40)) == -1000 * e_write_error, "no line left to read into: the scan ends (%d)", i);
	readonly = false;
	UpdateCache();
	CHECK(disk[32][0] == 0xbb && disk[36][0] == 0xbb && disk[40][0] == 40, "what was written before is on the disk (%x %x %x)", disk[32][0], disk[36][0], disk[40][0]);

	/* a new cache that gets no memory: its lists name none of the freed lines */
	InitCache(4, 2, 512);
	c_GetBlock(buf, 20, 512);
	CHECK(!lineswithout && !aside, "the lines leave memory for the scan, %u bytes are still put aside after them", (unsigned)aside);
	bufs = 0;
	e = InitCache(4, 2, 512);
	CHECK(e == e_out_of_memory && !aside && IsMinListEmpty(&cache.LRUqueue) && IsMinListEmpty(&cache.LRUpool),
		  "no memory for the lines: an error and empty lists (error %d)", e);
	UpdateCache();
	bufs = 1;
	e = InitCache(4, 2, 512);
	CHECK(e == e_out_of_memory && !aside, "no memory for the data of any line: an error (%d)", e);
	bufs = 1000;
	tight = true;
	e = InitCache(4, 2, 512);
	CHECK(!e && !aside && lineswithout, "nothing left for a line: one gets a part of what was put aside (error %d)", e);
	tight = lineswithout = false;
	freemem = 1000000;	/* one bit for each of the 8000000 blocks */
	e = InitCache(4, 2, 512);
	CHECK(!e && !lineswithout && !aside && last == 0x40000, "too little for that bitmap: INFO works, the lines leave it memory too (error %d)", e);
	freemem = 0x3ffff;
	e = InitCache(4, 2, 512);
	CHECK(!e && !lineswithout && !aside, "a machine with 1 MB, no 256K in one piece (error %d)", e);
	freemem = 0x1ffff;
	e = InitCache(4, 2, 512);
	CHECK(e == e_out_of_memory && IsMinListEmpty(&cache.LRUpool), "no 128K: an error (%d)", e);
	freemem = ~(size_t)0 / 2;
	FreeCache();

	bigblocks(buf);
	volume.blocksize = 512; volume.blockshift = 9; volume.blocklogshift = 0;

	env.de_MaxTransfer = 2048;
	e = dev_GetBlocksDS(buf, 8, 10);
	CHECK(!e && scsi.count == 2 && scsi.op == 0x2800 && scsi.lba == 14 && scsi.sectors == 4, "Direct SCSI read, MaxTransfer 2048 (error %d, %d transfers)", e, scsi.count);
	scsi.count = 0;
	e = dev_WriteBlocksDS(buf, 8, 10);
	CHECK(!e && scsi.count == 2 && scsi.op == 0x2a00 && scsi.lba == 14 && scsi.sectors == 4, "Direct SCSI write, MaxTransfer 2048 (error %d, %d transfers)", e, scsi.count);

	/* the first part and then the whole transfer fail without an error, or so for ever; -1 is there from the command before */
	scsi.count = 0; hides = 2;
	memset(buf, 0, 4096);
	e = dev_GetBlocksDS(buf, 8, 10);
	CHECK(!e && scsi.count == 4 && buf[0] == 0x77 && buf[4095] == 0x77, "Direct SCSI, two errors that the device hides: error %d, %d transfers", e, scsi.count);
	scsi.count = 0; hides = 50;
	e = dev_WriteBlocksDS(buf, 8, 10);
	CHECK(e == e_write_error && scsi.count == 5, "Direct SCSI, only errors that it hides: error %d, %d transfers", e, scsi.count);
	scsi.count = 0; hides = -1;
	scsicmd.scsi_Actual = -1;
	e = dev_GetBlocksDS(buf, 8, 10);
	CHECK(!e && scsi.count == 2, "Direct SCSI, a device that leaves scsi_Actual alone: error %d, %d transfers", e, scsi.count);
	hides = 0;
	env.de_MaxTransfer = 256;
	scsi.count = 0;
	CHECK(dev_GetBlocksDS(buf, 8, 10) && dev_WriteBlocksDS(buf, 8, 10) && !scsi.count, "MaxTransfer under a block: an error, no transfer");

	/* the same with CMD_READ and CMD_WRITE, and with a MaxTransfer of four blocks */
	{
		static int i;

		for (i = 0; i < 4; i++)
		{
			env.de_MaxTransfer = i < 2 ? 256 : 2048;
			transfers = 0;
			e = setjmp(giveup) ? 99 : i % 2 ? dev_WriteBlocks(buf, 8, 10) : dev_GetBlocks(buf, 8, 10);
			CHECK(e == (i > 1 ? 0 : i ? e_write_error : e_read_error) && transfers == (i < 2 ? 0 : 2), "MaxTransfer %u, %s: error %d, %d transfers", env.de_MaxTransfer, i % 2 ? "write" : "read", e, transfers);
		}
	}

	scsi.capacity = BLOCKS - 1;
	CHECK(testread_ds(buf) && scsi.lba == BLOCKS - 1 && scsi.sectors == 1 && scsi.len == 512, "Direct SCSI test reads the last block (%u)", scsi.lba);
	CHECK(testread_td(buf), "CMD_READ test: accepted");
	dead = true;
	CHECK(!testread_ds(buf) && !testread_td(buf), "nothing transferred: neither mode is taken");
	dead = false;

	/* 4096 byte blocks of eight sectors */
	volume.blocksize = 4096; volume.blockshift = 12; volume.blocklogshift = 3;
	volume.lastblocknative = BLOCKS * 8 - 1;
	env.de_MaxTransfer = 41 * 512;
	scsi.count = 0;
	e = dev_GetBlocksDS(buf, 8, 10);
	CHECK(!e && scsi.count == 2 && scsi.lba == 120 && scsi.sectors == 24, "4096 byte blocks: whole blocks in native sectors (error %d, %d transfers, last from %u)", e, scsi.count, scsi.lba);
	scsi.capacity = volume.lastblocknative;
	CHECK(testread_ds(buf) && scsi.lba == (BLOCKS - 1) * 8 && scsi.sectors == 8 && scsi.len == 4096, "the test reads the last block whole (from %u, %u sectors)", scsi.lba, scsi.sectors);
	scsi.capacity--;
	CHECK(!testread_ds(buf), "a drive that ends before the last sector: not taken");
	e = dev_WriteBlocksDS(buf, 8, 10);
	CHECK(!e && scsi.op == 0x2a00 && scsi.lba == 120 && scsi.sectors == 24, "a write goes to the same native sectors (error %d, last from %u)", e, scsi.lba);

	/* a transfer across 8 GB: the high half of the offset goes with each part of it */
	env.de_MaxTransfer = 4 * 4096;
	for (i = 0; i < 6; i++)
	{
		static const UWORD command[] = { CMD_READ, CMD_WRITE, TD_READ64, TD_WRITE64, NSCMD_TD_READ64, NSCMD_TD_WRITE64 };
		uint32 nr = i < 2 ? 1000 : 0x1ffffc;

		volume.td64mode = i / 2 == 1; volume.nsdmode = i / 2 == 2;
		transfers = 0;
		e = i % 2 ? dev_WriteBlocks(buf, 8, nr) : dev_GetBlocks(buf, 8, nr);
		CHECK(!e && transfers == 2 && sent[0].io_Command == command[i] && sent[1].io_Command == command[i] && sent[0].io_Offset == nr << 12 && sent[1].io_Offset == (nr + 4) << 12 &&
			sent[1].io_Data == buf + 4 * 4096 && (i < 2 || (sent[0].io_Actual == 1 && sent[1].io_Actual == 2)), "command %x: offsets %x %x, high %u %u", sent[1].io_Command, sent[0].io_Offset, sent[1].io_Offset, sent[0].io_Actual, sent[1].io_Actual);

		/* the first part and then the whole transfer fail without an error, or so for ever; -1 is there from the command before */
		transfers = 0; hides = 2;
		memset(buf, 0, 8 * 4096);
		e = i % 2 ? dev_WriteBlocks(buf, 8, nr) : dev_GetBlocks(buf, 8, nr);
		CHECK(!e && transfers == 4 && buf[0] == 0x77 && buf[8 * 4096 - 1] == 0x77, "command %x, two errors that the device hides: error %d, %d transfers", command[i], e, transfers);
		transfers = 0; hides = 50;
		e = i % 2 ? dev_WriteBlocks(buf, 8, nr) : dev_GetBlocks(buf, 8, nr);
		CHECK(e == (i % 2 ? e_write_error : e_read_error) && transfers == 5, "command %x, only errors that it hides: error %d, %d transfers", command[i], e, transfers);
		transfers = 0; hides = -1;
		io.iotd_Req.io_Actual = -1;
		e = i % 2 ? dev_WriteBlocks(buf, 8, nr) : dev_GetBlocks(buf, 8, nr);
		CHECK(!e && transfers == 2, "command %x, a device that leaves io_Actual alone: error %d, %d transfers", command[i], e, transfers);
		hides = 0;
	}

	if (fails) { printf("pfsdoctor_device_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor keeps its cache right after a read error and off the partition before, Direct SCSI in native sectors\n");
	return 0;
}
