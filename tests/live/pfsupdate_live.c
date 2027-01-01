/* LIVE @src tools/rdbblk.c @func SetSum @func Valid @func Get @func Form @src tools/pfsupdate.c @func DoBlk @func Put @func Segs @func Same @func Mark @func Custom @func HandlerVersion @func InstallFS
 *
 * pfsupdate writes a handler into an RDB in memory, laid out like that of a
 * card in use.
 *  - The FSHD of the partition's DosType gets the new version, stack 8192 and
 *    new blocks above HighRDSKBlock; the old blocks stay as they were.
 *  - A power cut after any write leaves the old or the new handler whole,
 *    read the way the card's device loads it.
 *  - A bad read back switches nothing; a device without CMD_UPDATE is fine.
 *  - A read that fails, also one that tells it only with -1 in io_Actual, ends the run:
 *    what is in the RDB is not taken for a normal handler then.
 *  - The same version is replaced only when its contents differ (a beta).
 *  - One for large files is replaced by another only with FORCE, and so is a -custom one,
 *    also that of release 3.1: it has a normal one whole in its code.
 *  - CHECK, before every case here: the answer of the real run, nothing written.
 *  - The same handler or a newer version, no RDSK, an unreadable block 0, 1024 byte blocks,
 *    bad blocks, too little room, a partition starting within the new blocks,
 *    a non PFS DosType, no FSHD for it, two FSHDs for it, an RDB block above
 *    HighRDSKBlock or damaged, a looping chain: nothing written.
 *  - HandlerVersion takes N.M only from the $VER of a PFS3 handler.
 *  - Form takes only one CODE hunk of an even number of longs, RELOC32 into
 *    it and END: what the card's device loads without hanging.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include "live.h"

#define BLK 512
#define LONGS (BLK / 4)
#define SEGLONGS 123
#define STACK 8192
#define PF_STACKSIZE 0x10
#define NONE 0xffffffff
#define FSNAME "Professional-File-System-III "
#define LARGEFILE "PFS3AIO-LARGEFILE"
enum { FS_DONE, FS_ALREADY, FS_NORDB, FS_NOFS, FS_NOROOM, FS_IOERR, FS_NODRIVE, FS_NODEV, FS_NOMEM, FS_BADRDB, FS_TWOFS, FS_OTHER, FS_LARGE, FS_CUSTOM };
#define IDNAME_RIGIDDISK 0x5244534B
#define IDNAME_PARTITION 0x50415254
#define IDNAME_FILESYSHEADER 0x46534844
#define IDNAME_LOADSEG 0x4C534547
#define RDB_LOCATION_LIMIT 16
#define CMD_READ 2
#define CMD_WRITE 3
#define CMD_UPDATE 4
#define IOERR_NOCMD (-3)
#define HUNK_CODE 1001
#define HUNK_RELOC32 1004
#define HUNK_DEBUG 1009
#define HUNK_END 1010
#define HUNK_HEADER 1011
#define HUNK_RELOC32SHORT 1020
#define DE_SIZEBLOCK 1
#define DE_NUMHEADS 3
#define DE_BLKSPERTRACK 5
#define DE_LOWCYL 9
struct PartitionBlock { ULONG pb_ID, pb_SummedLongs, pb_ChkSum, pb_HostID, pb_Next, pb_Reserved[27], pb_Environment[20]; };

struct RigidDiskBlock {
	ULONG rdb_ID, rdb_SummedLongs; LONG rdb_ChkSum;
	ULONG rdb_HostID, rdb_BlockBytes, rdb_Flags, rdb_BadBlockList, rdb_PartitionList,
		rdb_FileSysHeaderList, rdb_DriveInit, rdb_Reserved1[6], rdb_Cylinders, rdb_Sectors,
		rdb_Heads, rdb_Interleave, rdb_Park, rdb_Reserved2[3], rdb_WritePreComp,
		rdb_ReducedWrite, rdb_StepRate, rdb_Reserved3[5], rdb_RDBBlocksLo, rdb_RDBBlocksHi,
		rdb_LoCylinder, rdb_HiCylinder, rdb_CylBlocks, rdb_AutoParkSeconds, rdb_HighRDSKBlock;
};
struct FileSysHeaderBlock {
	ULONG fhb_ID, fhb_SummedLongs; LONG fhb_ChkSum;
	ULONG fhb_HostID, fhb_Next, fhb_Flags, fhb_Reserved1[2], fhb_DosType, fhb_Version,
		fhb_PatchFlags, fhb_Type, fhb_Task, fhb_Lock, fhb_Handler, fhb_StackSize;
	LONG fhb_Priority, fhb_Startup, fhb_SegListBlocks, fhb_GlobalVec;
};

/* ---- the disk: blocks, a write log, a power cut, a bad read back ---------- */
#define NB 400
static ULONG disk[NB][LONGS], before[NB][LONGS];
static int nwrites, cutafter, cut, unsynced, nunsynced;
static ULONG badread, readerr;
static BYTE updateerr;
static struct IORequest { UWORD io_Command; void *io_Data; ULONG io_Length, io_Offset, io_Actual; BYTE io_Error; } iob, *io = &iob;
static ULONG nreads, failat;
static BOOL hidden;		/* the read failat fails without an error, as on a card of Emu68 */

