/* LIVE @src tools/rdbblk.c @func SetSum @func Valid @func Get @func Form @src tools/rdbrescue.c @func Put @func Byte @func Loads @func Add @func Known @func Scan @func Earlier @func Switch @func Restore @func Mount @func IsPFS @func Repair @func Show @func List @func Partitions @func Undo
 *
 * rdbrescue on an RDB in memory laid out like that of a card after
 * pfsupdate: 26.0 active at block 124, 19.2 left at block 2.
 *  - It finds both, goes back to 19.2 and forward to 26.0 with one write each
 *    (RDSK, or the FSHD before ours) and ends where it began. Back means
 *    another version: a second 26.0 from pfsupdate after a restore goes to
 *    19.2, unless the active one is damaged.
 *  - It takes no handler with a damaged LSEG chain, a short LSEG block before
 *    the last (Emu68 copies 123 longs of each), another form, another next
 *    FSHD or DosType, nothing below 19.2, and nothing when the chain has two
 *    FSHDs of the DosType; a damaged active handler is no obstacle.
 *  - A damaged or looping FSHD chain, a high block outside the partition, no
 *    RDSK or a read error: nothing written. A bad read back is an error.
 *  - nomount and mount change the PART flag with one write.
 *  - restore on a disk goes back for each PFS DosType of the chain, also after
 *    one with nothing earlier, and from a handler that says version 0.0.
 *  - A disk without 0x76 partitions and without an RDB is no Amiga disk for
 *    list; a 0x76 partition without an RDB is shown, and named by restore.
 *  - undo puts back what the last repair wrote: after a whole write or one
 *    cut short, two blocks of one run, and after a record cut short; a block
 *    the write cannot have left (changed since, another disk) stays; nothing
 *    with another disk size, without the undo file, or when it cannot be
 *    written; a repair that writes nothing keeps it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "live.h"

#define BLK 512
#define LONGS (BLK / 4)
#define SEGLONGS 123
#define NONE 0xffffffff
#define CMD_READ 2
#define CMD_WRITE 3
#define RDB_LOCATION_LIMIT 16
#define IDNAME_RIGIDDISK 0x5244534B
#define IDNAME_PARTITION 0x50415254
#define IDNAME_FILESYSHEADER 0x46534844
#define IDNAME_LOADSEG 0x4C534547
#define HUNK_CODE 1001
#define HUNK_RELOC32 1004
#define HUNK_END 1010
#define HUNK_HEADER 1011
#define PBFF_NOMOUNT 2
#define RDB_BLOCKBYTES 4
#define RDB_PARTS 7
#define RDB_FSHD 8
#define RDB_HIGH 38
#define FHB_NEXT 4
#define FHB_DOSTYPE 8
#define FHB_VERSION 9
#define FHB_SEGS 18
#define PB_NEXT 4
#define PB_FLAGS 5
#define PB_NAME 36
#define MAXFS 32
#define MAXPART 16
enum { FS_DONE, FS_IOERR, FS_BADRDB, FS_NORDB, FS_ALREADY, FS_NOFS, FS_TWOFS };

/* ---- the partition: blocks, writes, a bad read back, a read error --------- */
#define NB 500
static ULONG disk[NB][LONGS], card[NB][LONGS];
static unsigned long long base, count = NB;
static int nwrites;
static ULONG lastwrite, badread, readerr;

static BOOL DoBlk(UWORD cmd, ULONG blk, ULONG *buf)
{
	if (blk >= count || blk == readerr)
		return FALSE;
	blk += base;
	if (cmd == CMD_READ)
	{
		memcpy(buf, disk[blk], BLK);
		if (blk == badread)
			buf[100] ^= 1;
		return TRUE;
	}
	memcpy(disk[blk], buf, BLK);
	nwrites++;
	lastwrite = blk;
	return TRUE;
}

