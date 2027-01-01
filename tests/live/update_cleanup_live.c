/* LIVE @src update.c @func RootSum @func KnowExtension @func WriteRoot @func CommitRoot @func UpdateDisk @src dd_support.c @func RenameDisk
 *
 * Proof that the root write, the commit point, carries the frees of the old
 * reserved locations it stops referencing. The real helper is lifted from
 * update.c and driven with a mock root writer. A second write for them could
 * be lost at a power cut, and pfsdoctor then reports those locations as
 * "not used but allocated". A failed write must take the frees back and keep
 * the queue for the next attempt. Before the root the drive has to store what
 * its cache holds (FlushDrive): it may store the writes in any order, and a
 * root in front of the blocks it names is a damaged volume after a power cut.
 * The volume keeps the sum of the root it knows on the disk and that of the one
 * written last, also of a failed write, which can be there all the same, and of
 * that of a new volume name: a disk that comes back with another root was
 * changed in another machine (ChangedElsewhere). The second is known while the
 * root is written: "Retry" looks at the disk. No two roots have the same date.
 * It knows the extension, too, when that is written, before the root: a drive that
 * cannot read the root any more is told from another one by it. One that could not be
 * written is not on the disk: the one from before counts then.
 * UpdateDisk tells the user, once, that changes cannot be written to a damaged
 * or protected volume, and nothing when there are none (a reboot, ACTION_DIE).
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "live.h"

#define PFS_ERROR_INCONSISTENT ERROR_DISK_NOT_VALIDATED
#define VERSION23 1
#define DELDIR 0
#define DNSIZE 32
#define CopyMem(from, to, n) memcpy(to, from, n)
#define ROOTBLOCK 2
#define HASHM_DIR 0
#define HASHM_ANODE 0
#define ENTER(name)
#define EXIT(name)
#define HeadOf(list) NULL
#define andata alloc_data
#define AFS_ERROR_UPDATE_FAIL "Disk update failed"

struct DateStamp { LONG ds_Days, ds_Minute, ds_Tick; };

struct rootblock {
    ULONG rblkcluster;
    ULONG reserved_free;
    ULONG datestamp;
    UBYTE diskname[DNSIZE];
};

/* the block is not smaller than a rootblock */
struct crootblockextension {
    ULONG blocknr;
    struct { ULONG datestamp, reserved_roving, rovingbit, curranseqnr; UWORD volume_date[3]; UBYTE rest[DNSIZE]; } blk;
};

struct volumedata {
    struct rootblock *rootblk;
    BOOL metadata_error, rootblockchangeflag;
    ULONG rootsum[3], extnr, extsum;
    struct crootblockextension *rblkextension;
};

typedef struct globaldata {
    struct volumedata *currentvolume;
    BOOL dirty, softprotect, uip, updateok, updatefailshown;
} globaldata;

struct {
    ULONG rtbf_index, res_roving, rovingbit, curranseqnr;
} alloc_data;

static int sequence, flush_at, apply_at, undo_at, root_write_at;
static int root_writes, fail_root_write, requesters;
static ULONG free_seen_by_write, date_written, sum_written;	/* sum_written: 0 when the volume did not know it */
static ULONG ext_known;	/* the block of the extension that the volume knew as the root was written */
static BOOL renaming;	/* a new name writes the rootblock without the bitmap behind it */

static void ApplyReservedToBeFreed(globaldata *g)
{
    apply_at = ++sequence;
    g->currentvolume->rootblk->reserved_free += alloc_data.rtbf_index;
}

static void UndoReservedToBeFreed(globaldata *g)
{
    undo_at = ++sequence;
    g->currentvolume->rootblk->reserved_free -= alloc_data.rtbf_index;
}

