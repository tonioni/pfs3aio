/* LIVE @src pfsdoctor/console.c @func pfsfree @func NeedMem @func pfsmalloc @func pfscalloc @func CloseVolume @src pfsdoctor/standardscan.c @func StandardScan
 *
 * Without memory a repair must not go on: a block that was never read looks
 * damaged, and its files would be removed. The scan ends at once wherever the
 * memory is missing, its answer is out of memory, and what it had is freed
 * when the volume is closed, each piece once.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <setjmp.h>
#include "live.h"

typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_out_of_memory };
#define MEMF_CLEAR 1
#define SSF_CHECK 1
#define SSF_FIX 2
#define SSF_GEN_BMMASK 0

struct MinNode { struct MinNode *mln_Succ, *mln_Pred; };
struct Node { struct MinNode n; };
struct MinList { struct MinNode *mlh_Head, *mlh_Tail, *mlh_TailPred; };
struct List { struct MinList l; };
static struct MinList memlist = { (struct MinNode *)&memlist.mlh_Tail, NULL, (struct MinNode *)&memlist.mlh_Head };
static void MinAddHead(struct MinList *l, struct MinNode *n)
{
	n->mln_Succ = l->mlh_Head;
	n->mln_Pred = (struct MinNode *)&l->mlh_Head;
	l->mlh_Head->mln_Pred = n;
	l->mlh_Head = n;
}
static void MinRemove(struct MinNode *n) { n->mln_Pred->mln_Succ = n->mln_Succ; n->mln_Succ->mln_Pred = n->mln_Pred; }
static struct Node *RemHead(struct List *l)
{
	struct MinNode *n = l->l.mlh_Head;

	if (!n->mln_Succ)
		return NULL;
	MinRemove(n);
	return (struct Node *)n;
}

/* 'left' allocations work, 'live' of them are not freed yet */
static int left, live;
static void *AllocVec(size_t n, ULONG flags)
{
	if (!left)
		return NULL;
	left--; live++;
	return flags & MEMF_CLEAR ? calloc(1, n) : malloc(n);
}
static void FreeVec(void *p) { if (p) live--; free(p); }

static void FreeCache(void) { }
static UBYTE *detectbuf;
static void FreeBufMem(void *p) { FreeVec(p); }
static BOOL inhibited;
static struct { char name[8]; } targetdevice;
#define Inhibit(n, f)
#define CloseDevice(r)
#define DeleteIORequest(r)
#define DeleteMsgPort(p)
static void showmsg(const char *t, ...) { (void)t; }
static struct { void *request, *port; void (*showmsg)(const char *, ...); } volume = { NULL, NULL, showmsg };
static bool aborting;
static struct { int unused; } ss, stats;
jmp_buf giveup;
void *pfscalloc(size_t a, size_t b);
void *pfsmalloc(size_t a);
void pfsfree(void *p);

static bool went;
static error_t mainStandardScan(uint32 flags)
{
	char *a = pfscalloc(2, 8), *b = pfsmalloc(100), *c;
	int i, set = 0;

	(void)flags;
	for (i = 0; i < 16; i++)
		set |= a[i];
	CHECK(!set, "pfscalloc: the memory is cleared");
	memset(a, 0x55, 16);
	memset(b, 0x55, 100);
	c = pfscalloc(1, 10);
	pfsfree(b);
	pfsfree(NULL);
	pfscalloc(1, 1024);
	went = true;
	pfsfree(a);
	pfsfree(c);
	return e_none;
}

static struct { bool done; uint32 multi, indexed, toolarge, errors; } ixstats;
#include "gen/pfsfree.c"
#include "gen/NeedMem.c"
#include "gen/pfsmalloc.c"
#include "gen/pfscalloc.c"
#include "gen/CloseVolume.c"
#include "gen/StandardScan.c"

int main(void)
{
	int n;
	error_t e;

	for (n = 0; n <= 4; n++)
	{
		left = n; live = 0; went = false;
		e = StandardScan(SSF_FIX);
		CHECK(went == (n == 4) && e == (n == 4 ? e_none : e_out_of_memory), "memory for %d of 4 blocks: the scan %s, error %d", n, went ? "went on" : "ended", e);
		left = 1;
		detectbuf = AllocVec(1, 0);
		CloseVolume();
		CHECK(!live, "memory for %d of 4 blocks: %d not freed", n, live);
	}

	if (fails) { printf("pfsdoctor_memory_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor ends without memory and frees what it had\n");
	return 0;
}