static ULONG rdsk[LONGS], at, high, *data;
static struct fs { ULONG blk, dostype, ver, next, prev; int chain, loads; } fs[MAXFS];
static struct part { ULONG blk, flags; char name[32]; } part[MAXPART];
static int nfs, npart, whole;
static LONG partr;
/* the undo file: Put saves each block before its write, Undo puts it back */
typedef unsigned long long ULONGLONG;
static ULONGLONG disksize;
static char undopath[64];
static FILE *undo;
#define UNDOREC (8 + 2 * BLK)
#define _commit(fd) 0

#include "gen/SetSum.c"
#include "gen/Valid.c"
#include "gen/Get.c"
#include "gen/Form.c"
#include "gen/Put.c"
#include "gen/Byte.c"
#include "gen/Loads.c"
#include "gen/Add.c"
#include "gen/Known.c"
#include "gen/Scan.c"
#include "gen/Earlier.c"
#include "gen/Switch.c"
#include "gen/Restore.c"
#include "gen/Mount.c"

/* Repair and List on a disk whose MBR has one 0x76 entry from start76 to
 * its end with part76 (1; 2 one block too long; 3 a FAT one), else none; of their
 * text only the format printed last counts; Open tells a disk sizeoff
 * blocks bigger */
typedef unsigned char UCHAR;
#define MAX_PATH 260
#define CloseHandle(h) ((void)0)
#define _stricmp strcasecmp
#define GetLastError() 0
#define ERROR_ACCESS_DENIED 5
static int part76, openfail, sizeoff;
static ULONG start76;		/* its first block */
static const char *lastfmt;
static const char *const msg[] = { "done", "read or write error", "damaged", "no RDB", "already", "no PFS", "two" };

static ULONGLONG Open(const char *name, int write, char *path)
{
	strcpy(path, name);
	return openfail ? 0 : NB + sizeoff;
}

static BOOL Raw(int write, ULONGLONG off, ULONG *buf)
{
	UCHAR *m = (UCHAR *)buf;
	ULONG cnt = NB + (part76 == 2) - start76;

	memset(m, 0, BLK);
	if (part76)
	{
		m[450] = part76 == 3 ? 0x0c : 0x76;
		memcpy(m + 454, &start76, 4);
		memcpy(m + 458, &cnt, 4);
		m[510] = 0x55;
		m[511] = 0xaa;
	}
	return !write && !off;
}

#include "gen/Partitions.c"

#include "gen/IsPFS.c"
#define printf(f, ...) (lastfmt = (f), 0)
#define sprintf(...) 0
#include "gen/Repair.c"
#include "gen/Show.c"
#include "gen/List.c"
#include "gen/Undo.c"
#undef printf
#undef sprintf

/* ---- an RDB like the card's, built without the code under test ------------ */
#define PFS3 0x50465303
#define PDS3 0x50445303
#define FFS 0x444F5303
#define OLDVER 0x00130002	/* 19.2 */
#define NEWVER 0x001A0000	/* 26.0 */
#define OLDN 14781		/* longs of 19.2: 121 LSEG blocks, CODE 14772 */
#define NEWN 19561		/* longs of 26.0: 160 LSEG blocks */
#define FFSN 300
#define PDSN 301		/* 3 LSEG blocks, CODE 292 */

static ULONG olddata[OLDN], newdata[NEWN], ffsdata[FFSN], pdsdata[PDSN];

static void sum(ULONG *b)
{
	ULONG i, s = 0;

	b[2] = 0;
	for (i = 0; i < b[1]; i++)
		s += b[i];
	b[2] = -s;
}

/* one CODE hunk of n - 9 longs */
static void hunks(ULONG *d, ULONG n, ULONG seed)
{
	ULONG i;

	memset(d, 0, n * 4);
	d[0] = HUNK_HEADER;
	d[2] = 1;
	d[5] = d[7] = n - 9;
	d[6] = HUNK_CODE;
	for (i = 8; i < n - 1; i++)
		d[i] = seed + i;
	d[n - 1] = HUNK_END;
}

