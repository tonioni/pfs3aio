/* LIVE @src boot.c @func NextPacket @func QuitPacket
 *
 * While the volume waits for a dos list another task holds, or is to be mounted
 * anew (newvolumepending), packets wait for it, at most HOLDPASSES tries of
 * NewVolume, instead of failing for no disk or reading by what was known of it
 * before; then they go first, in order.
 * Packets a task holding the list may send are answered at once, ACTION_DIE
 * comes after the held packets, and nothing waits when no mount is due.
 *
 * After ACTION_DIE (QuitPacket) what is open can only be given back. Read, Write,
 * Seek and SetFileSize answer -1: with 0 a copy would take the file for whole.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

#define HOLDPASSES 30

struct Node { struct Node *ln_Succ, *ln_Pred; char *ln_Name; };
struct List { struct Node *lh_Head, *lh_Tail, *lh_TailPred; };
struct MinList { struct Node *mlh_Head, *mlh_Tail, *mlh_TailPred; };
struct DosPacket { LONG dp_Type, dp_Res1, dp_Res2; SIPTR dp_Arg1; };
struct Message { struct Node mn_Node; };
struct MsgPort { struct Message *q[16]; int head, tail; };
struct volumedata { int dummy; };
typedef struct globaldata {
	BOOL newvolumepending;
	struct volumedata *currentvolume;
	struct MinList heldpackets;
	UWORD holdpasses;
	struct DosPacket *action;
	struct MsgPort *msgport;
} globaldata;

static void NewList(struct List *l) { l->lh_Head = (struct Node *)&l->lh_Tail; l->lh_Tail = NULL; l->lh_TailPred = (struct Node *)&l->lh_Head; }
static void AddTail(struct List *l, struct Node *n) { n->ln_Succ = (struct Node *)&l->lh_Tail; n->ln_Pred = l->lh_TailPred; l->lh_TailPred->ln_Succ = n; l->lh_TailPred = n; }
static struct Node *RemHead(struct List *l)
{
	struct Node *n = l->lh_Head;

	if (!n->ln_Succ)
		return NULL;
	l->lh_Head = n->ln_Succ;
	n->ln_Succ->ln_Pred = (struct Node *)&l->lh_Head;
	return n;
}
static struct Message *GetMsg(struct MsgPort *p) { return p->head < p->tail ? p->q[p->head++] : NULL; }

struct NotifyRequest { int dummy; };
typedef struct { int dummy; } listentry_t;
static int returned, entries, notifies;
static listentry_t *ListEntryFromLock(SIPTR l) { return (listentry_t *)l; }
static void RemoveListEntry(listentry_t *e, globaldata *g) { (void)e; (void)g; entries++; }
static void RemoveNotify(struct NotifyRequest *r, struct MinList *l, globaldata *g) { (void)r; (void)l; (void)g; notifies++; }
static void ReturnPacket(struct DosPacket *p, struct MsgPort *m, globaldata *g) { (void)p; (void)m; (void)g; returned++; }

#include "gen/NextPacket.c"
#include "gen/QuitPacket.c"

static struct MsgPort port;
static struct Message msgs[16];
static struct DosPacket pkts[16];
static int nmsgs;
static struct volumedata vol;
static globaldata gd;

static void send(LONG type)
{
	pkts[nmsgs].dp_Type = type;
	msgs[nmsgs].mn_Node.ln_Name = (char *)&pkts[nmsgs];
	port.q[port.tail++] = &msgs[nmsgs++];
}

/* the types NextPacket hands out until it has none, as "t,t,..." */
static const char *take(void)
{
	static char s[128];
	struct Message *m;
	int n = 0;

	s[0] = 0;
	while ((m = NextPacket(&port, &gd)) && n < 120)
		n += sprintf(s + n, "%s%ld", n ? "," : "", (long)((struct DosPacket *)m->mn_Node.ln_Name)->dp_Type);
	return s;
}

