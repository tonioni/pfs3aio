/* LIVE @src dd_funcs.c @func dd_CheckCustomPacket @func dd_SetIndexing
 *
 * Lifts the checkout's real dd_SetIndexing, the handler side of setindexing
 * (ACTION_SET_INDEXING). IndexDir, IxDropDir, IxReindex, IxForget and
 * UpdateDisk are mocks.
 *  - 0 asks for the state and writes nothing.
 *  - 1 on PFS\1 or PFS\2 commits first, then sets PFS\3, MODE_INDEXING and
 *    index_epoch to the rootblock datestamp; a failed commit changes nothing.
 *  - 2 drops the index of one directory and forgets it for the idle reindex.
 *  - 3 drops an unfinished reindex, forgets every noted directory and
 *    switches back to PFS\2 with large files, larger reserved blocks or
 *    larger logical blocks, else to PFS\1.
 *  - 4 forgets the directory for the idle reindex before its step, also
 *    when the step fails, and reports more steps or done.
 *  - A bad value, an unknown disk id or a volume without a rootblock
 *    extension is refused without touching the volume.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

typedef intptr_t BPTR;
struct DosPacket { SIPTR dp_Arg1, dp_Arg2, dp_Arg3, dp_Res1, dp_Res2; };
struct DeviceList { ULONG dl_DiskType; };
struct crootblockextension { extensionblock_t blk; };
struct volumedata {
	struct rootblock *rootblk;
	struct crootblockextension *rblkextension;
	struct DeviceList *devlist;
	ULONG reindexdir, reindexanchor;
};
typedef struct globaldata {
	struct volumedata *currentvolume;
	BOOL dirty, indexing;
	UWORD blocklogshift;
} globaldata;

static int updates, update_ok, drops, forgets, forget_all, reindexes, forgotten_before_step;
static ULONG dropped, forgotten, stepped;
static LONG reindex_r;
static SIPTR reindex_err;

static BOOL CheckVolume(struct volumedata *v, BOOL write, SIPTR *error, globaldata *g)
{
	(void)v; (void)write; (void)error; (void)g;
	return TRUE;
}
/* a commit advances the rootblock datestamp */
static struct rootblock rbl;
static BOOL UpdateDisk(globaldata *g)
{
	updates++;
	if (update_ok)
	{
		g->dirty = FALSE;
		rbl.datestamp++;
	}
	return update_ok;
}
/* the lock is the anode of the directory, 0 the root (anode 5) */
static LONG IndexDir(BPTR lock, ULONG *anodenr, SIPTR *error, globaldata *g)
{
	(void)error; (void)g;
	*anodenr = lock ? (ULONG)lock : 5;
	return 1;
}
static BOOL IxDropDir(ULONG diranodenr, globaldata *g)
{
	drops++;
	dropped = diranodenr;
	if (g->currentvolume->reindexdir == diranodenr)
		g->currentvolume->reindexdir = 0;
	return TRUE;
}
static void IxForget(ULONG diranodenr, BOOL all, globaldata *g)
{
	(void)g;
	forgets++;
	forgotten = diranodenr;
	forget_all = all;
	if (!reindexes)
		forgotten_before_step = 1;
}
static LONG IxReindex(ULONG diranodenr, SIPTR *error, globaldata *g)
{
	(void)g;
	reindexes++;
	stepped = diranodenr;
	*error = reindex_err;
	return reindex_r;
}

#include "gen/dd_CheckCustomPacket.c"
#include "gen/dd_SetIndexing.c"

static struct crootblockextension rext;
static struct DeviceList dl;
static struct volumedata vol;
static globaldata gd;
static struct DosPacket pkt;

static void setup(ULONG disktype, ULONG options, BOOL indexing)
{
	memset(&rext, 0, sizeof rext);
	memset(&rbl, 0, sizeof rbl);
	rbl.disktype = disktype;
	rbl.options = options;
	rbl.datestamp = 40;
	rbl.reserved_blksize = 1024;
	dl.dl_DiskType = disktype;
	memset(&vol, 0, sizeof vol);
	vol.rootblk = &rbl;
	vol.rblkextension = &rext;
	vol.devlist = &dl;
	memset(&gd, 0, sizeof gd);
	gd.currentvolume = &vol;
	gd.indexing = indexing;
	updates = drops = forgets = forget_all = reindexes = forgotten_before_step = 0;
	update_ok = 1;
	reindex_r = 0;
	reindex_err = 0;
}

static SIPTR call(ULONG id, SIPTR arg, SIPTR lock)
{
	memset(&pkt, 0, sizeof(pkt));
	pkt.dp_Arg1 = id;
	pkt.dp_Arg2 = arg;
	pkt.dp_Arg3 = lock;
	return dd_SetIndexing(&pkt, &gd);
}