/* an FSHD at blk with its LSEG blocks after it; the next free block */
static ULONG putfs(ULONG blk, ULONG dostype, ULONG ver, ULONG *d, ULONG n, ULONG next)
{
	ULONG segs = (n + SEGLONGS - 1) / SEGLONGS, i, k, *f = disk[blk];

	memset(f, 0, BLK);
	f[0] = IDNAME_FILESYSHEADER;
	f[1] = 64;
	f[3] = 7;
	f[FHB_NEXT] = next;
	f[FHB_DOSTYPE] = dostype;
	f[FHB_VERSION] = ver;
	f[FHB_SEGS] = blk + 1;
	sum(f);
	for (i = 0; i < segs; i++)
	{
		ULONG *l = disk[blk + 1 + i];
		k = n - i * SEGLONGS < SEGLONGS ? n - i * SEGLONGS : SEGLONGS;
		memset(l, 0, BLK);
		l[0] = IDNAME_LOADSEG;
		l[1] = 5 + k;
		l[3] = 7;
		l[4] = i + 1 < segs ? blk + 2 + i : NONE;
		memcpy(l + 5, d + i * SEGLONGS, k * 4);
		sum(l);
	}
	return blk + 1 + segs;
}

/* an FSHD at blk whose first LSEG block carries only 95 longs; the next free block */
static ULONG putshort(ULONG blk, ULONG dostype, ULONG ver, ULONG *d, ULONG n)
{
	ULONG off, k, l = blk + 1, *f = disk[blk];

	memset(f, 0, BLK);
	f[0] = IDNAME_FILESYSHEADER;
	f[1] = 64;
	f[FHB_DOSTYPE] = dostype;
	f[FHB_VERSION] = ver;
	f[FHB_NEXT] = NONE;
	f[FHB_SEGS] = l;
	sum(f);
	for (off = 0; off < n; off += k, l++)
	{
		k = off ? SEGLONGS : 95;
		k = n - off < k ? n - off : k;
		memset(disk[l], 0, BLK);
		disk[l][0] = IDNAME_LOADSEG;
		disk[l][1] = 5 + k;
		disk[l][4] = off + k < n ? l + 1 : NONE;
		memcpy(disk[l] + 5, d + off, k * 4);
		sum(disk[l]);
	}
	return l;
}

/* the card after pfsupdate: RDSK 0, PART AK0 1, 19.2 at 2-123, 26.0 at 124-284 active */
static void mkcard(void)
{
	memset(disk, 0, sizeof disk);
	nwrites = 0;
	lastwrite = badread = readerr = NONE;
	disk[0][0] = IDNAME_RIGIDDISK;
	disk[0][1] = 64;
	disk[0][3] = 7;
	disk[0][RDB_BLOCKBYTES] = BLK;
	disk[0][6] = NONE;
	disk[0][RDB_PARTS] = 1;
	disk[0][RDB_FSHD] = 124;
	disk[0][9] = NONE;
	disk[0][33] = 3071;
	disk[0][RDB_HIGH] = 284;
	sum(disk[0]);
	disk[1][0] = IDNAME_PARTITION;
	disk[1][1] = 64;
	disk[1][PB_NEXT] = NONE;
	disk[1][PB_FLAGS] = 1;
	disk[1][PB_NAME / 4] = 3u << 24 | 'A' << 16 | 'K' << 8 | '0';
	sum(disk[1]);
	CHECK(putfs(2, PFS3, OLDVER, olddata, OLDN, NONE) == 124, "19.2 takes blocks 2-123");
	CHECK(putfs(124, PFS3, NEWVER, newdata, NEWN, NONE) == 285, "26.0 takes blocks 124-284");
}

static void resum(ULONG blk, int l, ULONG v)
{
	disk[blk][l] = v;
	sum(disk[blk]);
}

static struct fs *find(ULONG blk)
{
	int i;

	for (i = 0; i < nfs && fs[i].blk != blk; i++)
		;
	return i < nfs ? &fs[i] : NULL;
}

