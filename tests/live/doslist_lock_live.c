/* LIVE @src volume.c @func DiskRemoveSequence @func SafeDiskRemoveSequence @func LoadRBlkExtension @func EntryInUse @func AddVolumeEntry @func MountErrorMsg @func ChangedElsewhere @func DiskInsertSequence @src dostohandlerinterface.c @func FailQueuedPackets
 *
 * The dos list is locked only while its entries are searched or changed;
 * disk I/O and requesters run unlocked, since a requester under the lock
 * stops every task that needs the list, at boot the whole machine. A locked
 * list changes nothing and the caller tries again. FailQueuedPackets answers
 * the queued packets as InhibitedCommands does, fails those that would act
 * on the volume or the handler, and waits.
 * A volume that comes back with locks gets the rootblock and the rootblock
 * extension of the disk, which a repair can have changed meanwhile. A volume
 * whose extension cannot be read gets no new one: it is read, names at any
 * length, and nothing is written to it until it is repaired. The same for a
 * volume whose root was torn by a power cut (IsRootTorn).
 * The entry of a mounted disk stays when a copy of it is mounted too; the
 * copy gets an entry of its own with another date, behind that of the first
 * disk, and the date of the disk again when it is taken out with locks.
 * While a volume is read in a failed read is tried again three times in all,
 * without a requester. One that is write protected then (by such an error, or
 * the medium) has nothing to write: its date alone would bring a requester.
 * With an unfinished delete on such a medium nothing is written until the next
 * mount, also when the medium comes back writable.
 * The volume knows the root of the disk (rootsum) before anything more is read:
 * a read that is tried again looks at the disk.
 * What was open is looked for again (FindEntriesAgain, once the volume is read in)
 * when another root is on the disk than the volume knew: it was written to
 * elsewhere, or our last changes never got there (rootsum 0 since the removal).
 * Such a volume is mounted anew also when it stays, as the list was locked: its
 * cache has the changes, and a new name would write a root that names lost blocks.
 */
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include "live.h"

#define ENTER(x)
#define EXIT(x)
#define DB(x)
#define ACCESS_DETECT 0
#define DELDIR 0
#define DNSIZE 32
#define FNSIZE 108
#define DLT_DEVICE 0
#define DLT_VOLUME 2
#define ETF_VOLUME 1
#define ID_WRITE_PROTECTED 80
#define MODE_DATESTAMP 0x20
#define MODE_EXTENSION 0x40
#define EXTENSIONID 0x4558
#define AFS_ERROR_DOSLIST_ADD "doslist add"
#define AFS_ERROR_READ_EXTENSION "read"
#define AFS_ERROR_EXTENSION_INVALID "invalid"
#define LDF_VOLUMES 8
#define LDF_WRITE 2
typedef SIPTR BPTR;
typedef void *APTR;
typedef const char *CONST_STRPTR;
#define BADDR(x) ((void *)(x))
#define MKBADDR(x) ((SIPTR)(x))

struct MinNode { struct MinNode *mln_Succ, *mln_Pred; };
struct MinList { struct MinNode *mlh_Head, *mlh_Tail, *mlh_TailPred; };
#define HeadOf(list) ((void *)((list)->mlh_Head))
#define IsMinListEmpty(x) (((x)->mlh_TailPred) == (struct MinNode *)(x))

struct DateStamp { LONG ds_Days, ds_Minute, ds_Tick; };
struct DeviceList { BPTR dl_Next; LONG dl_Type; void *dl_Task; struct DateStamp dl_VolumeDate; BPTR dl_LockList; LONG dl_DiskType; };
#define DosList DeviceList
#define dol_Next dl_Next
#define dol_Type dl_Type
#define dol_Task dl_Task
struct DosInfo { BPTR di_DevInfo; };
struct RootNode { BPTR rn_Info; };
struct DosLibrary { struct RootNode *dl_Root; };
static struct DosInfo dosinfo;
static struct RootNode rootnode = { (BPTR)&dosinfo };
static struct DosLibrary dosbase = { &rootnode };
#define DOSBase (&dosbase)