ULONG RootSum(struct rootblock *root);
static ULONG RawWrite(UBYTE *data, ULONG blocks, ULONG blocknr, globaldata *g)
{
    sum_written = RootSum((struct rootblock *)data);
    if (g->currentvolume->rootsum[1] != sum_written)
        sum_written = 0;
    ext_known = g->currentvolume->extnr;
    root_write_at = ++sequence;
    root_writes++;
    free_seen_by_write = g->currentvolume->rootblk->reserved_free;
    date_written = g->currentvolume->rootblk->datestamp;
    if (blocks != (renaming ? 1 : g->currentvolume->rootblk->rblkcluster) || blocknr != ROOTBLOCK)
        return 1;
    return fail_root_write ? 1 : 0;
}

#define updateok g->updateok

/* the steps of UpdateDisk before and after the root write: all go well */
struct cachedblock;
static LONG ErrorMsg(const char *msg, void *arg, globaldata *g) { requesters++; return 0; }
static void lock_device_unit(globaldata *g) { }
static void unlock_device_unit(globaldata *g) { }
static ULONG UpdateDataCache(globaldata *g) { return 0; }
static BOOL ValidateFreeList(globaldata *g) { return TRUE; }
static BOOL UpdateFreeList(globaldata *g) { return TRUE; }
static void UndoFreeList(globaldata *g) { }
static void CommitFreeList(globaldata *g) { }
static BOOL RetryPendingBlocks(struct volumedata *v, globaldata *g) { return TRUE; }
static void RemoveEmptyDBlocks(struct volumedata *v, globaldata *g) { }
static void RemoveEmptyABlocks(struct volumedata *v, globaldata *g) { }
static void RemoveEmptyIBlocks(struct volumedata *v, globaldata *g) { }
static void RemoveEmptySBlocks(struct volumedata *v, globaldata *g) { }
static int list_at;	/* the last block written before the root */
static BOOL UpdateList(struct cachedblock *blk, globaldata *g) { list_at = ++sequence; return TRUE; }
static void DateStamp(struct DateStamp *t) { memset(t, 0, sizeof *t); }
static ULONG newplace, fail_ext_write;	/* a commit moves the extension */
static BOOL MakeBlockDirty(struct cachedblock *blk, globaldata *g) { g->currentvolume->rblkextension->blocknr = newplace; return TRUE; }
static BOOL UpdateDirtyBlock(struct cachedblock *blk, globaldata *g) { return !fail_ext_write; }
static void FlushDrive(globaldata *g) { flush_at = ++sequence; }
static void UpdateAndMotorOff(globaldata *g) { }

#include "gen/RootSum.c"  /* the REAL functions from ../../update.c */
#include "gen/KnowExtension.c"
#include "gen/WriteRoot.c"
#include "gen/CommitRoot.c"
#include "gen/UpdateDisk.c"
#include "gen/RenameDisk.c"

static void Reset(void)
{
    sequence = flush_at = apply_at = undo_at = root_write_at = 0;
    root_writes = fail_root_write = 0;
    free_seen_by_write = 0;
}