static BOOL device(UWORD cmd, ULONG blk, ULONG *buf)
{
	if (cut || blk >= NB || (cmd == CMD_READ && blk == readerr))
		return FALSE;
	if (cmd == CMD_READ)
	{
		nunsynced += unsynced;
		memcpy(buf, disk[blk], BLK);
		if (blk == badread)
			buf[100] ^= 1;
		return TRUE;
	}
	if (cmd == CMD_WRITE)
	{
		if (nwrites == cutafter)
		{
			cut = 1;
			return FALSE;
		}
		memcpy(disk[blk], buf, BLK);
		nwrites++;
		unsynced = 1;
		return TRUE;
	}
	if ((iob.io_Error = updateerr))
		return FALSE;
	unsynced = 0;
	return cmd == CMD_UPDATE;
}

/* leaves io_Actual alone, as some devices do */
static BYTE DoIO(struct IORequest *r)
{
	r->io_Error = 0;
	if (r->io_Command == CMD_READ && ++nreads == failat)
	{
		if (hidden)
			r->io_Actual = -1;
		return r->io_Error = !hidden;
	}
	if (!device(r->io_Command, r->io_Offset / BLK, r->io_Data) && !r->io_Error)
		r->io_Error = 1;
	return r->io_Error;
}

#include "gen/SetSum.c"
#include "gen/Valid.c"
#include "gen/DoBlk.c"
#include "gen/Put.c"
#include "gen/Get.c"
#include "gen/Segs.c"
#include "gen/Same.c"
#include "gen/Mark.c"
#include "gen/Custom.c"
#include "gen/HandlerVersion.c"
#include "gen/Form.c"
#include "gen/InstallFS.c"

/* ---- an RDB like the card's, built without the code under test ------------ */
#define PFS3 0x50465303
#define FFS 0x444F5303
#define SFS 0x53465300
#define OLDVER 0x00130002	/* 19.2 */
#define NEWVER 0x001A0000	/* 26.0 */
#define OLDN 14780		/* longs of 19.2: 121 LSEG blocks */
#define NEWN 19560		/* longs of 26.0: 160 LSEG blocks */
#define SFSVER 0x00010125	/* 1.293 */
#define SFSN 300

static ULONG olddata[OLDN], newdata[NEWN], sfsdata[SFSN];

static void sum(ULONG *b)
{
	ULONG i, s = 0;

	b[2] = 0;
	for (i = 0; i < b[1]; i++)
		s += b[i];
	b[2] = -s;
}

/* an FSHD at blk with its LSEG blocks after it; the next free block */
static ULONG putfs(ULONG blk, ULONG dostype, ULONG ver, ULONG *data, ULONG n, ULONG next)
{
	struct FileSysHeaderBlock *f = (struct FileSysHeaderBlock *)disk[blk];
	ULONG segs = (n + SEGLONGS - 1) / SEGLONGS, i, k;

	f->fhb_ID = IDNAME_FILESYSHEADER;
	f->fhb_SummedLongs = 64;
	f->fhb_HostID = 7;
	f->fhb_Next = next;
	f->fhb_DosType = dostype;
	f->fhb_Version = ver;
	f->fhb_PatchFlags = 0x180;
	f->fhb_GlobalVec = -1;
	f->fhb_SegListBlocks = blk + 1;
	strcpy((char *)disk[blk] + 172, "pfs3aio");
	sum(disk[blk]);
	for (i = 0; i < segs; i++)
	{
		ULONG *l = disk[blk + 1 + i];
		k = n - i * SEGLONGS < SEGLONGS ? n - i * SEGLONGS : SEGLONGS;
		l[0] = IDNAME_LOADSEG;
		l[1] = 5 + k;
		l[3] = 7;
		l[4] = i + 1 < segs ? blk + 2 + i : NONE;
		memcpy(l + 5, data + i * SEGLONGS, k * 4);
		sum(l);
	}
	return blk + 1 + segs;
}