struct Node { char *ln_Name; };
struct Message { struct Node mn_Node; };
struct DosPacket { LONG dp_Type, dp_Res1, dp_Res2; };
struct MsgPort { struct Message *q[4]; int n, i; };

struct rootblock { LONG disktype; ULONG options, datestamp, extension; UWORD creationday, creationminute, creationtick, reserved_blksize; UBYTE diskname[32]; };
struct cachedblock { void *dummy; };
struct crootblockextension { struct volumedata *volume; ULONG blocknr; struct { UWORD id; struct { ULONG operation_id; } tobedone; } blk; };
struct volumedata {
	struct volumedata *next, *prev;
	ULONG reindexdir, reindexanchor, reindexnext;
	struct MinList fileentries;
	struct rootblock *rootblk;
	struct DeviceList *devlist;
	BOOL metadata_error;
	UWORD rescluster;
	struct crootblockextension *rblkextension;
	ULONG rootsum[3], extnr;
};
struct FileLock { BPTR fl_Link; void *fl_Task; };
typedef struct listentry {
	struct listentry *next, *prev;
	struct FileLock lock;
	struct { struct { UBYTE type; } flags; } type;
	struct { struct { struct volumedata *volume; } volume; } info;
	struct volumedata *volume;
} listentry_t;
typedef struct { listentry_t le; } fileentry_t;
#define LOCKTOFILEENTRY(l) ((fileentry_t *)(((UBYTE *)l) - offsetof(fileentry_t, le.lock)))

typedef struct globaldata {
	struct volumedata *currentvolume;
	struct rootblock *rootblock;
	BOOL dirty, newvolumepending, updatefailshown, inhibit_metadata_error;
	BYTE softprotect;
	ULONG diskstate;
	UWORD fnsize, mountretries;
	struct MinList volumes;
	struct MsgPort *msgport;
	LONG (*ErrorMsg)(const char *, void *, ULONG, struct globaldata *);
} globaldata;

/* ---- event log and lock state ---------------------------------------- */
static char evlog[64];
static int locked, nbad_unlocked, nbad_locked;
static void ev(char c) { size_t n = strlen(evlog); if (n < sizeof evlog - 1) evlog[n] = c; }
/* a call that may read or write the disk or show a requester */
static void outside(char c) { ev(c); if (locked) nbad_unlocked++; }
/* a call that searches or changes the dos list */
static void inside(char c) { ev(c); if (!locked) nbad_locked++; }

static BOOL k_busy, k_add_ok, k_init_fail, k_protect, k_torn, k_upd_fail;
static struct crootblockextension k_ext;    /* that of the new volume, if it has an unfinished delete */
static int k_clash;                         /* AddDosEntry refuses this many entries first */
static int nfreebuf, nfreedos, nreturned, ndelay, ninhibited;
static LONG delay_ticks;
static struct volumedata oldvol, newvol;
static struct DeviceList newdl;

static struct DeviceList olddl;
static BPTR unl_locklist;                   /* the old entry's lock fields as the list is unlocked */
static void *unl_task;

static void *AttemptLockDosList(ULONG f) { ev('K'); if (k_busy) return NULL; locked++; return (void *)1; }
static void UnLockDosList(ULONG f) { ev('U'); locked--; unl_locklist = olddl.dl_LockList; unl_task = olddl.dl_Task; }