int main(void)
{
	SIPTR r;

	/* asking */
	setup(ID_PFS2_DISK, 0, FALSE);
	r = call(ID_PFS2_DISK, 0, 0);
	CHECK(r == DOSTRUE && pkt.dp_Res2 == 0 && !gd.dirty && !updates, "0: off, nothing written");

	/* switching on commits first, then sets type, mode and epoch */
	r = call(ID_PFS2_DISK, 1, 0);
	CHECK(r == DOSTRUE && pkt.dp_Res2 == 1 && rbl.disktype == ID_PFS3_DISK && (rbl.options & MODE_INDEXING) &&
		rext.blk.index_epoch == 40 && dl.dl_DiskType == ID_PFS3_DISK && gd.indexing && gd.dirty && updates == 0,
		"1 on a clean PFS\\2: PFS\\3, MODE_INDEXING, epoch %lu", (unsigned long)rext.blk.index_epoch);
	setup(ID_PFS_DISK, 0, FALSE);
	gd.dirty = TRUE;
	r = call(ID_PFS2_DISK, 1, 0);
	CHECK(r == DOSTRUE && updates == 1 && rbl.disktype == ID_PFS3_DISK && rext.blk.index_epoch == 41,
		"1 on a dirty PFS\\1: committed first, epoch after the commit (%lu)", (unsigned long)rext.blk.index_epoch);
	setup(ID_PFS2_DISK, 0, FALSE);
	gd.dirty = TRUE;
	update_ok = 0;
	r = call(ID_PFS2_DISK, 1, 0);
	CHECK(r == DOSFALSE && pkt.dp_Res2 == ERROR_SEEK_ERROR && rbl.disktype == ID_PFS2_DISK && !gd.indexing,
		"1, commit fails: nothing switched");

	/* 2: one directory dropped and forgotten */
	setup(ID_PFS3_DISK, MODE_INDEXING, TRUE);
	r = call(ID_PFS2_DISK, 2, 77);
	CHECK(r == DOSTRUE && drops == 1 && dropped == 77 && forgets == 1 && forgotten == 77 && !forget_all,
		"2: directory dropped and forgotten");

	/* 4: the user's step takes the directory over, also when it fails */
	setup(ID_PFS3_DISK, MODE_INDEXING, TRUE);
	reindex_r = 1;
	r = call(ID_PFS2_DISK, 4, 77);
	CHECK(r == DOSTRUE && pkt.dp_Res2 == 1 && stepped == 77 && forgotten == 77 && forgotten_before_step,
		"4: forgotten before the step, more to do");
	setup(ID_PFS3_DISK, MODE_INDEXING, TRUE);
	reindex_r = 0;
	r = call(ID_PFS2_DISK, 4, 0);
	CHECK(r == DOSTRUE && pkt.dp_Res2 == 0 && stepped == 5, "4 on the root: done");
	setup(ID_PFS3_DISK, MODE_INDEXING, TRUE);
	reindex_r = -1;
	reindex_err = ERROR_OBJECT_IN_USE;
	r = call(ID_PFS2_DISK, 4, 77);
	CHECK(r == DOSFALSE && pkt.dp_Res2 == ERROR_OBJECT_IN_USE && forgotten == 77,
		"4, step fails: error passed on, directory forgotten");
	setup(ID_PFS2_DISK, 0, FALSE);
	r = call(ID_PFS2_DISK, 4, 77);
	CHECK(r == DOSTRUE && pkt.dp_Res2 == 0 && !reindexes && !forgets, "4 while off: nothing to do");

	/* 3: switched back, an unfinished reindex dropped, every note gone */
	setup(ID_PFS3_DISK, MODE_INDEXING, TRUE);
	vol.reindexdir = 66;
	r = call(ID_PFS2_DISK, 3, 0);
	CHECK(r == DOSTRUE && pkt.dp_Res2 == 0 && dropped == 66 && forget_all && rbl.disktype == ID_PFS_DISK &&
		!(rbl.options & MODE_INDEXING) && !gd.indexing && dl.dl_DiskType == ID_PFS_DISK,
		"3: PFS\\1, unfinished reindex dropped, notes gone");
	setup(ID_PFS3_DISK, MODE_INDEXING | MODE_LARGEFILE, TRUE);
	r = call(ID_PFS2_DISK, 3, 0);
	CHECK(rbl.disktype == ID_PFS2_DISK, "3 with large files: PFS\\2");
	setup(ID_PFS3_DISK, MODE_INDEXING, TRUE);
	rbl.reserved_blksize = 2048;
	r = call(ID_PFS2_DISK, 3, 0);
	CHECK(rbl.disktype == ID_PFS2_DISK, "3 with 2 KiB reserved blocks: PFS\\2");
	setup(ID_PFS3_DISK, MODE_INDEXING, TRUE);
	gd.blocklogshift = 3;
	r = call(ID_PFS2_DISK, 3, 0);
	CHECK(rbl.disktype == ID_PFS2_DISK, "3 with 4096 byte blocks: PFS\\2");

	/* refused */
	setup(ID_PFS2_DISK, 0, FALSE);
	r = call(ID_PFS2_DISK, 5, 0);
	CHECK(r == DOSFALSE && pkt.dp_Res2 == ERROR_BAD_NUMBER && !gd.dirty, "5: ERROR_BAD_NUMBER");
	r = call(ID_MUPFS_DISK, 1, 0);
	CHECK(r == DOSFALSE && rbl.disktype == ID_PFS2_DISK, "unknown id: refused");
	vol.rblkextension = NULL;
	r = call(ID_PFS2_DISK, 1, 0);
	CHECK(r == DOSFALSE && pkt.dp_Res2 == ERROR_NO_DISK && rbl.disktype == ID_PFS2_DISK, "no extension: ERROR_NO_DISK");

	if (fails) { printf("setindexing_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: dd_SetIndexing asks, switches on and off, drops and steps one directory, and keeps the\n"
		"        idle reindex out of a directory the user reindexes\n");
	return 0;
}
