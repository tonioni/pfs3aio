/* LIVE @src volume.c @func MakeVolumeData
 *
 * Before exec 47 ACTION_INFO reports a larger block size for a volume of 2^25
 * blocks or more: Workbench before 3.2 computes "used * 100 / total" and
 * overflows. On exec 47 (Kickstart 3.2) the real block size is reported.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

#define ENTER(x)
#define EXIT(x)
#define BLOCKSIZE (g->blocksize)
#define ID_VALIDATED 82

struct List;
struct MinList { void *head, *tail, *tailpred; };
#define MODE_EXTENSION 16
struct rootblock { UWORD reserved_blksize; ULONG options, extension; };
struct crootblockextension { struct volumedata *volume; ULONG blocknr; struct { UWORD id; } blk; };
struct cachedblock { int dummy; };
struct volumedata {
	struct rootblock *rootblk;
	struct crootblockextension *rblkextension;
	struct MinList fileentries, notifylist;
	BOOL rootblockchangeflag, metadata_error, pendingblocks;
	WORD numsofterrors;
	ULONG diskstate, numblocks, bytesperblock;
	UWORD rescluster;
	ULONG reindexdir, reindexanchor, reindexnext, ixpending[8], ixgivenup[16];
	UWORD ixgiveupnext;
};
typedef struct globaldata { ULONG firstblock, lastblock, blocksize; UWORD infoblockshift; BOOL largeDiskSafeOS; } globaldata;

static struct volumedata vol;
static void *AllocMemPR(ULONG size, globaldata *g) { (void)size; (void)g; memset(&vol, 0, sizeof(vol)); return &vol; }
static void NewList(struct List *l) { (void)l; }

/* no volume here has an extension */
#define EXTENSIONID 0x4558
#define AFS_ERROR_READ_EXTENSION ""
#define AFS_ERROR_EXTENSION_INVALID ""
#define AllocBufmemR AllocMemPR
#define FreeBufmem(p, g) ((void)(p))
#define RawRead(buf, n, nr, g) 1
#define ErrorMsg(msg, args, g) ((void)0)

#include "gen/MakeVolumeData.c"

static UWORD shift(ULONG blocks, BOOL os32)
{
	struct rootblock rb = { 1024 };
	globaldata g = { 0, blocks - 1, 512, 9, os32 };

	MakeVolumeData(&rb, &g);
	return g.infoblockshift;
}

int main(void)
{
	CHECK(shift(55996495, FALSE) == 1, "28 GiB of 512 B blocks before exec 47: reported as 1024 B blocks");
	CHECK(shift(55996495, TRUE) == 0, "the same on exec 47: real block size");
	CHECK(shift(0x01ffffff, FALSE) == 0, "under 2^25 blocks: real block size");

	if (fails) { printf("infoblockshift_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: ACTION_INFO fakes the block size of a large volume only before exec 47\n");
	return 0;
}
