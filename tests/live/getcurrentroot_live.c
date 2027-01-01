/* LIVE @src volume.c @func CalculateBlockSize @func GetCurrentRoot @func ChangedElsewhere @func OnlyRootLost @func UpdateChangeCount @func CheckCurrentVolumeBack @src update.c @func RootSum
 *
 * GetCurrentRoot is the side-effect-free wrapper around ProbeRootBlock: the
 * probe runs with the error requesters off, may lower the logical block size
 * to 512, and may leave an error-enforced softprotect behind - none of that may
 * leak into the volume that is still current (and maybe dirty). Lifts the
 * checkout's real GetCurrentRoot, CheckCurrentVolumeBack and
 * CalculateBlockSize; ProbeRootBlock is a mock that clobbers exactly those
 * things.
 *
 *  - g->blocksize AND the derived shift/phys/directsize fields are restored
 *    (through CalculateBlockSize), g->softprotect, g->protectkey and
 *    g->lasterror (a hidden probe error must not hide a later one) are restored,
 *    g->ErrorMsg is the one from before (while a volume mounts not the
 *    requester) - for a found disk and for no disk;
 *  - *newbs receives the block size of the disk that was found (what the probe
 *    left in g), also when that is bigger than the restored one; newbs may be
 *    NULL; return value and rootblock are passed through;
 *  - CheckCurrentVolumeBack: with no current volume any readable disk is "back"
 *    and SameDisk is not consulted (volume is NULL: no crash); with a volume
 *    the disk must be the same one (SameDisk(volume->rootblk, rootblock)), or have
 *    the very root we know: while a volume is renamed the new name is in the memory
 *    only, and Retry would never come to the disk;
 *    an unreadable disk is FALSE without calling SameDisk; the probed rootblock
 *    buffer is freed in every case. A disk that was changed in another machine
 *    meanwhile (ChangedElsewhere) gets nothing more of ours, neither the changes
 *    (metadata_error) nor a write that is tried again (softprotect), and is mounted
 *    anew (newvolumepending). Ours has the
 *    last root the volume knows there, or the one being written. Every other root
 *    is not ours: a later one, one with the same date, and an earlier one, which a
 *    second card made from the same image has. A root that the drive took with an
 *    error can be there all the same: once it is seen, the disk is still ours when
 *    the write of the next one fails, too, and also when the root from before is back,
 *    as from a drive that had the new one only in its cache. While the disk
 *    cannot be read, or is another one, the volume keeps its state, its geometry and
 *    its access mode: the
 *    user can cancel and go on later. The change count stays the old one, too:
 *    a drive that gives no signal has nothing else to tell that another disk is
 *    there. With the 32-bit commands that a device which
 *    does not answer is left with, or that a small card needs, a volume past 4 GB
 *    would be read and written in a place below 4 GB, without an error.
 *    When a write of the root failed a drive may not read its blocks until they
 *    are written again: a disk with a boot block of PFS and nothing to read in the
 *    place of the root is ours when it has the extension we wrote last, and one with
 *    the root we know (OnlyRootLost). Else "Retry" would never write them, and "Lock
 *    OFF" never give the volume back. With another extension it is another disk, and
 *    without one that can be read nobody knows. One whose root was read is asked for no
 *    extension: a copy of ours has the same, and its root can fail the next time.
 *    Ours has the state that the look finds: the user can have taken off a write
 *    protection that an earlier look found.
 *    What the look finds tells the main loop whether there is something to mount:
 *    another disk, but not ours, and nothing new when no disk can be read. The
 *    reads of the look are not held back while a mount is due. The volume that a
 *    format makes has no root on the disk yet: no look, else its first error would end it.
 *    But once a disk was taken out or put in it is not back: the format would go over another one.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include "live.h"

typedef void *APTR;
typedef const char *CONST_STRPTR;
#define ACCESS_DETECT 1             /* keeps the access-mode block of CalculateBlockSize out */
#define ENTER(x)
#define TD_CHANGENUM 13

struct IORequest { UWORD io_Command; ULONG io_Actual; };
struct IOExtTD { struct IORequest iotd_Req; };
struct rootblock { ULONG datestamp, extension; };
struct dosenvec { ULONG de_TableSize, de_SizeBlock, other[2], de_SectorPerBlock, rest[5], de_HighCyl; };
struct DriveGeometry { ULONG dg_CylSectors; };
struct volumedata { struct rootblock *rootblk; BOOL metadata_error; ULONG rootsum[3], extnr, extsum; APTR devlist; };