/* a PART block at blk for a partition from cylinder lowcyl of blocks
 * blocks of sizeblock longs (one head) */
static void part(ULONG blk, ULONG lowcyl, ULONG blocks, ULONG sizeblock)
{
	struct PartitionBlock *p = (struct PartitionBlock *)disk[blk];

	memset(p, 0, BLK);
	p->pb_ID = IDNAME_PARTITION;
	p->pb_SummedLongs = 64;
	p->pb_HostID = 7;
	p->pb_Next = NONE;
	p->pb_Environment[DE_SIZEBLOCK] = sizeblock;
	p->pb_Environment[DE_NUMHEADS] = 1;
	p->pb_Environment[DE_BLKSPERTRACK] = blocks;
	p->pb_Environment[DE_LOWCYL] = lowcyl;
	sum(disk[blk]);
}

/* RDSK at block at; the PFS3 FSHD alone (0), after an SFS one (1) or before it (2) */
static struct RigidDiskBlock *mkrdb(ULONG at, int layout)
{
	struct RigidDiskBlock *r = (struct RigidDiskBlock *)disk[at];
	ULONG free;

	memset(disk, 0, sizeof disk);
	nwrites = cut = unsynced = nunsynced = updateerr = 0;
	cutafter = -1;
	badread = readerr = NONE;
	nreads = failat = 0;
	iob.io_Actual = -1;		/* of a command before this one */
	r->rdb_ID = IDNAME_RIGIDDISK;
	r->rdb_SummedLongs = 64;
	r->rdb_HostID = 7;
	r->rdb_BlockBytes = BLK;
	r->rdb_Flags = 2;
	r->rdb_BadBlockList = NONE;
	r->rdb_PartitionList = at + 1;
	r->rdb_FileSysHeaderList = at + 2;
	r->rdb_DriveInit = NONE;
	r->rdb_RDBBlocksHi = NB - 1;
	r->rdb_LoCylinder = 2;
	r->rdb_CylBlocks = NB / 2;
	part(at + 1, 2, NB / 2, 128);	/* from block NB, as the RDSK says */
	free = at + 2;
	if (layout == 1)
		free = putfs(free, SFS, SFSVER, sfsdata, SFSN, free + 1 + (SFSN + SEGLONGS - 1) / SEGLONGS);
	free = putfs(free, PFS3, OLDVER, olddata, OLDN, layout == 2 ? free + 1 + (OLDN + SEGLONGS - 1) / SEGLONGS : NONE);
	if (layout == 2)
		free = putfs(free, SFS, SFSVER, sfsdata, SFSN, NONE);
	r->rdb_HighRDSKBlock = free - 1;
	sum(disk[at]);
	memcpy(before, disk, sizeof disk);
	return r;
}

/* What the card's device loads for dostype: the first FSHD with it and its
 * LSEG chain, each block checked; the version, 0 for a broken RDB */
static ULONG load(ULONG dostype, ULONG *out, ULONG *n, struct FileSysHeaderBlock **fhb)
{
	ULONG at, blk, i, s, k;

	for (at = 0; at < RDB_LOCATION_LIMIT; at++)
	{
		for (i = s = 0; i < disk[at][1] && i < LONGS; i++)
			s += disk[at][i];
		if (disk[at][0] == IDNAME_RIGIDDISK && !s)
			break;
	}
	if (at == RDB_LOCATION_LIMIT)
		return 0;
	for (blk = disk[at][8], k = 0; blk != NONE && blk < NB && k < NB; blk = disk[blk][4], k++)
	{
		for (i = s = 0; i < disk[blk][1] && i < LONGS; i++)
			s += disk[blk][i];
		if (disk[blk][0] != IDNAME_FILESYSHEADER || s)
			return 0;
		if (disk[blk][8] != dostype)
			continue;
		*fhb = (struct FileSysHeaderBlock *)disk[blk];
		*n = 0;
		for (blk = disk[blk][18], k = 0; blk != NONE; blk = disk[blk][4], k++)
		{
			if (blk >= NB || k >= NB || disk[blk][0] != IDNAME_LOADSEG || disk[blk][1] < 5 || disk[blk][1] > LONGS ||
				blk > disk[at][38])
				return 0;
			for (i = s = 0; i < disk[blk][1]; i++)
				s += disk[blk][i];
			if (s)
				return 0;
			memcpy(out + *n, disk[blk] + 5, (disk[blk][1] - 5) * 4);
			*n += disk[blk][1] - 5;
		}
		return (*fhb)->fhb_Version;
	}
	return 0;
}

