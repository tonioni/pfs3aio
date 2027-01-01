/* LIVE @src lock.c @func RemoveListEntry @func FreeGoneVolumes
 *
 * A gone volume is freed only with the dos list locked; while another task
 * holds the list its entry is unlinked in Forbid and a later sweep frees it.
 * A sweep never frees the current volume or one that still has locks.
 * The locks of a volume are linked for dos.library: the one before skips the one that
 * goes, whose neighbours are read before it is removed.
 */
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include "live.h"

#define DB(x)
#define LDF_VOLUMES 8
#define LDF_WRITE 2
typedef SIPTR BPTR;
#define MKBADDR(x) ((SIPTR)(x))

struct MinNode { struct MinNode *mln_Succ, *mln_Pred; };
struct MinList { struct MinNode *mlh_Head, *mlh_Tail, *mlh_TailPred; };
#define HeadOf(list) ((void *)((list)->mlh_Head))
#define IsMinListEmpty(x) (((x)->mlh_TailPred) == (struct MinNode *)(x))
#define IsHead(node) (!((node)->prev->prev))
#define IsTail(node) (!((node)->next->next))

struct DeviceList { BPTR dl_LockList; int removed, freed; };
#define DosList DeviceList

struct volumedata {
	struct volumedata *next, *prev;
	struct MinList fileentries;
	struct DeviceList *devlist;
};
struct FileLock { BPTR fl_Link; void *fl_Task; };
typedef struct listentry {
	struct listentry *next, *prev;
	struct FileLock lock;
	struct volumedata *volume;
} listentry_t;
typedef struct { listentry_t le; } fileentry_t;

typedef struct globaldata {
	struct volumedata *currentvolume;
	struct MinList volumes;
} globaldata;

/* ---- mocks: an event log, the lock and Forbid state ------------------------- */
static char evlog[64];
static int locked, forbid, nbad;
static BOOL k_busy;
static void ev(char c) { size_t n = strlen(evlog); if (n < sizeof evlog - 1) evlog[n] = c; }

struct node { struct node *next, *prev; };
/* exec does not promise that a removed node still has its neighbours */
static void MinRemove(void *n) { struct node *x = n; x->prev->next = x->next; x->next->prev = x->prev; x->next = x->prev = NULL; }

static void *AttemptLockDosList(ULONG f) { ev('K'); if (k_busy) return NULL; locked++; return (void *)1; }
static void UnLockDosList(ULONG f) { ev('U'); locked--; }
static void Forbid(void) { ev('('); forbid++; }
static void Permit(void) { ev(')'); forbid--; }
/* nbad: an entry taken out without the lock or Forbid, or freed without the lock */
static LONG RemDosEntry(struct DosList *d) { ev('r'); d->removed++; if (!locked && !forbid) nbad++; return 1; }
static void FreeDosEntry(struct DosList *d) { ev('x'); d->freed++; if (!locked || !d->removed) nbad++; }
/* freed memory: a read of it after this finds garbage */
static void FreeVolumeResources(struct volumedata *v, globaldata *g) { ev('v'); if (!locked) nbad++; memset(v, 0x55, sizeof *v); }
static void FreeListEntry(listentry_t *e, globaldata *g) { ev('l'); memset(e, 0x55, sizeof *e); }

BOOL FreeGoneVolumes(struct volumedata *, globaldata *);
#include "gen/RemoveListEntry.c"		/* the REAL functions from ../../lock.c */
#include "gen/FreeGoneVolumes.c"

/* ---- harness: the current volume, gone ones with one lock, one with two ---- */
static globaldata g;
static struct volumedata cur, gone1, gone2, gone3;
static struct DeviceList curdl, dl1, dl2, dl3;
static listentry_t e1, e2a, e2b, e3;

static void newlist(struct MinList *l)
{
	l->mlh_Head = (struct MinNode *)&l->mlh_Tail;
	l->mlh_Tail = NULL;
	l->mlh_TailPred = (struct MinNode *)&l->mlh_Head;
}

static void addtail(struct MinList *l, void *n)
{
	struct node *x = n, *t = (struct node *)l->mlh_TailPred;

	x->next = (struct node *)&l->mlh_Tail;
	x->prev = t;
	t->next = x;
	l->mlh_TailPred = (struct MinNode *)x;
}

static void addvol(struct volumedata *v, struct DeviceList *dl)
{
	memset(v, 0, sizeof *v);
	memset(dl, 0, sizeof *dl);
	newlist(&v->fileentries);
	v->devlist = dl;
	addtail(&g.volumes, v);
}