typedef struct globaldata
{
	struct dosenvec *dosenvec;
	struct DriveGeometry *geom;
	ULONG lastblock;
	UBYTE tdmode;
	struct volumedata *currentvolume;
	BYTE softprotect;
	ULONG protectkey;
	CONST_STRPTR lasterror;
	ULONG diskstate, disktype;
	LONG (*ErrorMsg)(CONST_STRPTR, APTR, ULONG, struct globaldata *);
	ULONG blocksize, blocksize_phys;
	UWORD blockshift, blocklogshift;
	ULONG directsize;
	ULONG changecount;
	BOOL newvolumepending, removable;
	struct IOExtTD *request;
	struct { BOOL quiet; } dc;
} globaldata;

#define BLOCKSIZE (g->blocksize)
#define BOOTBLOCK1 0
#define ROOTBLOCK 2
#define ID_UNREADABLE_DISK 0x42414400
#define ID_NOT_REALLY_DOS 0x4e444f53
#define ID_WRITE_PROTECTED 80
#define ID_VALIDATING 81
#define ID_VALIDATED 82
#define FreeBufmem(mem, g) FreeBufmemMock(mem, g)

static LONG NoErrorMsg(CONST_STRPTR m, APTR a, ULONG d, globaldata *g) { return 0; }
static LONG MountErrorMsg(CONST_STRPTR m, APTR a, ULONG d, globaldata *g) { return 1; }
static void SetPartitionLimits(globaldata *g) { g->lastblock = (g->dosenvec->de_HighCyl + 1) * g->geom->dg_CylSectors - 1; }

/* the real CalculateBlockSize, behind a call log */
#define CalculateBlockSize CalculateBlockSize_real
#include "gen/CalculateBlockSize.c"
#undef CalculateBlockSize
static int ncbs;
static ULONG cbs_last_spb, cbs_last_bs;
void CalculateBlockSize(globaldata *g, ULONG spb, ULONG blocksize)
{
	ncbs++; cbs_last_spb = spb; cbs_last_bs = blocksize;
	CalculateBlockSize_real(g, spb, blocksize);
}

/* allocator: live buffer count */
static struct rootblock *live[4];
static int nlive, nfree_bad;
static void *AllocBufmemR(ULONG size, globaldata *g)
{
	struct rootblock *p = calloc(1, 512);
	live[nlive++] = p;
	return p;
}
static void FreeBufmemMock(void *p, globaldata *g)
{
	int i;
	for (i = 0; i < nlive; i++)
		if (live[i] == p) { live[i] = live[--nlive]; free(p); return; }
	nfree_bad++;
}

/* ProbeRootBlock mock: a probe that leaves everything clobbered */
static BOOL probe_result;
static ULONG probe_leaves_bs;             /* block size the probe leaves in g */
static struct rootblock probe_root;       /* that of the disk found */
static BOOL probe_protected;              /* the disk whose root cannot be read */
static int nprobe;
static int loud;                          /* reads whose error would be told, or that are refused */
static BOOL ProbeRootBlock(struct rootblock **rootblock, globaldata *g)
{
	nprobe++;
	loud += g->newvolumepending;
	g->ErrorMsg = NoErrorMsg;
	g->dosenvec->de_HighCyl = 4999;
	g->geom->dg_CylSectors = 63;
	g->tdmode = 1;
	CalculateBlockSize(g, 0, probe_leaves_bs);
	g->softprotect = (g->softprotect == 1) ? 0 : 1;
	g->protectkey = (g->protectkey == ~0u) ? 0 : ~0u;
	g->lasterror = "read outside partition";
	g->diskstate = probe_result || probe_protected ? ID_WRITE_PROTECTED : ID_VALIDATING;
	g->disktype = ID_NOT_REALLY_DOS;
	g->changecount++;
	*rootblock = probe_result ? AllocBufmemR(512, g) : NULL;
	if (*rootblock)
		**rootblock = probe_root;
	return probe_result;
}