/* Restore from the active PFS3 FSHD at blk to ver; the result, writes in *w */
static LONG back(ULONG blk, ULONG ver, ULONG *to, int *w)
{
	static ULONG b[LONGS], chk[LONGS];
	struct fs *f, *c = NULL;
	LONG r;

	if ((r = Scan(b)))
		return 100 + r;
	if (!(f = find(blk)) || !f->chain)
		return 200;
	nwrites = 0;
	r = Restore(f, ver, &c, b, chk);
	*w = nwrites;
	*to = c ? c->blk : NONE;
	return r;
}

int main(void)
{
	static ULONG b[LONGS], chk[LONGS];
	ULONG to;
	LONG r;
	int w, rc;

	snprintf(undopath, sizeof undopath, "/tmp/rdbrescue_live.%d.undo", (int)getpid());
	hunks(olddata, OLDN, 0x1000);
	hunks(newdata, NEWN, 0x2000);
	hunks(ffsdata, FFSN, 0x3000);
	hunks(pdsdata, PDSN, 0x4000);
	mkcard();
	memcpy(card, disk, sizeof disk);

	/* the card: both found, 26.0 active */
	r = Scan(b);
	CHECK(!r && nfs == 2 && fs[0].blk == 124 && fs[0].chain && fs[0].ver == NEWVER && fs[0].loads == 2 &&
		  fs[0].prev == NONE && fs[1].blk == 2 && !fs[1].chain && fs[1].ver == OLDVER && fs[1].loads == 2,
		  "Scan: 26.0 active at 124 and 19.2 at 2, both load (r %d, nfs %d)", r, nfs);
	CHECK(npart == 1 && !strcmp(part[0].name, "AK0") && part[0].flags == 1 && part[0].blk == 1 && !partr,
		  "Scan: PART AK0, bootable");
	CHECK(nwrites == 0, "Scan writes nothing");

	/* back and forth */
	r = back(124, 0, &to, &w);
	CHECK(!r && to == 2 && w == 1 && lastwrite == 0 && disk[0][RDB_FSHD] == 2 && Valid(disk[0], IDNAME_RIGIDDISK),
		  "restore: one write of RDSK, its FSHD list 2 (r %d, writes %d)", r, w);
	r = back(2, 0, &to, &w);
	CHECK(r == FS_NOFS && !w, "restore below 19.2: nothing (r %d)", r);
	r = back(2, OLDVER, &to, &w);
	CHECK(r == FS_ALREADY && !w, "restore 19.2 on 19.2: already (r %d)", r);
	r = back(2, 0x00140000, &to, &w);
	CHECK(r == FS_NOFS && !w, "restore 20.0, not in the RDB: nothing (r %d)", r);
	r = back(2, NEWVER, &to, &w);
	CHECK(!r && to == 124 && w == 1 && !memcmp(disk, card, sizeof disk), "restore 26.0: the card as it was (r %d)", r);

	/* the nearest earlier one: 26.1 active goes back to 26.0, not 19.2 */
	mkcard();
	resum(0, RDB_FSHD, 285);
	resum(0, RDB_HIGH, 445);
	CHECK(putfs(285, PFS3, 0x001A0001, newdata, NEWN, NONE) == 446, "26.1 takes blocks 285-445");
	r = back(285, 0, &to, &w);
	CHECK(!r && to == 124 && w == 1 && disk[0][RDB_FSHD] == 124, "restore from 26.1: 26.0 (r %d, to %u)", r, to);

	/* pfsupdate 26.0 after a restore: a second 26.0 at 285; back is 19.2, not the other 26.0 */
	mkcard();
	resum(0, RDB_FSHD, 285);
	resum(0, RDB_HIGH, 445);
	putfs(285, PFS3, NEWVER, newdata, NEWN, NONE);
	r = back(285, 0, &to, &w);
	CHECK(!r && to == 2 && w == 1, "restore from a second 26.0: 19.2 (r %d, to %u)", r, to);
	mkcard();
	resum(0, RDB_FSHD, 285);
	resum(0, RDB_HIGH, 445);
	putfs(285, PFS3, NEWVER, newdata, NEWN, NONE);
	disk[300][2] ^= 1;
	r = back(285, 0, &to, &w);
	CHECK(!r && to == 124 && w == 1, "restore from a damaged second 26.0: the whole 26.0 (r %d, to %u)", r, to);

	/* handlers not taken */
	mkcard();
	resum(0, RDB_HIGH, 445);
	CHECK(putshort(285, PFS3, 0x00140000, newdata, NEWN) == 446, "20.0 with a short first LSEG at 285-445");
	r = Scan(b);
	CHECK(!r && find(285) && find(285)->loads == 0, "an LSEG block of 95 longs before the last: does not load");
	mkcard();
	resum(60, 1, 3);
	r = back(124, 0, &to, &w);
	CHECK(r == FS_NOFS && !w && find(2)->loads == 0, "19.2 with an LSEG of 3 longs: not taken (r %d)", r);
	mkcard();
	resum(123, 1, 3);
	r = back(124, 0, &to, &w);
	CHECK(r == FS_NOFS && !w && find(2)->loads == 0, "19.2 with a last LSEG of 3 longs: not taken (r %d)", r);
	mkcard();
	disk[50][2] ^= 1;
	r = back(124, 0, &to, &w);
	CHECK(r == FS_NOFS && !w && find(2) && find(2)->loads == 0, "19.2 with a damaged LSEG: not taken (r %d)", r);
	mkcard();
	olddata[OLDN - 1] = 0;
	putfs(2, PFS3, OLDVER, olddata, OLDN, NONE);
	olddata[OLDN - 1] = HUNK_END;
	r = back(124, 0, &to, &w);
	CHECK(r == FS_NOFS && !w && find(2) && find(2)->loads == 1, "19.2 without END: not taken (r %d)", r);
	mkcard();
	hunks(olddata, OLDN - 1, 0x1000);
	putfs(2, PFS3, OLDVER, olddata, OLDN - 1, NONE);
	hunks(olddata, OLDN, 0x1000);
	r = back(124, 0, &to, &w);
	CHECK(r == FS_NOFS && !w, "19.2 of an odd number of longs: not taken (r %d)", r);
	mkcard();
	resum(2, FHB_NEXT, 300);
	r = back(124, 0, &to, &w);
	CHECK(r == FS_NOFS && !w, "19.2 with another next FSHD: not taken (r %d)", r);
	mkcard();
	resum(2, FHB_DOSTYPE, PDS3);
	r = back(124, 0, &to, &w);
	CHECK(r == FS_NOFS && !w, "19.2 of another DosType: not taken (r %d)", r);

	/* a damaged active handler is the reason to go back */
	mkcard();
	disk[200][2] ^= 1;
	r = back(124, 0, &to, &w);
	CHECK(!r && to == 2 && w == 1 && find(124)->loads == 0, "26.0 with a damaged LSEG: back to 19.2 (r %d)", r);

	/* the FSHD before ours */
	mkcard();
	resum(0, RDB_FSHD, 285);
	resum(0, RDB_HIGH, 288);
	CHECK(putfs(285, FFS, 0x00280001, ffsdata, FFSN, 124) == 289, "FFS takes blocks 285-288");
	r = back(124, 0, &to, &w);
	CHECK(!r && to == 2 && w == 1 && lastwrite == 285 && disk[285][FHB_NEXT] == 2 &&
		  Valid(disk[285], IDNAME_FILESYSHEADER) && disk[0][RDB_FSHD] == 285,
		  "restore after an FFS FSHD: one write of it, its next 2 (r %d, write at %u)", r, lastwrite);
	r = Scan(b);
	CHECK(!r && find(2) && find(2)->chain && find(2)->prev == 285 && !find(124)->chain, "after it: 19.2 in the chain");
	mkcard();
	resum(0, RDB_FSHD, 285);
	resum(0, RDB_HIGH, 288);
	putfs(285, FFS, 0x00280001, ffsdata, FFSN, 124);
	Scan(b);
	resum(285, FHB_NEXT, 3);
	nwrites = 0;
	r = Switch(find(124), find(2), b, chk);
	CHECK(r == FS_BADRDB && !nwrites, "the FSHD before ours changed since: nothing written (r %d)", r);

	/* two of the DosType in the chain */
	mkcard();
	resum(124, FHB_NEXT, 2);
	r = back(124, 0, &to, &w);
	CHECK(r == FS_TWOFS && !w, "two PFS3 FSHDs in the chain: nothing (r %d)", r);

	/* damaged RDB: nothing written */
	mkcard();
	disk[124][20] ^= 1;
	CHECK(Scan(b) == FS_BADRDB && !nwrites, "damaged FSHD in the chain: Scan refuses");
	mkcard();
	resum(124, FHB_NEXT, 124);
	CHECK(Scan(b) == FS_BADRDB && !nwrites, "FSHD chain in a loop: Scan ends and refuses");
	mkcard();
	resum(0, RDB_HIGH, NB);
	CHECK(Scan(b) == FS_NORDB, "high block outside the partition: no RDB");
	mkcard();
	resum(0, RDB_BLOCKBYTES, 1024);
	CHECK(Scan(b) == FS_NORDB, "1024 byte blocks: no RDB");
	mkcard();
	disk[0][0] = 0;
	CHECK(Scan(b) == FS_NORDB, "no RDSK in blocks 0-15: no RDB");
	mkcard();
	readerr = 0;
	CHECK(Scan(b) == FS_IOERR, "read error at block 0: I/O error");
	mkcard();
	disk[1][20] ^= 1;
	CHECK(Scan(b) == FS_DONE && partr == FS_BADRDB && !npart, "damaged PART: the filesystems still listed, partr set");

	/* a bad read back */
	mkcard();
	Scan(b);
	badread = 0;
	nwrites = 0;
	r = Switch(find(124), find(2), b, chk);
	CHECK(r == FS_IOERR && nwrites == 1, "bad read back of RDSK: an error (r %d)", r);

	/* nomount and mount */
	mkcard();
	Scan(b);
	r = Mount(&part[0], 0, b, chk);
	CHECK(!r && nwrites == 1 && lastwrite == 1 && disk[1][PB_FLAGS] == 3 && Valid(disk[1], IDNAME_PARTITION),
		  "nomount: one write of PART, flags 3 (r %d)", r);
	nwrites = 0;
	r = Mount(&part[0], 0, b, chk);
	CHECK(r == FS_ALREADY && !nwrites, "nomount again: already (r %d)", r);
	r = Mount(&part[0], 1, b, chk);
	CHECK(!r && nwrites == 1 && !memcmp(disk, card, sizeof disk), "mount: the card as it was (r %d)", r);
	r = Mount(&part[0], 1, b, chk);
	CHECK(r == FS_ALREADY, "mount again: already (r %d)", r);
	disk[1][20] ^= 1;
	nwrites = 0;
	r = Mount(&part[0], 0, b, chk);
	CHECK(r == FS_BADRDB && !nwrites, "PART damaged since: nothing written (r %d)", r);

	/* a handler that says version 0.0 */
	mkcard();
	resum(124, FHB_VERSION, 0);
	r = back(124, 0, &to, &w);
	CHECK(!r && to == 2 && w == 1, "restore from a handler of version 0.0: 19.2 (r %d)", r);

	/* Repair on the disk */
	mkcard();
	rc = Repair('r', "card", NULL, b, chk);
	CHECK(!rc && nwrites == 1 && disk[0][RDB_FSHD] == 2, "restore DISK on the card: 19.2 active (rc %d)", rc);
	mkcard();
	resum(124, FHB_NEXT, 289);
	resum(0, RDB_HIGH, 292);
	CHECK(putfs(285, PDS3, OLDVER, pdsdata, PDSN, NONE) == 289 && putfs(289, PDS3, NEWVER, pdsdata, PDSN, NONE) == 293,
		  "PDS3 19.2 at 285-288, PDS3 26.0 at 289-292 behind our 26.0");
	rc = Repair('r', "card", NULL, b, chk);
	CHECK(rc == 1 && nwrites == 1 && lastwrite == 124 && disk[124][FHB_NEXT] == 285 && disk[0][RDB_FSHD] == 124 &&
		  Valid(disk[124], IDNAME_FILESYSHEADER),
		  "restore DISK: PFS3 has nothing earlier, PDS3 still goes back to 19.2 (rc %d, writes %d)", rc, nwrites);
	mkcard();
	rc = Repair('n', "card", "ak0", b, chk);
	CHECK(!rc && nwrites == 1 && disk[1][PB_FLAGS] == 3, "nomount DISK ak0: the PART of AK0 (rc %d)", rc);
	nwrites = 0;
	rc = Repair('m', "card", "AK9", b, chk);
	CHECK(rc == 1 && !nwrites, "mount DISK AK9: no such partition, nothing written (rc %d)", rc);
	rc = Repair('r', "card", "abc", b, chk);
	CHECK(rc == 1 && !nwrites, "restore DISK abc: not a version, nothing written (rc %d)", rc);
	disk[0][0] = 0;
	rc = Repair('r', "card", NULL, b, chk);
	CHECK(rc == 1 && !nwrites, "restore on a disk without an RDB: nothing written (rc %d)", rc);
	part76 = 1;
	lastfmt = NULL;
	rc = Repair('r', "card", NULL, b, chk);
	CHECK(rc == 1 && !nwrites && lastfmt && !strcmp(lastfmt, "%s %s\n"),
		  "restore on a 0x76 partition without an RDB: it is named, nothing written (rc %d)", rc);

	/* List */
	CHECK(List("card", 0, b) == 1, "list: a 0x76 partition without an RDB is shown");
	part76 = 2;
	CHECK(List("card", 0, b) == 0, "list: a 0x76 entry past the end of the disk is not taken");
	part76 = 3;
	CHECK(List("card", 0, b) == 0, "list: a FAT entry is no Amiga partition");
	part76 = 0;
	CHECK(List("card", 0, b) == 0, "list: a whole disk without an RDB is no Amiga disk");
	mkcard();
	CHECK(List("card", 0, b) == 1, "list: a whole disk with an RDB is shown");
	openfail = 1;
	lastfmt = NULL;
	CHECK(List("card", 0, b) == 0 && lastfmt && !strcmp(lastfmt, "%s: %s\n"), "list: a disk it cannot open is named");
	lastfmt = NULL;
	CHECK(List("card", 1, b) == 0 && !lastfmt, "list of all disks: one it cannot open is not");
	openfail = 0;

	/* undo: each repair saves the block before its write */
	part76 = 0;
	remove(undopath);
	mkcard();
	nwrites = 0;
	rc = Undo("card", b, chk);
	CHECK(rc == 1 && !nwrites, "undo without an undo file: nothing written (rc %d)", rc);
	rc = Repair('r', "card", NULL, b, chk);
	CHECK(!rc && nwrites == 1 && disk[0][RDB_FSHD] == 2, "restore before undo: RDSK to 19.2 (rc %d)", rc);
	nwrites = 0;
	rc = Undo("card", b, chk);
	CHECK(!rc && nwrites == 1 && !memcmp(disk, card, sizeof disk), "undo: the RDSK as before restore (rc %d)", rc);
	nwrites = 0;
	rc = Undo("card", b, chk);
	CHECK(!rc && !nwrites, "undo again: already as before, nothing written (rc %d)", rc);
	rc = Repair('r', "card", NULL, b, chk);
	disk[0][20] ^= 0x8000;
	nwrites = 0;
	rc = Undo("card", b, chk);
	CHECK(rc == 1 && !nwrites, "undo: a block that the write cannot have left stays, as on another disk (rc %d)", rc);
	disk[0][20] ^= 0x8000;
	disk[0][RDB_FSHD] = card[0][RDB_FSHD];
	rc = Undo("card", b, chk);
	CHECK(!rc && nwrites == 1 && !memcmp(disk, card, sizeof disk), "undo after a write cut short: as before (rc %d)",
		  rc);
	rc = Repair('r', "card", NULL, b, chk);
	nwrites = 0;
	rc = Repair('m', "card", "AK9", b, chk);
	CHECK(rc == 1 && !nwrites, "a repair that writes nothing (rc %d)", rc);
	sizeoff = 1;
	rc = Undo("card", b, chk);
	CHECK(rc == 1 && !nwrites, "undo on a disk of another size: nothing written (rc %d)", rc);
	sizeoff = 0;
	{
		FILE *u = fopen(undopath, "ab");

		CHECK(u && fwrite(card, 100, 1, u) == 1 && !fclose(u), "a record cut short appended");
	}
	rc = Undo("card", b, chk);
	CHECK(!rc && nwrites == 1 && !memcmp(disk, card, sizeof disk),
		  "undo: the repair before the one that wrote nothing, a record cut short left out (rc %d)", rc);
	rc = Repair('r', "card", NULL, b, chk);
	resum(0, RDB_HIGH, disk[0][RDB_HIGH] + 1);
	nwrites = 0;
	rc = Undo("card", b, chk);
	CHECK(rc == 1 && !nwrites && disk[0][RDB_FSHD] == 2, "undo: a block changed since stays (rc %d)", rc);
	readerr = 0;
	rc = Undo("card", b, chk);
	CHECK(rc == 1 && !nwrites, "undo with a read error: nothing written (rc %d)", rc);
	readerr = NONE;
	/* a partition that does not begin with the disk, as on every card */
	part76 = 1;
	start76 = 4;
	mkcard();
	memmove(disk[4], disk[0], sizeof disk - 4 * BLK);
	memset(disk[0], 0, 4 * BLK);
	memcpy(card, disk, sizeof disk);
	nwrites = 0;
	rc = Repair('r', "card", NULL, b, chk);
	CHECK(!rc && nwrites == 1 && disk[4][RDB_FSHD] == 2, "restore in a partition from block 4 on (rc %d, writes %d)", rc, nwrites);
	rc = Undo("card", b, chk);
	CHECK(!rc && nwrites == 2 && !memcmp(disk, card, sizeof disk), "undo there: as before restore (rc %d, writes %d)", rc, nwrites);
	part76 = start76 = 0;
	mkcard();
	resum(124, FHB_NEXT, 289);
	resum(2, FHB_NEXT, 289);
	resum(0, RDB_HIGH, 292);
	putfs(285, PDS3, OLDVER, pdsdata, PDSN, NONE);
	putfs(289, PDS3, NEWVER, pdsdata, PDSN, NONE);
	{
		static ULONG before[NB][LONGS];

		memcpy(before, disk, sizeof disk);
		nwrites = 0;
		rc = Repair('r', "card", NULL, b, chk);
		CHECK(!rc && nwrites == 2 && disk[0][RDB_FSHD] == 2 && disk[2][FHB_NEXT] == 285,
			  "restore with PFS3 and PDS3: two writes (rc %d, writes %d)", rc, nwrites);
		nwrites = 0;
		rc = Undo("card", b, chk);
		CHECK(!rc && nwrites == 2 && !memcmp(disk, before, sizeof disk), "undo: both blocks back (rc %d)", rc);
	}
	strcpy(undopath, "/nonexistent/rdbrescue.undo");
	nwrites = 0;
	rc = Repair('r', "card", NULL, b, chk);
	CHECK(rc == 1 && !nwrites, "restore when the undo file cannot be written: nothing written (rc %d)", rc);
	snprintf(undopath, sizeof undopath, "/tmp/rdbrescue_live.%d.undo", (int)getpid());
	remove(undopath);

	if (fails) { printf("rdbrescue_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: rdbrescue goes back to an earlier whole handler with one write and only to one\n");
	return 0;
}