static void RequestCurrentVolumeBack(globaldata *g) { outside('Q'); }
static BOOL UpdateDisk(globaldata *g) { outside('W'); g->dirty = k_upd_fail; return !k_upd_fail; }
static void FlushDataCache(globaldata *g) { ev('f'); }
static void FreeUnusedResources(struct volumedata *v, globaldata *g) { ev('u'); }
static struct DeviceList *removed, *added_last;
static LONG RemDosEntry(struct DosList *d) { inside('r'); removed = d; return 1; }
static void FreeDosEntry(struct DosList *d) { ev('x'); nfreedos++; }
static void MinRemove(void *n) { }
static void MinAddHead(void *l, void *n) { }
/* freed memory: a read of the volume after this finds garbage */
static void FreeVolumeResources(struct volumedata *v, globaldata *g) { ev('v'); memset(v, 0x55, sizeof *v); }
static void CreateInputEvent(BOOL inserted, globaldata *g) { outside('E'); }
static void FreeBufmem(void *p, globaldata *g) { ev('F'); nfreebuf++; }
static void TakeOverLocks(struct FileLock *l, globaldata *g) { inside('t'); }
static BOOL SameDiskDL(struct rootblock *rb, struct DeviceList *dl) { inside('s'); return rb->creationday == dl->dl_VolumeDate.ds_Days; }
static void BCPLtoCString(UBYTE *dst, int size, UBYTE *src) { dst[0] = 0; }
static struct DeviceList *MakeDosEntry(UBYTE *name, LONG type) { ev('m'); memset(&newdl, 0, sizeof newdl); return &newdl; }
static LONG AddDosEntry(struct DosList *d) { inside('a'); if (k_clash) { k_clash--; return 0; } added_last = d; return k_add_ok; }
static LONG ErrorMsg(const char *msg, void *arg, globaldata *g) { outside('!'); return 0; }
static struct volumedata *MakeVolumeData(struct rootblock *rb, globaldata *g) { outside('V'); newvol.rootblk = rb; return &newvol; }
#include "gen/MountErrorMsg.c"
static LONG _NormalErrorMsg(const char *m, void *a, ULONG n, globaldata *g) { return 1; }
static int loud, again;	/* InitModules ran with the requester on; so often is a failed read tried again */
/* the name length: from the extension, else 32 (init.c) */
static void InitModules(struct volumedata *v, BOOL formatting, globaldata *g) { outside('I'); loud = g->ErrorMsg != MountErrorMsg || g->ErrorMsg("", NULL, 1, g); for (again = 0; again < 9 && g->ErrorMsg("", NULL, 2, g); again++); v->metadata_error = k_init_fail; g->softprotect = k_protect; if (k_ext.blk.tobedone.operation_id) v->rblkextension = &k_ext; g->fnsize = v->rblkextension ? 50 : 32; }
static void FindEntriesAgain(globaldata *g) { outside('A'); loud |= g->ErrorMsg != MountErrorMsg; }
static BOOL IsRootTorn(globaldata *g) { return k_torn; }
static void MakeRBlkExtension(globaldata *g) { outside('X'); }
static ULONG extbuf[300], readblk, k_readerr;	/* extbuf: the extension read from the disk */
static UWORD k_extid;
static void *AllocBufmemR(ULONG size, globaldata *g) { return extbuf; }
static ULONG RootSum(struct rootblock *rb) { return 1000 + rb->creationday; }
static void KnowExtension(struct volumedata *v) { v->extnr = v->rblkextension->blocknr; }
static BOOL knowsroot(globaldata *g) { ULONG *s = g->currentvolume->rootsum; return s[0] == 1002 && s[1] == 1002 && s[2] == 1002; }	/* newrb: day 2 */
static ULONG RawRead(UBYTE *buf, ULONG blocks, ULONG blk, globaldata *g) { outside('R'); readblk = knowsroot(g) ? blk : -1; *(UWORD *)buf = k_extid; return k_readerr; }

static struct Message *GetMsg(struct MsgPort *p) { return p->i < p->n ? p->q[p->i++] : NULL; }
static void ReturnPacket(struct DosPacket *pkt, struct MsgPort *port, globaldata *g) { nreturned++; }
/* the packet processor of an inhibited (no DOS disk) handler: marks what it got */
static void InhibitedCommands(struct DosPacket *pkt, globaldata *g) { ninhibited++; pkt->dp_Res1 = 7; pkt->dp_Res2 = 0; }
static void Delay(LONG ticks) { ndelay++; delay_ticks = ticks; }

static BOOL DiskRemoveSequence(globaldata *g);
#include "gen/DiskRemoveSequence.c"		/* the REAL functions from ../../volume.c */
#include "gen/SafeDiskRemoveSequence.c"
#include "gen/LoadRBlkExtension.c"
#include "gen/EntryInUse.c"
#include "gen/AddVolumeEntry.c"
#include "gen/ChangedElsewhere.c"
static void IxForget(ULONG dir, BOOL all, globaldata *g) { (void)dir; (void)all; (void)g; }
#include "gen/DiskInsertSequence.c"
#include "gen/FailQueuedPackets.c"