/* what a look finds that got no PFS disk: the boot block, the first of the root, and the extension where the volume knows it */
#define EXTBLOCK 77
static struct { ULONG booterr, rooterr, exterr; BOOL pfs, once; struct rootblock ext; } seen = { 20 };	/* once: the root that the probe found cannot be read again */
static void *AllocBufmem(ULONG size, globaldata *g) { return AllocBufmemR(size, g); }
static WORD IsRBBlock(UBYTE *block) { return probe_result || seen.pfs ? -1 : 0; }
static ULONG RawRead(UBYTE *buffer, ULONG blocks, ULONG blocknr, globaldata *g)
{
	loud += g->newvolumepending || !g->dc.quiet || blocks != 1 || g->tdmode != 4 || g->dosenvec->de_HighCyl != 999;	/* or in another place */
	if (blocknr == ROOTBLOCK)
		memcpy(buffer, &probe_root, sizeof probe_root);
	if (blocknr == EXTBLOCK)
		memcpy(buffer, &seen.ext, sizeof seen.ext);
	return probe_result && !seen.once ? 0 : blocknr == BOOTBLOCK1 ? seen.booterr : blocknr == ROOTBLOCK ? seen.rooterr : blocknr == EXTBLOCK ? seen.exterr : 0;
}

/* SameDisk mock */
static BOOL same_result;
static int nsame;
static struct rootblock *same_a;
static int same_b_live;
static BOOL SameDisk(struct rootblock *a, struct rootblock *b)
{
	int i;
	nsame++; same_a = a; same_b_live = 0;
	for (i = 0; i < nlive; i++)
		if (live[i] == b) same_b_live = 1;
	return same_result;
}

/* the drive: how often a disk was taken out or put in, ~0 when it does not know the command */
static ULONG drivecount;
static BYTE DoIO(struct IORequest *r) { r->io_Actual = drivecount; return drivecount == ~0u || r->io_Command != TD_CHANGENUM; }

#include "gen/RootSum.c"
#include "gen/GetCurrentRoot.c"             /* the REAL functions from ../../volume.c */
#include "gen/ChangedElsewhere.c"
#include "gen/OnlyRootLost.c"
#include "gen/UpdateChangeCount.c"
#include "gen/CheckCurrentVolumeBack.c"

static int failures;
static void on_segv(int sig)
{
	static const char m[] = "  FAIL: crash: NULL newbs or NULL current volume dereferenced\n";
	(void)sig;
	write(1, m, sizeof m - 1);
	_exit(1);
}
static void check(int cond, const char *what)
{
	if (!cond) { printf("  FAIL: %s\n", what); failures++; }
}

static struct dosenvec env = { 16, 128, { 0 }, 2 };	/* 512 byte sectors, 2 per block */
static struct DriveGeometry geo;
static globaldata g;

/* g as the running volume left it: block size bs, soft protection state */
static void setup(ULONG bs, BYTE sp, ULONG pk)
{
	memset(&g, 0, sizeof g);
	g.dosenvec = &env;
	g.geom = &geo;
	env.de_HighCyl = 999;
	geo.dg_CylSectors = 32;
	g.tdmode = 4;
	CalculateBlockSize_real(&g, 0, bs);
	g.softprotect = sp;
	g.protectkey = pk;
	g.lasterror = "wrong block id";
	g.ErrorMsg = MountErrorMsg;
	ncbs = nprobe = nsame = 0;
	nlive = 0; nfree_bad = 0;
}

static void same_geometry(const globaldata *a, const globaldata *b, const char *what)
{
	check(a->blocksize == b->blocksize && a->blocksize_phys == b->blocksize_phys &&
		a->blockshift == b->blockshift && a->blocklogshift == b->blocklogshift &&
		a->directsize == b->directsize, what);
}

static void wrapper(const char *what, ULONG old_bs, BYTE sp, ULONG pk, ULONG probe_bs, BOOL found, int use_newbs)
{
	globaldata before;
	struct rootblock *rb = (struct rootblock *)1;
	ULONG newbs = 0xdead;
	BOOL res;

	setup(old_bs, sp, pk);
	before = g;
	probe_result = found;
	probe_leaves_bs = probe_bs;
	res = GetCurrentRoot(&rb, use_newbs ? &newbs : NULL, &g);

	printf("  %-44s res=%d newbs=%u bs=%u\n", what, res, (unsigned)(use_newbs ? newbs : 0), (unsigned)g.blocksize);
	check(nprobe == 1, "probe ran once");
	check(res == found, "probe result passed through");
	check(found ? (rb != NULL && nlive == 1) : rb == NULL, "rootblock passed through");
	check(g.blocksize == old_bs, "logical block size restored");
	same_geometry(&g, &before, "shift/phys/directsize restored with the block size");
	check(g.softprotect == sp, "softprotect restored");
	check(g.protectkey == pk, "protectkey restored");
	check(g.lasterror == before.lasterror, "last error message restored");
	check(g.ErrorMsg == MountErrorMsg, "ErrorMsg restored");
	if (use_newbs && found)
		check(newbs == probe_bs, "*newbs is the block size of the probed disk");
	if (rb) FreeBufmemMock(rb, &g);
}