static void reset(BOOL pending, struct volumedata *v, UWORD passes)
{
	port.head = port.tail = nmsgs = 0;
	NewList((struct List *)&gd.heldpackets);
	gd.newvolumepending = pending; gd.currentvolume = v; gd.holdpasses = passes;
}

#define IS(got, want, what) CHECK(!strcmp(got, want), what " (got \"%s\", want \"%s\")", got, want)

int main(void)
{
	const char *r;

	reset(FALSE, &vol, 0);
	send(ACTION_LOCATE_OBJECT); send(ACTION_DISK_INFO);
	r = take(); IS(r, "8,25", "volume mounted: every packet in order");

	reset(TRUE, NULL, 1);
	send(ACTION_FINDINPUT); send(ACTION_DISK_INFO); send(ACTION_LOCATE_OBJECT); send(ACTION_INFO);
	send(ACTION_IS_FILESYSTEM); send(ACTION_FLUSH); send(ACTION_INHIBIT);
	r = take(); IS(r, "25,26,1027,27,31", "dos list busy: queries and inhibit answered, the rest waits");
	r = take(); IS(r, "", "nothing more while the volume waits");
	gd.newvolumepending = FALSE; gd.currentvolume = &vol; send(ACTION_INFO);
	r = take(); IS(r, "1005,8,26", "volume mounted: the held packets first, in order");

	reset(TRUE, NULL, HOLDPASSES - 1);
	send(ACTION_LOCATE_OBJECT);
	r = take(); IS(r, "", "last try: the packet still waits");
	gd.holdpasses = HOLDPASSES; send(ACTION_FINDINPUT);
	r = take(); IS(r, "8,1005", "tries used up: held packet goes, later ones are not held");

	reset(TRUE, NULL, 1);
	send(ACTION_LOCATE_OBJECT); send(ACTION_FINDINPUT); send(ACTION_DIE); send(ACTION_LOCATE_OBJECT);
	r = take(); IS(r, "8,1005,5,8", "ACTION_DIE: the held packets before it, nothing left behind");

	reset(TRUE, &vol, 1);
	send(ACTION_LOCATE_OBJECT);
	r = take(); IS(r, "", "the current volume is to be mounted anew: the packet waits");
	gd.newvolumepending = FALSE;
	r = take(); IS(r, "8", "it is: the packet goes");

	for (int i = 0; i < 10; i++)
	{
		static const struct { LONG type, res; int entries, notifies; } t[] = { { ACTION_READ, -1 }, { ACTION_WRITE, -1 }, { ACTION_SEEK, -1 }, { ACTION_SET_FILE_SIZE, -1 },
			{ ACTION_READ_LINK, -1 }, { ACTION_LOCATE_OBJECT, 0 }, { ACTION_FLUSH, 0 }, { ACTION_FREE_LOCK, -1, 1 }, { ACTION_END, -1, 1 }, { ACTION_REMOVE_NOTIFY, -1, 0, 1 } };
		BOOL given = t[i].entries || t[i].notifies;

		reset(FALSE, NULL, 0);
		send(t[i].type);
		pkts[0].dp_Arg1 = (SIPTR)&vol; pkts[0].dp_Res2 = 99;
		returned = entries = notifies = 0;
		QuitPacket(&msgs[0], NULL, &gd);
		CHECK(pkts[0].dp_Res1 == t[i].res && pkts[0].dp_Res2 == (given ? 0 : ERROR_DEVICE_NOT_MOUNTED) && returned == 1 && entries == t[i].entries && notifies == t[i].notifies,
			  "after ACTION_DIE, packet %d: %d, error %d", (int)t[i].type, (int)pkts[0].dp_Res1, (int)pkts[0].dp_Res2);
	}

	if (fails) { printf("heldpackets_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: packets wait for a volume behind a busy dos list, then go first and in order\n");
	return 0;
}
