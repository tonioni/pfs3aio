/* LIVE @src boot.c @func IxIdleSteps
 *
 * Lifts the real IxIdleSteps, which HandleTimer calls once the activity
 * timeout has passed: reindex steps (IxIdle, a mock here) while no packet
 * waits.
 *  - up to 16 steps in one call, TRUE when the cap leaves more to do;
 *  - FALSE as soon as IxIdle has nothing more to do now;
 *  - no step, but TRUE, while a DOS packet waits at the port, a disk change
 *    is pending (newvolumepending), the pass took a disk change or reset
 *    signal (idlesignals), or one is set now (SetSignal).
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

struct Node { struct Node *ln_Succ, *ln_Pred; };
struct List { struct Node *lh_Head, *lh_Tail, *lh_TailPred; };
struct MsgPort { struct List mp_MsgList; };
typedef struct globaldata {
	struct MsgPort *msgport;
	BOOL newvolumepending;
	ULONG idlesignals, diskchangesignal, resethandlersignal;
} globaldata;

static int steps, left;
static ULONG signals;

static ULONG SetSignal(ULONG set, ULONG mask)
{
	(void)set; (void)mask;
	return signals;
}
static BOOL IxIdle(globaldata *g)
{
	(void)g;
	steps++;
	return --left > 0;
}

#include "gen/IxIdleSteps.c"			/* the REAL function from ../../boot.c */

static struct MsgPort port;
static struct Node msg;
static globaldata gd;

static void reset(int work)
{
	/* an empty Exec list: the tail pointer points back at the head */
	port.mp_MsgList.lh_Head = (struct Node *)&port.mp_MsgList.lh_Tail;
	port.mp_MsgList.lh_Tail = NULL;
	port.mp_MsgList.lh_TailPred = (struct Node *)&port.mp_MsgList.lh_Head;
	memset(&gd, 0, sizeof gd);
	gd.msgport = &port;
	gd.diskchangesignal = 1 << 12;
	gd.resethandlersignal = 1 << 13;
	signals = 0;
	steps = 0;
	left = work;
}

int main(void)
{
	BOOL r;

	reset(3);
	r = IxIdleSteps(&gd);
	CHECK(!r && steps == 3, "three steps of work: %d steps, more %d", steps, r);

	reset(100);
	r = IxIdleSteps(&gd);
	CHECK(r && steps == 16, "more than 16 steps: %d steps, more %d", steps, r);

	reset(100);
	port.mp_MsgList.lh_Head = &msg;
	port.mp_MsgList.lh_TailPred = &msg;
	r = IxIdleSteps(&gd);
	CHECK(r && !steps, "a packet waits: %d steps, more %d", steps, r);

	reset(100);
	gd.newvolumepending = TRUE;
	r = IxIdleSteps(&gd);
	CHECK(r && !steps, "disk change pending: %d steps", steps);

	reset(100);
	gd.idlesignals = gd.resethandlersignal;
	r = IxIdleSteps(&gd);
	CHECK(r && !steps, "reset signal taken by Wait: %d steps", steps);

	reset(100);
	signals = gd.diskchangesignal;
	r = IxIdleSteps(&gd);
	CHECK(r && !steps, "disk change signal set: %d steps", steps);

	reset(100);
	signals = 1 << 20;
	r = IxIdleSteps(&gd);
	CHECK(r && steps == 16, "another signal: steps go on (%d)", steps);

	if (fails) { printf("idle_steps_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: IxIdleSteps steps up to 16 times and not while a packet, disk change or reset waits\n");
	return 0;
}