int main(void)
{
    struct rootblock root = { .rblkcluster = 6, .reserved_free = 100 };
    struct volumedata volume = { .rootblk = &root };
    globaldata g = { .currentvolume = &volume };
    int i;

    Reset();
    alloc_data.rtbf_index = 0;
    if (!CommitRoot(&g) || root_writes != 1 || undo_at) {
        printf("  FAIL: root not written once with no queued reserved frees\n");
        return 1;
    }

    Reset();
    alloc_data.rtbf_index = 3;
    if (!CommitRoot(&g) || root_writes != 1 || undo_at ||
        !(apply_at && apply_at < root_write_at) ||
        free_seen_by_write != 103 || root.reserved_free != 103 ||
        alloc_data.rtbf_index != 0) {
        printf("  FAIL: queued reserved frees were not carried by the one root write\n");
        return 1;
    }

    Reset();
    alloc_data.rtbf_index = 2;
    fail_root_write = 1;
    if (CommitRoot(&g) || root_writes != 1 || free_seen_by_write != 105 ||
        !(root_write_at < undo_at) || root.reserved_free != 103 ||
        alloc_data.rtbf_index != 2) {
        printf("  FAIL: failed root write did not take the frees back and keep the queue\n");
        return 1;
    }

    /* a commit, a new name; each well and with an error */
    for (i = 0; i < 4; i++) {
        ULONG before = root.datestamp, ondisk = volume.rootsum[0], there = volume.rootsum[2];
        int result;

        Reset();
        alloc_data.rtbf_index = 0;
        fail_root_write = i & 1;
        renaming = i > 1;
        g.dirty = !renaming;
        result = renaming ? RenameDisk((UBYTE *)"Work", &g) != 0 : !UpdateDisk(&g);
        renaming = FALSE;
        if (result != (i & 1) || root_writes != 1 || date_written != before || root.datestamp != before + 1) {
            printf("  FAIL: %s, error %d: date %u written, %u in memory\n", i < 2 ? "commit" : "new name", i & 1, date_written, root.datestamp);
            return 1;
        }
        if (!sum_written || sum_written == ondisk || volume.rootsum[1] != sum_written || volume.rootsum[0] != (i & 1 ? ondisk : sum_written) ||
            volume.rootsum[2] != (i & 1 ? there : sum_written)) {
            printf("  FAIL: %s, error %d: root %x written, %x and %x known\n", i < 2 ? "commit" : "new name", i & 1, sum_written, volume.rootsum[0], volume.rootsum[1]);
            return 1;
        }
    }

    /* 1: the extension cannot be written, 2: the root cannot */
    for (i = 0; i < 3; i++) {
        struct crootblockextension ext = { 50, { .datestamp = 1 } };
        ULONG before;

        Reset();
        volume.rblkextension = &ext;
        KnowExtension(&volume);
        before = volume.extsum;
        newplace = 60; fail_ext_write = i == 1; fail_root_write = i == 2;
        g.dirty = TRUE;
        if (UpdateDisk(&g) != (i == 0) || root_writes != (i != 1) || volume.extnr != (i == 1 ? 50 : 60) || (i != 1 && ext_known != 60) ||
            volume.extsum != (i == 1 ? before : RootSum((struct rootblock *)&ext.blk)) || before == RootSum((struct rootblock *)&ext.blk)) {
            printf("  FAIL: extension %d: block %u known, %u as the root was written, sum %x\n", i, volume.extnr, ext_known, volume.extsum);
            return 1;
        }
    }
    volume.rblkextension = NULL;

    /* one more in a place and one less in another is another root */
    {
        struct rootblock a = { .rblkcluster = 6, .reserved_free = 100, .datestamp = 7 }, b = a;

        b.reserved_free--;
        b.datestamp++;
        if (RootSum(&a) == RootSum(&b) || RootSum(&a) != RootSum(&(struct rootblock){ .rblkcluster = 6, .reserved_free = 100, .datestamp = 7 })) {
            printf("  FAIL: RootSum does not tell two roots apart\n");
            return 1;
        }
    }

    /* bit 0: changes, bit 1: damaged, bit 2: protected */
    for (i = 0; i < 8; i++) {
        int changes = i & 1, writable = i < 2, first, second;

        Reset();
        requesters = 0;
        g.updatefailshown = FALSE;
        g.dirty = changes;
        volume.metadata_error = (i & 2) != 0;
        g.softprotect = (i & 4) != 0;
        first = UpdateDisk(&g);
        second = UpdateDisk(&g);
        if (first != (changes && writable) || second || root_writes != (changes && writable) ||
            g.dirty != (changes && !writable) || requesters != (changes && !writable)) {
            printf("  FAIL: changes %d damaged %d protected %d: result %d, %d root writes, %d requesters, dirty %d\n",
                   changes, (i & 2) != 0, (i & 4) != 0, first, root_writes, requesters, g.dirty);
            return 1;
        }
        if (root_writes && !(list_at < flush_at && flush_at < root_write_at)) {
            printf("  FAIL: the drive was not flushed between the last block (%d) and the root (%d): %d\n",
                   list_at, root_write_at, flush_at);
            return 1;
        }
    }

    printf("  PASS: the root write, behind a flush of the drive, carries the queued reserved frees, a failed one"
           " takes them back; the volume knows the root written; a requester only for changes that cannot be written, once\n");
    return 0;
}