static BOOL changed;                      /* in another machine */
static struct rootblock ondisk = { 4, 60 };	/* the last root the volume knows on the disk */
static struct rootblock seenthere = { 3, 55 };	/* one that was written with an error, but an earlier look found it */
static struct rootblock ourext = { 4, 9 };
static ULONG extnr = EXTBLOCK;              /* 0: the volume has written no extension yet */
static BOOL waiting;                      /* for a mount, by what an earlier look found */
static ULONG userkey;                     /* of a lock of the user, 0 without one */
static void checkback1(const char *what, int have_volume, BOOL found, BOOL same, int want)
{
	struct rootblock voldisk = { 5, 70 };
	struct volumedata vol = { &voldisk, FALSE, { RootSum(&ondisk), RootSum(&voldisk), RootSum(&seenthere) }, extnr, RootSum(&ourext), &voldisk };
	globaldata before;
	BOOL res, newer = have_volume && found && same && changed, kept = have_volume && (!found || !want);
	ULONG was = waiting ? ID_WRITE_PROTECTED : ID_VALIDATED;

	setup(1024, userkey != 0, userkey);
	g.diskstate = was;
	probe_protected = userkey != 0;
	g.changecount = 7;
	g.newvolumepending = waiting;
	before = g;
	g.currentvolume = have_volume ? &vol : NULL;
	probe_result = found; probe_leaves_bs = 512; same_result = same;
	res = CheckCurrentVolumeBack(&g);

	printf("  %-44s res=%d samedisk calls=%d\n", what, res, nsame);
	check((res != 0) == want, "result");
	check(nprobe == 1, "disk probed once");
	check(nlive == 0 && nfree_bad == 0, "probed rootblock buffer freed (once)");
	check(g.blocksize == 1024 && g.softprotect == (newer || userkey) && g.protectkey == (userkey ? userkey : newer ? ~0u : 0) && g.ErrorMsg == MountErrorMsg,
		"probe side effects undone, protected only when written to elsewhere, a lock of the user stays as it was");
	same_geometry(&g, &before, "geometry unchanged");
	if (have_volume && found)
		check(nsame == 1, "SameDisk consulted once");
	else
		check(nsame == 0, "SameDisk not consulted");
	check(vol.metadata_error == newer, "written to elsewhere: our changes are dropped");
	check(vol.rootsum[0] == RootSum(&ondisk) && vol.rootsum[1] == RootSum(&voldisk) && vol.rootsum[2] == RootSum(have_volume && probe_root.extension == voldisk.extension &&
		(found || (seen.pfs && !seen.booterr && !seen.rooterr)) ? &voldisk : &seenthere), "the root written last is known to be there when it is seen, the one from before stays known");
	check(g.newvolumepending == (!have_volume || (!found && (seen.booterr || (seen.rooterr && (seen.exterr || !extnr)))) ? waiting : newer || !want),
		"the main loop mounts another disk, and ours that was written to elsewhere; it goes on waiting when nothing can be read");
	check(g.diskstate == (have_volume && !want ? was : found || probe_protected ? ID_WRITE_PROTECTED : have_volume ? ID_VALIDATED : ID_VALIDATING),
		"the volume keeps its state when its disk is not back, else it has that of the disk");
	check(env.de_SizeBlock == 128 && env.de_HighCyl == (kept ? 999 : 4999) && geo.dg_CylSectors == (kept ? 32 : 63) &&
		g.lastblock == (kept ? 31999 : 314999) && g.tdmode == (kept ? 4 : 1), "and its geometry and access mode");
	check(g.changecount == (kept ? 7 : 8), "a disk that is not ours is still to be seen (UpdateCurrentDisk)");
	check(!loud && !g.dc.quiet, "a second look tells no error and is where the volume is");
}
static void checkback(const char *what, int have_volume, BOOL found, BOOL same, int want)
{
	for (waiting = 0; waiting < 2; waiting++)
		for (userkey = 0; userkey < 2468; userkey += 1234)
			checkback1(what, have_volume, found, same, want);
}