static ULONG got[NB * SEGLONGS];

/* the old or the new handler, whole */
static int whole(ULONG dostype)
{
	struct FileSysHeaderBlock *f;
	ULONG n, v = load(dostype, got, &n, &f);

	if (v == OLDVER)
		return n == OLDN && !memcmp(got, olddata, sizeof olddata) && f->fhb_StackSize == 0 ? 1 : 0;
	if (v == NEWVER)
		return n == NEWN && !memcmp(got, newdata, sizeof newdata) && f->fhb_StackSize == STACK &&
			f->fhb_PatchFlags == (0x180 | PF_STACKSIZE) && f->fhb_GlobalVec == -1 && f->fhb_HostID == 7 &&
			!strcmp((char *)f + 172, "pfs3aio") ? 2 : 0;
	return 0;
}

static ULONG buf[4 * LONGS];

static LONG force;

static LONG run(ULONG dostype, ULONG ver)
{
	int w = nwrites;
	LONG c = InstallFS(dostype, ver, newdata, NEWN, buf, force, 1), r;

	CHECK(nwrites == w && !cut, "CHECK writes");
	r = InstallFS(dostype, ver, newdata, NEWN, buf, force, 0);
	CHECK(c == (r == FS_DONE || r == FS_IOERR ? FS_OTHER : r), "CHECK says %d, the run %d", (int)c, (int)r);
	return r;
}

static int untouched(ULONG from, ULONG to)
{
	return !memcmp(disk[from], before[from], (to - from + 1) * BLK);
}

static BOOL form(const ULONG *w, ULONG n)
{
	ULONG *p = malloc(n * 4 + 1);	/* n longs (a byte more for n 0): ASan catches an overread */
	BOOL r;

	memcpy(p, w, n * 4);
	r = Form(p, n);
	free(p);
	return r;
}

static ULONG vof(const char *s)
{
	size_t len = strlen(s);
	UBYTE *p = malloc(len);		/* exactly the string, no NUL: an overread is caught by ASan */
	ULONG v;

	memcpy(p, s, len);
	v = HandlerVersion(p, p + len);
	free(p);
	return v;
}