/* ---- harness ----------------------------------------------------------- */
static struct MsgPort port, port2;          /* port2: the handler of another device */
static globaldata g;
static struct rootblock oldrb, newrb;
static struct DeviceList otherdl, devdl;    /* devdl: the entry of that device */
static listentry_t le;

static void newlist(struct MinList *l)
{
	l->mlh_Head = (struct MinNode *)&l->mlh_Tail;
	l->mlh_Tail = NULL;
	l->mlh_TailPred = (struct MinNode *)&l->mlh_Head;
}

static void reset(struct volumedata *cur, BOOL dirty)
{
	memset(evlog, 0, sizeof evlog);
	locked = nbad_unlocked = nbad_locked = 0;
	nfreebuf = nfreedos = nreturned = ndelay = 0; delay_ticks = 0;
	k_busy = FALSE; k_add_ok = TRUE; k_init_fail = k_protect = k_torn = k_upd_fail = FALSE; k_clash = 0; k_ext.blk.tobedone.operation_id = 0;
	memset(&devdl, 0, sizeof devdl); devdl.dl_Type = DLT_DEVICE; devdl.dl_Task = &port2;
	unl_locklist = -1; unl_task = (void *)-1;
	memset(&g, 0, sizeof g);
	memset(&oldvol, 0, sizeof oldvol); memset(&newvol, 0, sizeof newvol);
	memset(&olddl, 0, sizeof olddl); memset(&otherdl, 0, sizeof otherdl);
	memset(&le, 0, sizeof le); memset(&port, 0, sizeof port);
	newlist(&oldvol.fileentries);
	oldrb.creationday = 1; newrb.creationday = 2;
	oldvol.rootblk = &oldrb; oldvol.devlist = &olddl;
	olddl.dl_Type = DLT_VOLUME; olddl.dl_VolumeDate.ds_Days = 1;
	otherdl.dl_Type = DLT_VOLUME; otherdl.dl_VolumeDate.ds_Days = 9;
	dosinfo.di_DevInfo = (BPTR)&otherdl;
	g.msgport = &port;
	g.currentvolume = cur;
	g.rootblock = cur ? cur->rootblk : NULL;
	g.dirty = dirty;
	g.mountretries = 3;                     /* NewVolume */
}

/* the old volume has an open lock: its entry stays in the dos list, and it knows the root of newrb */
static void with_lock(void)
{
	oldvol.rootsum[0] = oldvol.rootsum[1] = oldvol.rootsum[2] = 1002;
	le.volume = &oldvol;
	oldvol.fileentries.mlh_Head = (struct MinNode *)&le;
	oldvol.fileentries.mlh_TailPred = (struct MinNode *)&le;
}

static void lockcheck(const char *what)
{
	CHECK(locked == 0 && nbad_unlocked == 0 && nbad_locked == 0,
		  "%s: lock balance %d, %d calls with the list locked that need it free, %d dos list calls without the lock (log %s)",
		  what, locked, nbad_unlocked, nbad_locked, evlog);
}