int main(void)
{
	int i;

	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGSEGV, on_segv);

	/* --- GetCurrentRoot ------------------------------------------------ */
	wrapper("found disk, probe lowered to 512", 1024, 0, 0, 512, TRUE, 1);
	wrapper("found disk, probe leaves bigger size", 512, 0, 0, 2048, TRUE, 1);
	wrapper("soft protection of the old volume kept", 1024, 1, 0x1234, 512, TRUE, 1);
	wrapper("no disk found", 1024, 0, 0, 512, FALSE, 1);
	wrapper("no disk found, soft protected", 2048, 1, 0x77, 512, FALSE, 1);
	wrapper("newbs NULL accepted", 1024, 1, 0x1234, 512, TRUE, 0);

	/* --- CheckCurrentVolumeBack ----------------------------------------- */
	/* the root in memory, being written, has date 5 and extension 70, that on the disk 4
	 * and 60; one commit elsewhere gives 5 too, but another root; a copy has an older one */
	for (i = 0; i < 7; i++)
	{
		static const struct { struct rootblock root; BOOL changed; } disk[] = {
			{ { 4, 60 } }, { { 5, 70 } }, { { 5, 71 }, TRUE }, { { 6, 72 }, TRUE }, { { 4, 61 }, TRUE }, { { 2, 50 }, TRUE }, { { 3, 55 } } };

		probe_root = disk[i].root; changed = disk[i].changed;
		printf("  date %u, extension %u\n", (unsigned)probe_root.datestamp, (unsigned)probe_root.extension);
		checkback("no volume, readable disk", 0, TRUE, FALSE, 1);
		checkback("no volume, unreadable disk", 0, FALSE, FALSE, 0);
		checkback("volume, same disk back", 1, TRUE, TRUE, 1);
		checkback("volume, disk with another name", 1, TRUE, FALSE, !changed);	/* ours, when its root is: the new name is on its way */
		checkback("volume, unreadable disk", 1, FALSE, TRUE, 0);

		/* a write of the root failed: a disk without a root block is ours when it has our extension, or
		 * one with the root we know (a block behind it cannot be read), not another disk
		 */
		seen.booterr = 0;
		checkback("no root, no boot block of PFS", 1, FALSE, TRUE, 0);
		seen.pfs = TRUE;
		checkback("the first block of the root is there", 1, FALSE, TRUE, !changed);
		seen.rooterr = 20;
		seen.ext = ourext;
		seen.once = TRUE;
		checkback("another root, that is there only once", 1, TRUE, FALSE, !changed);
		seen.once = FALSE;
		checkback("the root cannot be read", 1, FALSE, TRUE, 1);
		seen.ext.datestamp++;
		checkback("nor that of another disk", 1, FALSE, TRUE, 0);
		seen.ext = ourext; seen.exterr = 20;
		checkback("nor the extension", 1, FALSE, TRUE, 0);
		seen.exterr = 0; extnr = 0;
		checkback("no extension written yet", 1, FALSE, TRUE, 0);
		extnr = EXTBLOCK; seen.booterr = 20; seen.rooterr = 0; seen.pfs = FALSE;
	}
	{
		/* argument order: (current volume's root, probed root) */
		struct rootblock voldisk;
		struct volumedata vol = { &voldisk, .devlist = &voldisk };
		globaldata before;
		setup(1024, 0, 0);
		g.currentvolume = &vol;
		probe_result = TRUE; probe_leaves_bs = 512; same_result = TRUE;
		CheckCurrentVolumeBack(&g);
		check(same_a == &voldisk && same_b_live, "SameDisk(volume->rootblk, probed rootblock)");

		/* the volume that a format makes: its root is not on the disk, so a transfer that failed is tried again without a look,
		 * but not when the disk was changed */
		setup(1024, 0, 0);
		vol.devlist = NULL;
		g.currentvolume = &vol;
		probe_result = FALSE;
		before = g;
		check(CheckCurrentVolumeBack(&g) && !nprobe && !memcmp(&g, &before, sizeof g), "while a volume is formatted there is nothing to look for");
		for (i = 0; i < 4; i++)	/* two disks that were changed, two that were not */
		{
			struct IOExtTD io;
			BOOL there = i > 1;

			setup(1024, 0, 0);
			g.currentvolume = &vol;
			g.removable = TRUE;
			g.request = &io;
			g.changecount = i == 3 ? ~0u : 7;
			drivecount = there ? g.changecount : 9;
			before = g;
			probe_result = i == 1; same_result = FALSE;
			check(CheckCurrentVolumeBack(&g) == there && nprobe == !there && g.newvolumepending == (i == 1) && g.changecount == before.changecount,
				"the one being formatted is there until a disk is taken out or put in, then it is not, also when it is asked again");
		}
	}

	if (failures) { printf("  FAIL: %d check(s) wrong\n", failures); return 1; }
	printf("  PASS: GetCurrentRoot restores block size/softprotect/handler; CheckCurrentVolumeBack\n");
	return 0;
}