int main(void)
{
	struct RigidDiskBlock *r;
	LONG res;
	ULONG i, w, first, last, high0;
	int sawold, sawnew;

	CHECK(offsetof(struct RigidDiskBlock, rdb_RDBBlocksHi) == 132 && offsetof(struct RigidDiskBlock, rdb_HighRDSKBlock) == 152 &&
		  offsetof(struct FileSysHeaderBlock, fhb_StackSize) == 60 && offsetof(struct FileSysHeaderBlock, fhb_SegListBlocks) == 72 &&
		  offsetof(struct PartitionBlock, pb_Environment) == 128,
		  "the test's block layout is the NDK's");
	for (i = 0; i < OLDN; i++) olddata[i] = 0x19000000 + i;
	for (i = 0; i < NEWN; i++) newdata[i] = 0x21000000 + i;
	for (i = 0; i < SFSN; i++) sfsdata[i] = 0x40000000 + i;

	/* FSHD first in the chain, as on the card */
	r = mkrdb(0, 0);
	high0 = r->rdb_HighRDSKBlock;
	first = high0 + 1;
	last = first + 160;
	res = run(PFS3, NEWVER);
	CHECK(res == FS_DONE && whole(PFS3) == 2, "first in chain: the new handler is loaded (result %d)", (int)res);
	CHECK(nunsynced == 0, "first in chain: %d read backs without CMD_UPDATE after the write", nunsynced);
	CHECK(r->rdb_FileSysHeaderList == first && r->rdb_HighRDSKBlock == last && nwrites == 162,
		  "first in chain: RDSK points to block %lu and ends at %lu, one write per block (list %lu, high %lu, %d writes)",
		  (unsigned long)first, (unsigned long)last, (unsigned long)r->rdb_FileSysHeaderList,
		  (unsigned long)r->rdb_HighRDSKBlock, nwrites);
	CHECK(untouched(1, high0) && untouched(last + 1, NB - 1), "first in chain: the old handler and the rest stay as they were");
	CHECK(disk[last][1] == 5 + NEWN - 159 * SEGLONGS && disk[last][4] == NONE && disk[first + 1][1] == LONGS &&
		  disk[first + 1][3] == 7 && disk[first][18] == first + 1 && disk[first][4] == NONE,
		  "first in chain: the last LSEG sums only its data, the others the whole block");

	/* FSHD second, after an SFS one */
	r = mkrdb(0, 1);
	high0 = r->rdb_HighRDSKBlock;
	first = high0 + 1;
	res = run(PFS3, NEWVER);
	CHECK(res == FS_DONE && whole(PFS3) == 2 && r->rdb_FileSysHeaderList == 2 && disk[2][4] == first &&
		  r->rdb_HighRDSKBlock == first + 160 && nwrites == 163,
		  "second in chain: the FSHD before it points to the new one (result %d, %d writes)", (int)res, nwrites);
	{
		struct FileSysHeaderBlock *f;
		ULONG n;
		CHECK(load(SFS, got, &n, &f) == SFSVER && n == SFSN && !memcmp(got, sfsdata, sizeof sfsdata),
			  "second in chain: the SFS handler before it is loaded as before");
		r = mkrdb(0, 2);
		high0 = r->rdb_HighRDSKBlock;
		res = run(PFS3, NEWVER);
		CHECK(res == FS_DONE && whole(PFS3) == 2 && r->rdb_FileSysHeaderList == high0 + 1 && load(SFS, got, &n, &f) == SFSVER &&
			  n == SFSN && !memcmp(got, sfsdata, sizeof sfsdata),
			  "first of two: the new FSHD keeps the chain to the SFS one after it (result %d)", (int)res);
	}

	/* a power cut after each write */
	for (w = 0; w < 2; w++)
	{
		sawold = sawnew = 0;
		for (i = 0; i < 162 + w; i++)
		{
			mkrdb(0, w);
			cutafter = i;
			run(PFS3, NEWVER);
			res = whole(PFS3);
			CHECK(res, "%s, power cut after write %lu: the handler is broken", w ? "second" : "first", (unsigned long)i);
			sawold += res == 1;
			sawnew += res == 2;
		}
		CHECK(sawold == 162 + (int)w && sawnew == 0, "%s: only the last write switches (old %d, new %d)", w ? "second" : "first", sawold, sawnew);
	}

	/* a bad read back of an LSEG: no switch */
	mkrdb(0, 0);
	badread = 124 + 7;
	res = run(PFS3, NEWVER);
	CHECK(res == FS_IOERR && untouched(0, 123) && whole(PFS3) == 1 && nwrites == 8,
		  "bad read back: stops at that block, RDSK and the old handler stay (result %d, %d writes)", (int)res, nwrites);

	/* each read fails once, with an error (0) or without (1): a normal handler in the RDB, one for large files, a -custom one */
	for (i = 0; i < 6; i++)
	{
		if (i / 2 == 1)
			memcpy(olddata + 5 * SEGLONGS - 2, LARGEFILE, sizeof LARGEFILE - 1);
		if (i / 2 == 2)
			olddata[24] = HUNK_HEADER;
		for (w = 1; w; w++)
		{
			mkrdb(0, 0);
			failat = w; hidden = i & 1;
			res = InstallFS(PFS3, NEWVER, newdata, NEWN, buf, 0, 0);
			if (nreads < w)
				break;
			CHECK(res == (w == 1 ? FS_NORDB : FS_IOERR) && (i < 2 || !nwrites), "case %lu, read %lu fails: result %d, %d writes",
				  (unsigned long)i, (unsigned long)w, (int)res, nwrites);
		}
		CHECK(w > 120 && res == (i < 2 ? FS_DONE : i < 4 ? FS_LARGE : FS_CUSTOM), "case %lu, no read fails: result %d", (unsigned long)i, (int)res);
		for (w = 0; w < 6 * SEGLONGS; w++) olddata[w] = 0x19000000 + w;
	}

	/* CMD_UPDATE: a device without it writes; another error stops */
	mkrdb(0, 0);
	updateerr = IOERR_NOCMD;
	res = run(PFS3, NEWVER);
	CHECK(res == FS_DONE && whole(PFS3) == 2, "no CMD_UPDATE (IOERR_NOCMD): written (result %d)", (int)res);
	mkrdb(0, 0);
	updateerr = -1;
	res = run(PFS3, NEWVER);
	CHECK(res == FS_IOERR && untouched(0, 123) && nwrites == 1, "CMD_UPDATE fails: stops (result %d)", (int)res);

	/* refused, nothing written */
	mkrdb(0, 0);
	CHECK(run(PFS3, OLDVER - 1) == FS_ALREADY && nwrites == 0, "an older version: already");
	mkrdb(0, 0);
	force = 1;
	res = run(PFS3, OLDVER - 1);
	{
		struct FileSysHeaderBlock *f;

		CHECK(res == FS_DONE && nwrites == 162 && load(PFS3, got, &w, &f) == OLDVER - 1 && w == NEWN &&
			  run(PFS3, OLDVER - 1) == FS_ALREADY, "FORCE: an older version is written once (result %d)", (int)res);
	}
	/* the same version in the RDB, without and with FORCE: the same longs, the
	 * first or the last one other, one less, one LSEG block more */
	for (i = 0; i < 10; i++)
	{
		r = mkrdb(0, 0);
		putfs(2, PFS3, NEWVER, newdata, NEWN - (i / 2 == 3), NONE);
		if (i / 2 == 1)
			disk[3][5] ^= 1;
		if (i / 2 == 2)
			disk[162][disk[162][1] - 1] ^= 1;
		if (i / 2 == 4)
		{
			memcpy(disk[163], disk[162], BLK);
			disk[162][4] = 163;
		}
		sum(disk[3]);
		sum(disk[162]);
		r->rdb_HighRDSKBlock = 163;
		sum(disk[0]);
		force = i & 1;
		res = run(PFS3, NEWVER);
		CHECK(i < 2 ? res == FS_ALREADY && nwrites == 0 : res == FS_DONE && nwrites == 162 && whole(PFS3) == 2,
			  "the same version, case %lu: result %d, %d writes", (unsigned long)i, (int)res, nwrites);
	}
	/* the old handler is one for large files: its mark over the end of LSEG block 5 in every way, behind the start of another one */
	for (i = 0; i <= sizeof LARGEFILE; i++)
	{
		char *at = (char *)(olddata + 5 * SEGLONGS) - i, keep[32], *new = (char *)(newdata + 77);

		memcpy(keep, at - 8, sizeof keep);
		memcpy(at - 8, "PFS3AIO-" LARGEFILE, 7 + sizeof LARGEFILE);
		force = 0;
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == FS_LARGE && nwrites == 0, "large files, %lu bytes in one block: another handler is refused", (unsigned long)i);
		force = 1;
		CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "large files, FORCE: written");
		force = 0;
		at[sizeof LARGEFILE - 2] ^= 1;
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == FS_DONE, "one letter of the mark is other: written");
		at[sizeof LARGEFILE - 2] ^= 1;
		memcpy(new, LARGEFILE, sizeof LARGEFILE - 1);
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "large files, the new one too: written");
		memcpy(at - 8, keep, sizeof keep);
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "only the new one for large files: written");
		for (w = 77; w < 85; w++) newdata[w] = 0x21000000 + w;
	}
	/* a -custom one (19.2: long 23 of the file, 26: 24), behind that start it is only data */
	for (i = 0; i < 4; i++)
	{
		static const int at[] = { 23, 24, 63, 64 };

		olddata[at[i]] = HUNK_HEADER;
		olddata[0] = newdata[0] = HUNK_HEADER;		/* every file starts with one */
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == (i < 3 ? FS_CUSTOM : FS_DONE) && !nwrites == (i < 3), "a custom handler in the RDB, long %d: another one is refused", at[i]);
		force = 1;
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "a custom handler, FORCE: written");
		force = 0;
		newdata[24] = HUNK_HEADER;
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "a custom handler, the new one too: written");
		olddata[at[i]] = 0x19000000 + at[i];
		mkrdb(0, 0);
		CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "only the new one is custom: written");
		olddata[0] = 0x19000000; newdata[0] = 0x21000000; newdata[24] = 0x21000018;
	}
	mkrdb(0, 0);
	CHECK(run(FFS, NEWVER) == FS_NOFS && run(0x50465302, NEWVER) == FS_NOFS && nwrites == 0,
		  "a DOS partition, or no FSHD for the DosType: no filesystem");
	mkrdb(0, 1);
	CHECK(run(SFS, NEWVER) == FS_NOFS && nwrites == 0, "an SFS partition with SFS 1.x in the RDB: not replaced");
	mkrdb(0, 0);
	disk[2][4] = 2;		/* a chain that loops, DosType never found */
	sum(disk[2]);
	CHECK(run(0x50465302, NEWVER) == FS_BADRDB && nwrites == 0, "a looping FSHD chain ends: not consistent");
	mkrdb(0, 1);
	disk[2][8] = PFS3;	/* the SFS FSHD before it now for PFS\3 too */
	sum(disk[2]);
	CHECK(run(PFS3, NEWVER) == FS_TWOFS && run(PFS3, OLDVER) == FS_TWOFS && nwrites == 0,
		  "two FSHDs for the DosType (brcm-sdhc 1.5 keeps the last): refused, also as already");
	mkrdb(0, 1);
	disk[2][20] ^= 1;	/* the SFS FSHD before it damaged: brcm-sdhc 1.5 hangs on it */
	CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0, "a damaged FSHD in the chain: not consistent");
	mkrdb(0, 1);
	disk[2][1] = 0;		/* the SFS FSHD before it sums no longs, so any content passes the sum */
	CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0, "an FSHD with SummedLongs 0: not consistent");
	mkrdb(0, 0);
	disk[123][4] = 3;	/* the last LSEG back to the first */
	sum(disk[123]);
	CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0, "a looping LSEG chain ends: not consistent");

	/* an RDB block above HighRDSKBlock would be overwritten */
	for (i = 0; i < 4; i++)
	{
		static const ULONG high[] = { 0, 1, 100, 124 };
		r = mkrdb(0, i == 3 ? 2 : 0);
		r->rdb_HighRDSKBlock = high[i];
		sum(disk[0]);
		CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0,
			  "HighRDSKBlock %lu below a used block: not consistent", (unsigned long)high[i]);
	}
	r = mkrdb(0, 0);
	r->rdb_DriveInit = 200;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0, "DriveInit above HighRDSKBlock: not consistent");
	r = mkrdb(0, 0);
	r->rdb_PartitionList = 200;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0, "a PART block above HighRDSKBlock: not consistent");
	mkrdb(0, 0);
	disk[1][40] ^= 1;
	CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0, "a damaged PART block: not consistent");
	mkrdb(0, 0);
	disk[1][4] = 1;
	sum(disk[1]);
	CHECK(run(PFS3, NEWVER) == FS_BADRDB && nwrites == 0, "a looping PART chain ends: not consistent");

	/* a partition that starts within the new blocks (last one is 284) */
	{
		static const ULONG cyl[][3] = { { 284, 128, FS_NOROOM }, { 285, 128, FS_DONE }, { 142, 256, FS_NOROOM },
			{ 143, 256, FS_DONE }, { 1000, 0, FS_NOROOM } };
		for (i = 0; i < 5; i++)
		{
			mkrdb(0, 0);
			part(1, cyl[i][0], 1, cyl[i][1]);
			res = run(PFS3, NEWVER);
			CHECK(res == (LONG)cyl[i][2] && (res == FS_DONE ? whole(PFS3) == 2 : nwrites == 0),
				  "a partition from cylinder %lu of %lu longs per block: result %d", (unsigned long)cyl[i][0],
				  (unsigned long)cyl[i][1], (int)res);
		}
	}

	mkrdb(0, 0);
	memset(disk[0], 0, BLK);
	CHECK(run(PFS3, NEWVER) == FS_NORDB && nwrites == 0, "no RDSK: no RDB");
	mkrdb(0, 0);
	readerr = 0;
	CHECK(run(PFS3, NEWVER) == FS_NORDB && nwrites == 0, "block 0 unreadable (not a disk): no RDB");
	r = mkrdb(0, 0);
	r->rdb_BlockBytes = 1024;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_NORDB && nwrites == 0, "1024 byte blocks: no RDB");
	r = mkrdb(0, 0);
	r->rdb_BadBlockList = 200;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_NORDB && nwrites == 0, "a bad block list: no RDB");
	r = mkrdb(15, 0);
	r->rdb_HighRDSKBlock = 14;
	sum(disk[15]);
	CHECK(run(PFS3, NEWVER) == FS_NORDB && nwrites == 0, "high block below RDSK: no RDB");

	r = mkrdb(15, 0);
	high0 = r->rdb_HighRDSKBlock;
	res = run(PFS3, NEWVER);
	CHECK(res == FS_DONE && whole(PFS3) == 2 && r->rdb_HighRDSKBlock == high0 + 161 && untouched(0, 14),
		  "RDSK in block 15: written back there (result %d)", (int)res);

	r = mkrdb(0, 0);
	r->rdb_RDBBlocksHi = r->rdb_HighRDSKBlock + 160;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_NOROOM && nwrites == 0, "one block short in the RDB area: no room");
	r->rdb_RDBBlocksHi++;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "exactly enough blocks in the RDB area: written");
	r = mkrdb(0, 0);
	r->rdb_LoCylinder = 1;
	r->rdb_CylBlocks = r->rdb_HighRDSKBlock + 161;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_NOROOM && nwrites == 0, "the partition starts on the last new block: no room");
	r->rdb_CylBlocks++;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_DONE, "the partition starts after the last new block: written");
	r = mkrdb(0, 0);
	r->rdb_HighRDSKBlock = r->rdb_RDBBlocksHi = 0xffffffff;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_NOROOM && nwrites == 0, "high block at the end of the RDB area: no room");
	r = mkrdb(0, 0);
	r->rdb_RDBBlocksHi = 100;
	sum(disk[0]);
	CHECK(run(PFS3, NEWVER) == FS_NOROOM && nwrites == 0, "high block above the RDB area: no room");

	mkrdb(0, 0);
	disk[2][18] = NONE;	/* an FSHD without a handler: nothing to look into for a large file or -custom one */
	sum(disk[2]);
	CHECK(run(PFS3, NEWVER) == FS_DONE && whole(PFS3) == 2, "a filesystem without blocks: written");

	mkrdb(0, 0);
	disk[2][8] = 0x50445303;	/* PDS\3 */
	sum(disk[2]);
	CHECK(run(0x50445303, NEWVER) == FS_DONE && whole(0x50445303) == 2, "a PDS\\3 partition: written");

	CHECK(vof("..$VER: Professional-File-System-III 26.0 PFS3AIO-VERSION (3.12.2026) written") == NEWVER &&
		  vof("$VER: Professional-File-System-III 19.2 PFS3AIO-VERSION") == OLDVER &&
		  vof("$VER:  Professional-File-System-III 21") == 21 << 16,
		  "HandlerVersion: N.M of a PFS3 handler");
	CHECK(!vof("$VER: pfsdoctor 26.0") && !vof("$VER: Professional-File-System-XYZ 26.0") && !vof("$VER: PFS-III 26.0 BETA") && !vof("Professional-File-System-III 26.0") &&
		  !vof("$VER: Professional-File-System-III ") && !vof("$VER: Professional-File-System-III") && !vof("$VE") && !vof(""),
		  "HandlerVersion: 0 for another program, no $VER or a cut string");

	{
		/* header, 1 hunk 0-0 of 2 longs; CODE; RELOC32 1 x hunk 0 offset 4; END */
		static const ULONG ok[] = { HUNK_HEADER, 0, 1, 0, 0, 2, HUNK_CODE, 2, 0x4e754e75, 0,
			HUNK_RELOC32, 1, 0, 4, 0, HUNK_END };
		static const ULONG norel[] = { HUNK_HEADER, 0, 1, 0, 0, 2, HUNK_CODE, 2, 0x4e754e75, 0, HUNK_END };
		ULONG w[sizeof ok / 4 + 4], n = sizeof ok / 4;
		int bad = 0;

		CHECK(form(ok, n) && form(norel, sizeof norel / 4), "Form: one CODE hunk with or without RELOC32");
		for (i = 0; i < n; i++)
			bad += form(ok, i);
		memcpy(w, ok, sizeof ok);
		w[n] = 0;
		bad += form(w, n + 1);
		CHECK(!bad, "Form: %d of the cut files or one with a long more taken", bad);
#define FORMS(at, v) (memcpy(w, ok, sizeof ok), w[at] = (v), form(w, n))
		CHECK(!FORMS(0, 0) && !FORMS(1, 1) && !FORMS(2, 2) && !FORMS(4, 1) && !FORMS(5, 0x40000002) &&
			  !FORMS(6, HUNK_DEBUG) && !FORMS(7, 4) && !FORMS(10, HUNK_RELOC32SHORT) && !FORMS(11, 0xffffffff) &&
			  !FORMS(11, 2) && !FORMS(12, 1) && !FORMS(14, 3) && !FORMS(15, HUNK_DEBUG),
			  "Form: not a hunk file, names, 2 hunks, MEMF bits, no CODE, sizes apart, RELOC32SHORT, "
			  "counts past the end, another hunk, no END");
		{
			static const ULONG odd[] = { HUNK_HEADER, 0, 1, 0, 0, 3, HUNK_CODE, 3, 1, 2, 3, HUNK_END };
			static const ULONG debug[] = { HUNK_HEADER, 0, 1, 0, 0, 2, HUNK_CODE, 2, 1, 2,
				HUNK_DEBUG, 1, 0, HUNK_END };
			CHECK(!form(odd, sizeof odd / 4) && !form(debug, sizeof debug / 4),
				  "Form: an odd number of longs or HUNK_DEBUG (brcm-sdhc 1.5 hangs on both)");
		}
	}

	if (fails) { printf("pfsupdate_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsupdate switches to the new handler with one write, a power cut leaves one whole\n");
	return 0;
}