int main(void)
{
	BOOL r;
	static const LONG volacts[] = { ACTION_INHIBIT, ACTION_FORMAT, ACTION_DIE, ACTION_SERIALIZE_DISK,
		ACTION_DISK_INFO, ACTION_INFO, ACTION_IS_PFS2 };
	struct DosPacket pk[2];
	struct Message msg[2];
	int i;

	/* --- DiskRemoveSequence ------------------------------------------------ */
	reset(&oldvol, TRUE);
	r = DiskRemoveSequence(&g);
	CHECK(r && strcmp(evlog, "QW") == 0 && g.currentvolume == &oldvol && !g.dirty,
		  "dirty volume: asked back and written without the dos list lock (log %s)", evlog);
	lockcheck("remove dirty");

	reset(&oldvol, TRUE);
	k_busy = TRUE;
	r = DiskRemoveSequence(&g);
	CHECK(r && strcmp(evlog, "QW") == 0 && !g.dirty, "dirty volume: written even while the list is locked (log %s)", evlog);

	for (i = 0; i < 2; i++)
	{
		reset(&oldvol, TRUE);
		oldvol.rootsum[0] = 1000; oldvol.rootsum[1] = 1001; oldvol.rootsum[2] = 1003; k_upd_fail = i;
		r = DiskRemoveSequence(&g);
		CHECK(r && !g.dirty && oldvol.rootsum[0] == (i ? 0 : 1000) && oldvol.rootsum[1] == (i ? 0 : 1001) && oldvol.rootsum[2] == (i ? 0 : 1003) && g.newvolumepending == i,
			  "dirty volume, changes %s: the next mount %s (%u, %u)", i ? "given up" : "written",
			  i ? "looks for what is open" : "knows the root", oldvol.rootsum[0], oldvol.rootsum[1]);
	}

	reset(&oldvol, FALSE);
	r = DiskRemoveSequence(&g);
	CHECK(r && strcmp(evlog, "KfrxvUE") == 0 && g.currentvolume == NULL && g.rootblock == NULL,
		  "clean volume: entry removed under the lock, input event after it (log %s)", evlog);
	lockcheck("remove clean");

	reset(&oldvol, FALSE);
	k_busy = TRUE;
	r = DiskRemoveSequence(&g);
	CHECK(!r && strcmp(evlog, "K") == 0 && g.currentvolume == &oldvol && g.rootblock == &oldrb,
		  "list locked: FALSE, volume still mounted, nothing touched (log %s)", evlog);
	lockcheck("remove busy");

	reset(&oldvol, FALSE);
	with_lock();
	olddl.dl_Task = &port;
	oldrb.creationtick = 7; olddl.dl_VolumeDate.ds_Tick = 8;	/* a copy had another date */
	r = DiskRemoveSequence(&g);
	CHECK(olddl.dl_VolumeDate.ds_Tick == 7, "open lock: the entry has the date of the disk (%d)", (int)olddl.dl_VolumeDate.ds_Tick);
	CHECK(r && strcmp(evlog, "KfuUE") == 0 && olddl.dl_LockList == MKBADDR(&le.lock) && olddl.dl_Task == NULL,
		  "open lock: entry kept and handed its locks (log %s)", evlog);
	CHECK(unl_locklist == MKBADDR(&le.lock) && unl_task == NULL, "open lock: locks handed over while the list is locked");
	lockcheck("remove with locks");

	/* --- SafeDiskRemoveSequence --------------------------------------------- */
	reset(&oldvol, TRUE);
	k_busy = TRUE;
	r = SafeDiskRemoveSequence(&g);
	CHECK(!r && strcmp(evlog, "QWK") == 0 && g.currentvolume == &oldvol && !g.dirty,
		  "list locked: changes written, then FALSE with the volume mounted (log %s)", evlog);
	lockcheck("safe remove busy");

	reset(&oldvol, TRUE);
	oldvol.metadata_error = TRUE;
	r = SafeDiskRemoveSequence(&g);
	CHECK(r && strcmp(evlog, "QWKfrxvUE") == 0 && g.currentvolume == NULL && g.inhibit_metadata_error,
		  "written, removed, metadata error remembered (log %s)", evlog);
	lockcheck("safe remove");

	reset(&oldvol, FALSE);
	oldvol.metadata_error = TRUE;
	r = SafeDiskRemoveSequence(&g);
	CHECK(r && strcmp(evlog, "KfrxvUE") == 0 && g.currentvolume == NULL && g.inhibit_metadata_error,
		  "clean volume: removed, metadata error remembered before it is freed (log %s)", evlog);
	lockcheck("safe remove clean");

	/* --- DiskInsertSequence ----------------------------------------------- */
	reset(NULL, FALSE);
	k_busy = TRUE;
	r = DiskInsertSequence(&newrb, &g);
	CHECK(r && strcmp(evlog, "KF") == 0 && g.newvolumepending && nfreebuf == 1 && g.currentvolume == NULL,
		  "list locked: nothing done, rootblock freed, retried from the main loop (log %s)", evlog);
	lockcheck("insert busy");

	reset(NULL, FALSE);
	r = DiskInsertSequence(&newrb, &g);
	CHECK(r && strcmp(evlog, "KsmaUVIXE") == 0 && g.currentvolume == &newvol && newvol.devlist == &newdl &&
		  newdl.dl_Task == &port && g.dirty && !g.newvolumepending,
		  "new volume: entry added under the lock, volume read after it (log %s)", evlog);
	CHECK(knowsroot(&g), "new volume: it knows the root of the disk (%u, %u)", newvol.rootsum[0], newvol.rootsum[1]);
	CHECK(!loud && again == 3 && g.ErrorMsg == _NormalErrorMsg,
		  "new volume: read without a requester (%d), %d reads tried again, the requester is back after it", loud, again);
	lockcheck("insert new");

	for (i = 0; i < 2; i++)
	{
		reset(NULL, FALSE);
		if (i)
			g.diskstate = ID_WRITE_PROTECTED;
		else
			k_protect = TRUE;
		r = DiskInsertSequence(&newrb, &g);
		CHECK(r && g.currentvolume == &newvol && !g.dirty, "%s: mounted, nothing to write (dirty %d)",
			  i ? "write protected medium" : "protected while it is read in", g.dirty);
		CHECK(!newvol.metadata_error, "%d: and is not damaged", i);
	}

	for (i = 0; i < 2; i++)
	{
		reset(NULL, FALSE);
		k_ext.blk.tobedone.operation_id = 2;
		if (i)
			g.diskstate = ID_WRITE_PROTECTED;
		r = DiskInsertSequence(&newrb, &g);
		CHECK(r && g.currentvolume == &newvol && newvol.metadata_error == i && g.dirty == !i,
			  "unfinished delete, %s: mounted, %s", i ? "write protected medium" : "writable", i ? "nothing is written before the next mount" : "in use");
	}

	reset(NULL, FALSE);
	k_add_ok = FALSE;
	r = DiskInsertSequence(&newrb, &g);
	CHECK(!r && strcmp(evlog, "KsmaaaaaaaaaaU!x") == 0 && nfreedos == 1 && g.currentvolume == NULL,
		  "entry not added: requester after the unlock, entry freed (log %s)", evlog);
	lockcheck("insert add fails");

	reset(NULL, FALSE);
	k_init_fail = TRUE;
	r = DiskInsertSequence(&newrb, &g);
	CHECK(!r && strcmp(evlog, "KsmaUVI") == 0 && g.currentvolume == &newvol && !loud && g.ErrorMsg == _NormalErrorMsg,
		  "unreadable metadata: FALSE after the unlock without a requester (%d), the caller removes the volume (log %s)", loud, evlog);
	lockcheck("insert init fails");

	reset(NULL, FALSE);
	with_lock();
	olddl.dl_LockList = MKBADDR(&le.lock);
	olddl.dl_VolumeDate.ds_Days = 2;            /* the inserted disk */
	otherdl.dl_Next = (BPTR)&olddl;
	r = DiskInsertSequence(&newrb, &g);
	CHECK(r && strcmp(evlog, "KssFtUIXE") == 0 && g.currentvolume == &oldvol && oldvol.rootblk == &newrb &&
		  olddl.dl_LockList == 0 && olddl.dl_Task == &port,
		  "known volume with locks: taken over under the lock, read after it (log %s)", evlog);
	CHECK(unl_locklist == 0 && unl_task == &port, "known volume with locks: entry is ours again before the unlock");
	lockcheck("insert takeover");

	/* another root than the one it knew, read in well and not */
	for (i = 0; i < 2; i++)
	{
		reset(NULL, FALSE);
		with_lock();
		oldvol.rootsum[0] = oldvol.rootsum[1] = oldvol.rootsum[2] = 0;
		olddl.dl_LockList = MKBADDR(&le.lock);
		olddl.dl_VolumeDate.ds_Days = 2;
		otherdl.dl_Next = (BPTR)&olddl;
		k_init_fail = i;
		r = DiskInsertSequence(&newrb, &g);
		CHECK(r == !i && strcmp(evlog, i ? "KssFtUI" : "KssFtUIAXE") == 0 && !loud && knowsroot(&g),
			  "changed elsewhere, %s: what is open is looked for %s (log %s, requester %d)", i ? "cannot be read" : "readable",
			  i ? "at no time" : "after the volume is read in", evlog, loud);
		lockcheck("insert changed");
	}

	/* the same with an extension: 0 good, 1 read error, 2 no extension block,
	 * 3 the flag without a block number, 4 a block number without the flag,
	 * 5 good, but the root is torn */
	for (i = 0; i < 6; i++)
	{
		static struct crootblockextension oldext;
		int have = i % 5 == 0, nowrite = i == 1 || i == 2 || i == 5;

		reset(NULL, FALSE);
		with_lock();
		olddl.dl_LockList = MKBADDR(&le.lock);
		olddl.dl_VolumeDate.ds_Days = 2;
		otherdl.dl_Next = (BPTR)&olddl;
		oldvol.rblkextension = &oldext; oldvol.extnr = 299;
		newrb.options = i == 4 ? 0 : MODE_EXTENSION; newrb.extension = i == 3 ? 0 : 300; newrb.reserved_blksize = 1024;
		k_readerr = i == 1; k_extid = i == 2 ? 0 : EXTENSIONID; k_torn = i == 5;
		readblk = 0; newrb.datestamp = 0;
		r = DiskInsertSequence(&newrb, &g);
		CHECK(r && strcmp(evlog, have ? "KssFtUFRIE" : i > 2 ? "KssFtUFIXE" : "KssFtUFR!FIE") == 0 && readblk == (have || nowrite ? 300 : 0),
			  "extension %d: the one from before freed, the one on disk read after the unlock (log %s)", i, evlog);
		CHECK(have ? oldvol.rblkextension == (void *)extbuf && oldvol.rblkextension->blocknr == 300 &&
			  oldvol.rblkextension->volume == &oldvol && (newrb.options & MODE_EXTENSION) :
			  !oldvol.rblkextension && (i == 3 || !(newrb.options & MODE_EXTENSION)),
			  "extension %d: the volume has the one on disk, or none", i);
		CHECK(oldvol.extnr == (have ? 300 : 0), "extension %d: it knows the one on disk, not the one from before (%u)", i, oldvol.extnr);
		/* a new extension in place of a lost one would lose the deldir and the name length;
		 * with a torn root blocks in use count as free */
		CHECK(nowrite ? oldvol.metadata_error && !g.dirty && !newrb.datestamp :
			  !oldvol.metadata_error && g.dirty && newrb.datestamp == 1,
			  "extension %d: lost, or a torn root: no write until a repair, the volume is read; else in use (error %d dirty %d)",
			  i, oldvol.metadata_error, g.dirty);
		CHECK(g.fnsize == (nowrite ? FNSIZE - 1 : have ? 50 : 32),
			  "extension %d: nothing is written, so a name of any length is found (fnsize %d)", i, g.fnsize);
		lockcheck("insert takeover with an extension");
	}
	memset(&newrb, 0, sizeof newrb);

	reset(NULL, FALSE);
	olddl.dl_VolumeDate.ds_Days = 2;
	otherdl.dl_Next = (BPTR)&olddl;
	r = DiskInsertSequence(&newrb, &g);
	CHECK(r && strcmp(evlog, "KssrxmaUVIXE") == 0 && g.currentvolume == &newvol,
		  "known volume without locks: old entry replaced under the lock (log %s)", evlog);
	lockcheck("insert empty entry");

	/* a copy of a disk that another device has mounted: the device behind and before
	 * the volume in the list, then no such device any more, then our own entry */
	for (i = 0; i < 4; i++)
	{
		reset(NULL, FALSE);
		olddl.dl_VolumeDate.ds_Days = 2;
		olddl.dl_Task = i == 3 ? &port : &port2;
		if (i == 2) devdl.dl_Task = NULL;
		if (i == 3) devdl.dl_Task = &port;
		otherdl.dl_Next = (BPTR)(i ? &devdl : &olddl);
		(i ? &devdl : &olddl)->dl_Next = (BPTR)(i ? &olddl : &devdl);
		newrb.creationtick = 7;
		if (i < 2) k_clash = i + 1;
		r = DiskInsertSequence(&newrb, &g);
		CHECK(r && strcmp(evlog, i == 0 ? "KssmaaraUVIXE" : i == 1 ? "KssmaaaraUVIXE" : "KssrxmaUVIXE") == 0 && newvol.devlist == &newdl &&
			  removed == &olddl && added_last == (i < 2 ? &olddl : &newdl) && olddl.dl_Task == (i == 3 ? &port : &port2),
			  "copy %d: the entry of a mounted disk stays and goes to the front, one without a device is replaced (log %s)", i, evlog);
		CHECK(newdl.dl_VolumeDate.ds_Tick == (i < 2 ? 8 + i : 7) && newrb.creationtick == 7,
			  "copy %d: another date only where DOS refuses it, the disk keeps its own (%d)", i, (int)newdl.dl_VolumeDate.ds_Tick);
		lockcheck("insert copy");
	}
	memset(&newrb, 0, sizeof newrb);

	/* a copy that comes back with locks, its entry behind and before that of the original */
	for (i = 0; i < 2; i++)
	{
		reset(NULL, FALSE);
		with_lock();
		olddl.dl_LockList = MKBADDR(&le.lock);
		olddl.dl_VolumeDate.ds_Days = otherdl.dl_VolumeDate.ds_Days = 2;
		otherdl.dl_Task = &port2;
		dosinfo.di_DevInfo = (BPTR)(i ? &olddl : &otherdl);
		(i ? &olddl : &otherdl)->dl_Next = (BPTR)(i ? &otherdl : &olddl);
		(i ? &otherdl : &olddl)->dl_Next = (BPTR)&devdl;
		k_clash = 1;
		r = DiskInsertSequence(&newrb, &g);
		CHECK(r && strcmp(evlog, "KssFtraaraUIXE") == 0 && g.currentvolume == &oldvol && olddl.dl_Task == &port &&
			  removed == &otherdl && added_last == &otherdl && otherdl.dl_Task == &port2,
			  "copy with locks %d: its locks are taken over, the original goes to the front (log %s)", i, evlog);
		CHECK(olddl.dl_VolumeDate.ds_Tick == 1 && otherdl.dl_VolumeDate.ds_Tick == 0,
			  "copy with locks %d: the copy gets another date, the original keeps its own", i);
		lockcheck("insert copy with locks");
	}

	/* --- FailQueuedPackets ------------------------------------------------- */
	for (i = 0; i < 9; i++)
	{
		reset(NULL, FALSE);
		ninhibited = 0;
		pk[0].dp_Type = i < 7 ? volacts[i] : i == 7 ? ACTION_FREE_LOCK : ACTION_READ;
		pk[0].dp_Res1 = DOSTRUE; pk[0].dp_Res2 = 0;
		pk[1] = pk[0];
		msg[0].mn_Node.ln_Name = (char *)&pk[0]; msg[1].mn_Node.ln_Name = (char *)&pk[1];
		port.q[0] = &msg[0]; port.q[1] = &msg[1]; port.n = 2;
		FailQueuedPackets(&g);
		if (i < 7)
			CHECK(ninhibited == 0 && pk[0].dp_Res1 == DOSFALSE && pk[0].dp_Res2 == ERROR_NOT_A_DOS_DISK &&
				  pk[1].dp_Res1 == DOSFALSE && pk[1].dp_Res2 == ERROR_NOT_A_DOS_DISK,
				  "packet %ld acting on the volume or the handler fails", (long)pk[0].dp_Type);
		else
			CHECK(ninhibited == 2 && pk[0].dp_Res1 == 7 && pk[1].dp_Res1 == 7,
				  "packet %ld answered as by an inhibited handler", (long)pk[0].dp_Type);
		CHECK(nreturned == 2 && port.i == 2 && ndelay == 1 && delay_ticks == 5,
			  "packet %ld: all queued packets returned, then 5 ticks of wait (%d returned, %d waits)",
			  (long)pk[0].dp_Type, nreturned, ndelay);
	}

	if (fails) { printf("doslist_lock_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: the dos list is locked only for its own entries, a locked list changes nothing\n");
	return 0;
}