static void addlock(struct volumedata *v, listentry_t *e)
{
	memset(e, 0, sizeof *e);
	e->volume = v;
	addtail(&v->fileentries, e);
}

static void reset(void)
{
	memset(evlog, 0, sizeof evlog);
	locked = forbid = nbad = 0;
	k_busy = FALSE;
	memset(&g, 0, sizeof g);
	newlist(&g.volumes);
	addvol(&cur, &curdl); addvol(&gone1, &dl1); addvol(&gone2, &dl2); addvol(&gone3, &dl3);
	addlock(&gone1, &e1); addlock(&gone2, &e2a); addlock(&gone2, &e2b); addlock(&gone3, &e3);
	g.currentvolume = &cur;
}

static BOOL listed(struct volumedata *v)
{
	struct volumedata *x;

	for (x = HeadOf(&g.volumes); x->next; x = x->next)
		if (x == v)
			return TRUE;
	return FALSE;
}

static void balance(const char *what)
{
	CHECK(locked == 0 && forbid == 0 && nbad == 0,
		  "%s: lock %d, Forbid %d, %d dos list calls without the lock (log %s)", what, locked, forbid, nbad, evlog);
}

int main(void)
{
	BOOL r;

	reset();
	RemoveListEntry(&e1, &g);
	CHECK(strcmp(evlog, "lKrxvU") == 0 && dl1.removed == 1 && dl1.freed == 1 && !listed(&gone1) &&
		  listed(&cur) && listed(&gone2) && listed(&gone3),
		  "list free: the entry taken out and freed under the lock (log %s)", evlog);
	balance("list free");

	reset();
	k_busy = TRUE;
	RemoveListEntry(&e1, &g);
	CHECK(strcmp(evlog, "lK(r)") == 0 && dl1.removed == 1 && dl1.freed == 0 && listed(&gone1),
		  "list locked: the entry taken out in Forbid, nothing freed (log %s)", evlog);
	RemoveListEntry(&e3, &g);
	memset(evlog, 0, sizeof evlog);
	r = FreeGoneVolumes(NULL, &g);
	CHECK(!r && strcmp(evlog, "K") == 0 && dl1.freed == 0 && dl3.freed == 0,
		  "list still locked: the sweep does nothing (log %s)", evlog);
	k_busy = FALSE;
	memset(evlog, 0, sizeof evlog);
	r = FreeGoneVolumes(NULL, &g);
	CHECK(r && strcmp(evlog, "KxvxvU") == 0 && dl1.removed == 1 && dl1.freed == 1 && dl3.removed == 1 &&
		  dl3.freed == 1 && !listed(&gone1) && !listed(&gone3) && listed(&cur) && listed(&gone2) &&
		  curdl.freed == 0 && dl2.freed == 0,
		  "list free again: both gone volumes freed, the current one and the one with locks kept (log %s)", evlog);
	balance("list locked");

	reset();
	g.currentvolume = &gone1;
	RemoveListEntry(&e1, &g);
	CHECK(strcmp(evlog, "l") == 0 && dl1.removed == 0 && listed(&gone1),
		  "last lock of the current volume: the volume stays (log %s)", evlog);
	balance("current volume");

	/* three locks on it: the first, the second, the last one goes */
	for (int i = 0; i < 3; i++)
	{
		static listentry_t l[2];
		listentry_t *all[] = { &e1, &l[0], &l[1] };

		reset();
		g.currentvolume = &gone1;
		addlock(&gone1, &l[0]); addlock(&gone1, &l[1]);
		e1.lock.fl_Link = MKBADDR(&l[0].lock); l[0].lock.fl_Link = MKBADDR(&l[1].lock);
		RemoveListEntry(all[i], &g);
		CHECK(i == 0 ? l[0].lock.fl_Link == MKBADDR(&l[1].lock) && HeadOf(&gone1.fileentries) == &l[0] :
			i == 1 ? e1.lock.fl_Link == MKBADDR(&l[1].lock) : e1.lock.fl_Link == MKBADDR(&l[0].lock) && !l[0].lock.fl_Link, "lock %d of three goes: the others are linked", i + 1);
	}

	reset();
	RemoveListEntry(&e2a, &g);
	CHECK(strcmp(evlog, "l()") == 0 && dl2.removed == 0 && dl2.dl_LockList == MKBADDR(&e2b.lock) && listed(&gone2),
		  "gone volume with a lock left: the entry stays and points at that lock (log %s)", evlog);
	balance("lock left");

	if (fails) { printf("gone_volume_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a gone volume is freed only with the dos list locked\n");
	return 0;
}
