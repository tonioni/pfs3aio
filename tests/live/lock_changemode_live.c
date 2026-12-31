/* LIVE @src lock.c @func AccessConflict @func _ChangeAccessMode @func _AddListEntry
 *
 * Changes the mode of a lock with the checkout's real code. dos.library and
 * TakeOverLocks follow fl_Link from lock to lock, so a lock keeps its place in
 * the list: the links stay those of the list. A shared lock becomes exclusive
 * unless another lock is on the same object; its own entry does not count.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

#define DB(x)
#define SHARED_LOCK (-2)
#define EXCLUSIVE_LOCK (-1)
#define MODE_NEWFILE 1006
#define ET_SHAREDREAD 0
#define ET_SHAREDWRITE 1
#define ET_EXCLWRITE 3
#define ETF_VOLUME 1
#define ETF_FILEENTRY 2
#define ETF_LOCK 3
#define MKBADDR(x) ((SIPTR)(x))

struct MinNode { struct MinNode *mln_Succ, *mln_Pred; };
struct MinList { struct MinNode *mlh_Head, *mlh_Tail, *mlh_TailPred; };
#define HeadOf(list) ((void *)((list)->mlh_Head))
#define IsMinListEmpty(x) (((x)->mlh_TailPred) == (struct MinNode *)(x))

typedef union { struct { unsigned access:2, type:2, dir:1; } flags; } listtype;
#define SHAREDLOCK(t) ((t).flags.access <= 1)
struct volumedata { struct MinList fileentries; };
struct FileLock { SIPTR fl_Link; LONG fl_Access; };
typedef struct listentry {
	struct listentry *next, *prev;
	struct FileLock lock;
	listtype type;
	ULONG anodenr;
	struct volumedata *volume;
} listentry_t;
typedef struct globaldata { int dummy; } globaldata;

static void MinRemove(void *n) { struct MinNode *x = n; x->mln_Pred->mln_Succ = x->mln_Succ; x->mln_Succ->mln_Pred = x->mln_Pred; }
static void MinAddHead(struct MinList *l, void *n)
{
	struct MinNode *x = n, *h = l->mlh_Head;

	x->mln_Succ = h; x->mln_Pred = (struct MinNode *)l;
	h->mln_Pred = x; l->mlh_Head = x;
}

BOOL AccessConflict(listentry_t *entry);
#include "gen/AccessConflict.c"
#include "gen/_ChangeAccessMode.c"
#include "gen/_AddListEntry.c"

static struct volumedata vol;
static listentry_t e[4];
static globaldata G;

/* e[0] is added first, so it is the last one of the list */
static void setup(ULONG lastanode)
{
	int i;

	memset(e, 0, sizeof(e));
	vol.fileentries.mlh_Head = (struct MinNode *)&vol.fileentries.mlh_Tail;
	vol.fileentries.mlh_Tail = NULL;
	vol.fileentries.mlh_TailPred = (struct MinNode *)&vol.fileentries;
	for (i = 0; i < 4; i++)
	{
		e[i].volume = &vol;
		e[i].anodenr = i == 3 ? lastanode : 100 + i;
		e[i].type.flags.type = ETF_LOCK;
		e[i].lock.fl_Access = SHARED_LOCK;
		CHECK(_AddListEntry(&e[i], &G), "shared lock %d added", i);
	}
}

static BOOL links_right(void)
{
	listentry_t *x = HeadOf(&vol.fileentries);
	int n = 0;

	for (; x->next; x = x->next, n++)
		if (x->lock.fl_Link != (x->next->next ? MKBADDR(&x->next->lock) : 0))
			return FALSE;
	return n == 4;
}

int main(void)
{
	SIPTR error;
	int i;

	for (i = 0; i < 4; i++)
	{
		setup(103); error = 0;
		CHECK(_ChangeAccessMode(&e[i], EXCLUSIVE_LOCK, &error, &G) && !error && e[i].lock.fl_Access == EXCLUSIVE_LOCK &&
			  e[i].type.flags.access == ET_EXCLWRITE, "lock %d alone on its object: exclusive", i);
		CHECK(links_right(), "lock %d: every fl_Link is the next lock of the list", i);
		CHECK(_ChangeAccessMode(&e[i], SHARED_LOCK, &error, &G) && e[i].lock.fl_Access == SHARED_LOCK &&
			  e[i].type.flags.access == ET_SHAREDREAD && links_right(), "lock %d: shared again", i);
	}

	for (i = 0; i < 2; i++)				/* e[0] and e[3], the last and the first of the list, on one object */
	{
		setup(100); error = 0;
		CHECK(!_ChangeAccessMode(&e[i * 3], EXCLUSIVE_LOCK, &error, &G) && error == ERROR_OBJECT_IN_USE &&
			  e[i * 3].lock.fl_Access == SHARED_LOCK && e[i * 3].type.flags.access == ET_SHAREDREAD && links_right(),
			  "two locks on the object: ERROR_OBJECT_IN_USE, the lock as before");
	}

	if (fails) { printf("lock_changemode_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a lock changes its mode without leaving its place in the lock list\n");
	return 0;
}
