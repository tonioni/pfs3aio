
/* $Id: boot.c 13.5 1999/05/14 11:31:34 Michiel Exp Michiel $ */
/* $Log: boot.c $
 * Revision 13.5  1999/05/14  11:31:34  Michiel
 * Long filename support implemented; bugfixes
 *
 * Revision 13.4  1998/09/27  11:26:37  Michiel
 * Beta version string
 *
 * Revision 13.3  1998/05/27  20:16:13  Michiel
 * AFS --> PFS2
 *
 * Revision 13.2  1997/03/03  22:04:04  Michiel
 * Release 16.21
 *
 * Revision 13.1  1996/03/29  16:57:43  Michiel
 * Improved Quit() which deals properly with locked and open files
 *
 * Revision 12.7  1995/11/07  14:51:26  Michiel
 * call to CheckUpdate added
 *
 * Revision 12.6  1995/11/02  16:34:59  Michiel
 * -- version 16.2
 *
 * Revision 12.5  1995/10/04  14:05:09  Michiel
 * using new memorypool functions (from support.c 10.9)
 *
 * Revision 12.4  1995/09/01  11:17:04  Michiel
 * ErrorMsg adaption (see disk.c and volume.c)
 *
 * Revision 12.3  1995/08/21  04:19:40  Michiel
 * added handler part for MODE_SLEEP
 *
 * Revision 12.2  1995/08/17  08:46:34  Michiel
 * adapted to new dostohandlerinterface
 *
 * Revision 12.1  1995/07/27  12:25:15  Michiel
 * Using new startup code (in assroutines)
 * Includes new die function Quit
 *
 * Revision 10.17  1995/07/11  17:29:31  Michiel
 * ErrorMsg () calls use messages.c variables now.
 *
 * Revision 10.16  1995/07/10  04:55:17  Michiel
 * StackSwap V36 didn't work due to compiler problems.
 * Now implemented in assembler (AssRoutines.asm)
 *
 * Revision 10.15  1995/07/07  14:43:08  Michiel
 * LITE stuff and
 * Stackswap for V36
 *
 * Revision 10.14  1995/06/23  17:26:10  Michiel
 * added use of global g->action
 *
 * Revision 10.13  1995/06/23  11:35:46  Michiel
 * multiuser stuff
 *
 * Revision 10.12  1995/06/15  18:56:53  Michiel
 * pooled mem
 *
 * Revision 10.11  1995/06/08  15:20:53  Michiel
 * multiuser changes
 *
 * Revision 10.10  1995/05/20  12:12:12  Michiel
 * Updated messages to reflect Ami-FileLock
 * CUTDOWN version
 * protection update
 *
 * Revision 10.9  1995/03/30  18:56:54  Michiel
 * Handling of notify reply messages added
 *
 * Revision 10.8  1995/02/15  16:43:39  Michiel
 * Release version
 * Using new headers (struct.h & blocks.h)
 *
 * Revision 10.7  1995/01/18  04:29:34  Michiel
 * Bugfixes. Now ready for beta release.
 *
 * Revision 10.6  1994/11/17  15:57:48  Michiel
 * Beta2
 *
 * Revision 10.5  1994/11/15  18:20:08  Michiel
 * Immediately checks exec version now
 *
 * Revision 10.4  1994/11/08  11:14:53  Michiel
 * Applied 9.5.4 fix (timeron/timeout bug)
 *
 * Revision 10.3  1994/10/29  08:49:24  Michiel
 * changed process references to msgport references
 *
 * Revision 10.2  1994/10/27  11:28:24  Michiel
 * *** empty log message ***
 *
 * Revision 10.1  1994/10/24  11:16:28  Michiel
 * first RCS revision
 * */

/* Boot: Het omvattende programma */
//#define DEBUG 1

#include "versionhistory.doc"

/* LEVELS:
** 1 = Boot.c
** 2 = DosToHandlerInterface
** 3 = Everything dirictly called from DTHI loop
** 4 = Higher
*/

#define RES1(p) (p->dp_Res1)
#define RES2(p) (p->dp_Res2)
#define HOLDPASSES 30	/* tries of NewVolume, at most Delay(5) between them: 3 s */
#define __USE_SYSBASE

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/alerts.h>
#include <exec/tasks.h>
#include <exec/execbase.h>
#include <exec/resident.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>
#include <devices/trackdisk.h>
#include <devices/timer.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/utility.h>
#include <proto/intuition.h>
#if MULTIUSER
#include <libraries/multiuser.h>
#include <proto/multiuser.h>
#endif
#ifdef __MORPHOS__
#define muFSRendezVous() \
	LP0(0x6C, BOOL, muFSRendezVous, \
	, MULTIUSER_BASE_NAME, IF_CACHEFLUSHALL, NULL, 0, IF_CACHEFLUSHALL, NULL, 0)
#endif

#ifdef __SASC
#include <dos.h>
#endif
#include <stdio.h>
#include <string.h>
#include "debug.h"

#ifdef DEBUG
BOOL debug=FALSE;
#endif

#include "blocks.h"
#include "struct.h"
#include "directory_protos.h"
#include "volume_protos.h"
#include "init_protos.h"
#include "disk_protos.h"
#include "update_protos.h"
#include "ass_protos.h"
#include "lock_protos.h"
#include "lru_protos.h"

#include "kswrapper.h"

/* protos */
// extern void SAVEDS EntryWithNewStack(void);
void SAVEDS EntryPoint(void);
void NormalCommands(struct DosPacket *, globaldata *);
void HandleSleepMsg (globaldata *g);
void HandleNotifyReplies(globaldata *g);
void RemoveNotify(struct NotifyRequest *nr, struct MinList *extra, globaldata *g);
void ReturnPacket(struct DosPacket *, struct MsgPort *, globaldata *);
static void Quit(globaldata *);

/* vars */
#ifdef BETAVERSION
CONST UBYTE version[] = "$VER: PFS-III " REVISION " BETA (" REVDATE ") "
	"written by Michiel Pelt and copyright (c) 1994-2012 Peltin BV";
#else
#if MULTIUSER
CONST UBYTE version[] = "$VER: " "Professional-File-System-III " REVISION " MULTIUSER-VERSION (" REVDATE ") "
	 "written by Michiel Pelt and copyright (c) 1994-2012 Peltin BV";
#else
CONST UBYTE version[] = "$VER: " "Professional-File-System-III " REVISION " PFS3AIO-VERSION (" REVDATE ") "
	 "written by Michiel Pelt and copyright (c) 1994-2012 Peltin BV";
#endif
#endif

CONST UBYTE shortname[] = "pfs3aio";

#if MULTIUSER
CONST struct muExtOwner NOBODY = {0,0,0};
#endif  


/* proto */
static struct Message *NextPacket(struct MsgPort *, globaldata *);
static void SetTimer(int, globaldata *);
static void HandleTimer(globaldata *);
static BOOL IxIdleSteps(globaldata *);
static void CloseTimer(struct timerequest *, BOOL, globaldata *);

#if MULTIUSER
static BOOL FindInLibraryList (CONST_STRPTR, globaldata *);
#endif

/**********************************************************************/
/*                               DEBUG                                */
/**********************************************************************/
#ifdef DEBUG
static UBYTE debugbuf[120];
#define DebugOn debug += 1
#define DebugOff debug = 0
#define DebugMsg(msg) NormalErrorMsg(msg, NULL)
#define DebugMsgNum(msg, num) sprintf(debugbuf, "%s %ld.", msg, num); \
			if(debug) {NormalErrorMsg(debugbuf, NULL); debug=0;}
#define DebugMsgName(msg, name) sprintf(debugbuf, "%s >%s<.", msg, name); \
			if(debug) {NormalErrorMsg(debugbuf, NULL); debug=0;}
#else
#define DebugOn
#define DebugOff
#define DebugMsg(m)
#define DebugMsgNum(msg,num)
#define DebugMsgName(msg, name)
#endif

/**********************************************************************/
/*                                MAIN                                */
/*                                MAIN                                */
/*                                MAIN                                */
/**********************************************************************/

/* These two also run without globaldata, so they use their own SysBase */
#undef SysBase

void ReturnPacket (struct DosPacket *packet, struct MsgPort *sender, globaldata *g)
{
  struct ExecBase *SysBase = *((struct ExecBase **)4);
  struct MsgPort *rec = packet->dp_Port;

	packet->dp_Link->mn_Node.ln_Name = (UBYTE*)packet;
	packet->dp_Link->mn_Node.ln_Succ = NULL;
	packet->dp_Link->mn_Node.ln_Pred = NULL;
	packet->dp_Port = sender;
	PutMsg (rec, packet->dp_Link);
}

/* Fail the startup packet, DOS would wait forever for a reply */
static void FailStartup (struct MsgPort *msgport, LONG error)
{
  struct ExecBase *SysBase = *((struct ExecBase **)4);
  struct DosPacket *pkt;
  struct DeviceNode *devnode;

	WaitPort (msgport);
	pkt = (struct DosPacket *)GetMsg (msgport)->mn_Node.ln_Name;
	devnode = (struct DeviceNode *)BADDR(pkt->dp_Arg3);
	if (devnode)
		devnode->dn_Task = NULL;
	RES1(pkt) = DOSFALSE;
	RES2(pkt) = error;
	ReturnPacket (pkt, msgport, NULL);
}

void SAVEDS EntryPoint (void)
{
	/* globals */
	struct globaldata *g;
	struct MsgPort *msgport;
	struct DosPacket *pkt;
	struct DosPacket *diepkt = NULL;
	struct DeviceNode *devnode;
	struct FileSysStartupMsg *fssm;
	struct Message *msg;
	UBYTE *mountname;
	ULONG signal, dossig, timesig, notifysig, sleepsig, waitmask;
	BOOL timers;
#undef SysBase
	struct ExecBase *SysBase;

	SysBase =  *((struct ExecBase **)4);

	/* init globaldata */
	g = AllocMem(sizeof(struct globaldata), MEMF_CLEAR);
	msgport = &((struct Process *)FindTask (NULL))->pr_MsgPort;
	if (!g)
	{
		FailStartup (msgport, ERROR_NO_FREE_STORE);
		Alert (AG_NoMemory);
		return;
	}
	g->g_SysBase = SysBase;
	g->largeDiskSafeOS = SysBase->LibNode.lib_Version >= OS_VERSION_SAFE_LARGE_DISK;

	/* open libs */
	IntuitionBase = (APTR)OpenLibrary ("intuition.library", MIN_LIB_VERSION);
	DOSBase = (struct DosLibrary *)OpenLibrary ("dos.library", MIN_LIB_VERSION);
#ifdef KSWRAPPER
	g->v37DOS = DOSBase && DOSBase->dl_lib.lib_Version >= 37;
	g->v37EXEC = SysBase->LibNode.lib_Version >= 37;
	g->v39EXEC = SysBase->LibNode.lib_Version >= 39;
	/* This must not cause indirect DOS call! */
	if (g->v37DOS && g->v37EXEC)
#endif
	UtilityBase = OpenLibrary ("utility.library",0L);

	if (!IntuitionBase ||
#ifndef KSWRAPPER
		!UtilityBase ||
#endif
		!DOSBase)
	{
		if (IntuitionBase)
			NormalErrorMsg (AFS_ERROR_LIBRARY_PROBLEM, NULL, 1);
		FailStartup (msgport, ERROR_INVALID_RESIDENT_LIBRARY);
		goto closelibs;
	}

	//DebugMsg("Requester debug enabled");

	/* get startpacket */
	WaitPort (msgport);
	msg = GetMsg (msgport);
	pkt = (struct DosPacket *)msg->mn_Node.ln_Name;

	/* The startpakket contains:
	 *
	 * ARG1 = BSTR to mount name
	 * ARG2 = Value from dn_Startup
	 * ARG3 = BPTR to DeviceNode
	 */

#ifdef KSWRAPPER
	FixStartupPacket(pkt, g);
#endif

	mountname = (UBYTE *)BADDR(pkt->dp_Arg1);
	fssm = (struct FileSysStartupMsg *)BADDR(pkt->dp_Arg2);
	devnode = (struct DeviceNode *)BADDR(pkt->dp_Arg3);

	/* Enter Process ID, so that following references
	 * to our handler do not generate new processes
	 */
	if (devnode)
		devnode->dn_Task = msgport;

	DB(Trace(1,"boot","g=%lx\n",g));
	if (!Initialize ((DSTR)mountname, fssm, devnode, g))
	{
		NormalErrorMsg (AFS_ERROR_INIT_FAILED, NULL, 1);
		RES1(pkt) = DOSFALSE;
		RES2(pkt) = 0;
		diepkt = pkt;
		goto terminate;
	}

	g->DoCommand = NormalCommands;  //%4.5
	g->inhibitcount = 0;

	/* send startuppacket back */
	RES1(pkt) = DOSTRUE;
	ReturnPacket (pkt, msgport, g);

	dossig = 1 << msgport->mp_SigBit;
	timesig = 1 << g->timeport->mp_SigBit;
	notifysig = 1 << g->notifyport->mp_SigBit;
#if EXTRAPACKETS
	sleepsig = 1 << g->sleepport->mp_SigBit;
	waitmask = sleepsig | dossig | timesig | notifysig | g->diskchangesignal | g->resethandlersignal;
#else
	waitmask = dossig | timesig | notifysig | g->diskchangesignal | g->resethandlersignal;
#endif
	g->timeout = 0;
	// Set to no disk. Mount below can get delayed if dos list is locked.
	g->disktype = ID_NO_DISK_PRESENT;

#if MULTIUSER
	g->muFS_ready = FALSE;
#endif

#define SysBase g->g_SysBase

	g->newvolumepending = TRUE; // initial new volume mount
	NewList((struct List *)&g->heldpackets);

	while (1)
	{
		if (g->newvolumepending) {
			signal = dossig;
		} else {
			g->holdpasses = 0;
			signal = Wait(waitmask);
		}
		/* packets alone are followed by HandleTimer after each one */
		timers = signal != dossig || g->newvolumepending;

		// Handle this here because dos list could be locked which would
		// cause deadlock. Process any pending packet(s) and retry.
		if (((signal & g->diskchangesignal) && g->inhibitcount<=0) || g->newvolumepending)
		{
			//DebugMsg("DISKCHANGE SIGNAL!!");
			DB(Trace(1, "boot", "DiskChange\n"));
			NewVolume(TRUE, g);     /* %10 set to TRUE */
			// list was locked, process pending packet(s) without waiting and try again.
			// Soon at first: programs do not find the volume by its name until then.
			if (g->newvolumepending)
			{
				Delay(g->holdpasses ? 5 : 1);
				if (g->holdpasses < HOLDPASSES)
					g->holdpasses++;
			}
		}
		
#if MULTIUSER
		if (!g->muFS_ready)
		{
			if (FindInLibraryList ((CONST_STRPTR) "multiuser.library", g) &&
				(muBase = (APTR)OpenLibrary ("multiuser.library", 39)))
			{
				muFSRendezVous ();
				g->muFS_ready = TRUE;
			}
		}
#endif

		/* a disk change or reset that Wait took: no reindex steps first */
		g->idlesignals = signal & (g->diskchangesignal | g->resethandlersignal);
		if (timers)
			HandleTimer(g);

		if (signal & dossig)
		{
			while ((msg = NextPacket(msgport, g)))
			{
				g->action = pkt = (struct DosPacket *)msg->mn_Node.ln_Name;

				DB(if(pkt->dp_Type != ACTION_EXAMINE_NEXT && pkt->dp_Type != ACTION_IS_FILESYSTEM))
					DB(Trace(2, "boot", "Pakket %ld\n", pkt->dp_Type));

#if MULTIUSER
				/* get current task owner */
				if (g->muFS_ready)
					g->user = muGetTaskExtOwner (pkt->dp_Port->mp_SigTask);
				else
					g->user = (APTR) &NOBODY;
#endif
				/* handle the packet */
				(g->DoCommand) (pkt, g);    //%4.5

				/* unlock all blocks locked by DoCommand */
				UNLOCKALL();

#if MULTIUSER
				/* free structure previously allocated by muGetTaskOwner */
				if (g->muFS_ready)
					muFreeExtOwner (g->user);
#endif  

				if (g->dieing) {
					CheckUpdate (RTBF_CHECK_TH, g);
					if (pkt->dp_Type == ACTION_DIE)
						diepkt = pkt;
					goto terminate;
				}
	
				/* a packet that waits for a record lock is answered later */
				if (g->action)
					ReturnPacket (pkt, msgport, g);
				if (IsCheckUpdateNeeded(RTBF_CHECK_TH))
					CheckUpdate (RTBF_CHECK_TH, g);
				/* A permanently nonempty DOS queue must not starve timer
				 * replies. Blocks are unlocked and the packet is complete.
				 */
				HandleTimer(g);
			}
		}

		if (signal & notifysig)
			HandleNotifyReplies(g);

#if EXTRAPACKETS
		if (signal & sleepsig)
		{
			HandleSleepMsg (g);
		}
#endif

		if (signal & g->resethandlersignal)
		{
			if (g->inhibitcount == 0)
			{
				/* Update pending changes to disk before letting the system to reboot */
				UpdateDisk(g);
			}

			/* Make sure any disk buffers have been flushed to disk */
			UpdateAndMotorOff(g);

			// Enable write protect
			g->softprotect = 1;
			g->protectkey = ~0;

			/* Mark the reset handler as done (system might reboot right after) */
			HandshakeResetHandler(g);
		}
	}

terminate:

	Quit (g);

	if (devnode)
		devnode->dn_Task = NULL;
	
	if (diepkt)
		ReturnPacket (diepkt, msgport, g);

#if MULTIUSER
	if (muBase)
		CloseLibrary((struct Library *) muBase);
#endif
closelibs:
	if (UtilityBase)
		CloseLibrary(UtilityBase);
	if (DOSBase)
		CloseLibrary((struct Library *) DOSBase);
	if (IntuitionBase)
		CloseLibrary((struct Library *) IntuitionBase);

	FreeMem(g, sizeof(struct globaldata));
}

/* While the volume waits for a dos list another task holds, or is to be
 * mounted anew, at most HOLDPASSES tries, packets for it wait: they would fail
 * for no disk, or go by what was known of the disk before.
 * Packets that task may send while holding the list are answered at once.
 */
static struct Message *NextPacket(struct MsgPort *port, globaldata *g)
{
	struct Message *msg;

	while (g->newvolumepending && g->holdpasses < HOLDPASSES)
	{
		if (!(msg = GetMsg(port)))
			return NULL;
		switch (((struct DosPacket *)msg->mn_Node.ln_Name)->dp_Type)
		{
			case ACTION_DISK_INFO:
			case ACTION_INFO:
			case ACTION_IS_FILESYSTEM:
			case ACTION_INHIBIT:
			case ACTION_FLUSH:
				return msg;
			case ACTION_DIE:
				g->holdpasses = HOLDPASSES;     /* after the held packets */
		}
		AddTail((struct List *)&g->heldpackets, (struct Node *)msg);
	}
	if ((msg = (struct Message *)RemHead((struct List *)&g->heldpackets)))
		return msg;
	return GetMsg(port);
}

static void SetTimer (int micros, globaldata *g)
{
	g->trequest->tr_node.io_Command = TR_ADDREQUEST;
	g->trequest->tr_time.tv_secs     = 0;
	g->trequest->tr_time.tv_micro    = micros;
	SendIO ((struct IORequest *)g->trequest);
	g->timeron = TRUE;
}

static void CloseTimer(struct timerequest *request, BOOL pending, globaldata *g)
{
	(void)g; /* Used by the Exec/KS wrapper macros. */
	if (!request)
		return;
	if (request->tr_node.io_Device)
	{
		/* An opened request need not have been submitted: initialization
		 * can fail while allocating the second timer. Never wait on an
		 * unsent request, or free one whose completion is still queued.
		 */
		if (pending)
		{
			if (!CheckIO((struct IORequest *)request))
				AbortIO((struct IORequest *)request);
			WaitIO((struct IORequest *)request);
		}
		CloseDevice((struct IORequest *)request);
	}
	DeleteIORequest((struct IORequest *)request);
}

/* Reindex steps of directories that lost their index (IxIdle) while no
 * packet waits; TRUE if there is more to do at the next tick
 */
static BOOL IxIdleSteps(globaldata *g)
{
	struct MsgPort *port = g->msgport;
	int steps;

	for (steps = 0; steps < 16; steps++)
	{
		if (port->mp_MsgList.lh_TailPred != (struct Node *)&port->mp_MsgList ||
			g->newvolumepending || g->idlesignals ||
			(SetSignal(0, 0) & (g->diskchangesignal | g->resethandlersignal)))
			return TRUE;
		if (!IxIdle(g))
			return FALSE;
	}
	return TRUE;
}

/* Service both relative timers at packet boundaries. The activity timeout
 * still controls idle writeback and motor-off, but a dirty volume also gets
 * a five-second deadline that no subsequent DOS packet can postpone. Relative
 * UNIT_VBLANK requests are unaffected by changes to the system clock.
 */
static void HandleTimer(globaldata *g)
{
	struct Message *msg;
	struct idlehandle *idle;
	BOOL idle_expired = FALSE, flush_expired = FALSE, updated = FALSE;

	/* Drain replies before rearming either request. Both can complete while
	 * a packet is running, and they share a signal bit and reply port.
	 */
	while ((msg = GetMsg(g->timeport)))
	{
		if (msg == (struct Message *)g->trequest)
		{
			g->timeron = FALSE;
			idle_expired = TRUE;
		}
		else if (msg == (struct Message *)g->flushrequest)
		{
			g->flushtimeron = FALSE;
			flush_expired = TRUE;
		}
#if RECORDLOCKING
		else
			RecordTimeout((struct recordlock *)msg, g);
#endif
	}

	if (g->inhibitcount)
		return;

	if (g->dirty && !g->softprotect &&
		(flush_expired || (idle_expired && !g->timeout)))
	{
		UpdateDisk(g);
		updated = TRUE;
		for (idle = HeadOf(&g->idlelist); idle->next; idle = idle->next)
			Signal(idle->task, 1L << idle->dirtysignal);
	}

	if (idle_expired)
	{
		if (g->timeout)
		{
			g->timeout--;
			SetTimer(700000, g);
		}
		else if (updated || IxIdleSteps(g) || (g->dirty && !g->softprotect))
			SetTimer(200000, g);
		else
		{
			UpdateAndMotorOff(g);
			for (idle = HeadOf(&g->idlelist); idle->next; idle = idle->next)
				Signal(idle->task, 1L << idle->cleansignal);
		}
	}

	/* Preserve failed writes as dirty and retry, but never repeatedly arm a
	 * deadline while soft protected. Unprotecting resumes scheduling here.
	 * A deadline left over after an early commit may flush a later batch
	 * sooner; it can never make that batch wait longer than five seconds.
	 */
	if (g->dirty && !g->softprotect && !g->flushtimeron)
	{
		g->flushrequest->tr_node.io_Command = TR_ADDREQUEST;
		g->flushrequest->tr_time.tv_secs = 5;
		g->flushrequest->tr_time.tv_micro = 0;
		SendIO((struct IORequest *)g->flushrequest);
		g->flushtimeron = TRUE;
	}
	if (!g->timeron && (g->timeout || (g->dirty && !g->softprotect)))
		SetTimer(200000, g);
}

#if MULTIUSER
static BOOL FindInLibraryList (CONST_STRPTR name, globaldata *g)
{
  struct Node *n;
#ifdef __MORPHOS__
	n = FindExecNode(EXECLIST_LIBRARY, name);
#else
	Forbid();
	n = FindName(&SysBase->LibList, (STRPTR)name);
	Permit();
#endif
	return (BOOL)(n != 0);
}
#endif

/* ACTION_DIE */

/* Answer a packet that arrives after ACTION_DIE.
 * Only returning locks, file handles and notify requests can succeed.
 */
static void QuitPacket (struct Message *msg, struct MinList *notifies, globaldata *g)
{
  listentry_t *listentry;

	g->action = (struct DosPacket *)msg->mn_Node.ln_Name;
	g->action->dp_Res1 = DOSTRUE;
	g->action->dp_Res2 = 0;

	switch (g->action->dp_Type)
	{
		case ACTION_FREE_LOCK:
			listentry = ListEntryFromLock (g->action->dp_Arg1);
			if (listentry)
				RemoveListEntry (listentry, g);
			break;

		case ACTION_END:
			listentry = (listentry_t *)g->action->dp_Arg1;
			if (listentry)
				RemoveListEntry (listentry, g);
			break;

		case ACTION_REMOVE_NOTIFY:
			RemoveNotify ((struct NotifyRequest *)g->action->dp_Arg1, notifies, g);
			break;

		case ACTION_READ:		/* 0 is the end of the file */
		case ACTION_WRITE:
		case ACTION_SEEK:
		case ACTION_SET_FILE_SIZE:
		case ACTION_READ_LINK:
			g->action->dp_Res1 = -1;
			g->action->dp_Res2 = ERROR_DEVICE_NOT_MOUNTED;
			break;

		default:
			g->action->dp_Res1 = DOSFALSE;
			g->action->dp_Res2 = ERROR_DEVICE_NOT_MOUNTED;
			break;
	}

	ReturnPacket (g->action, g->msgport, g);
}

static void Quit (globaldata *g)
{
  struct MinList notifies;
  struct notifyobject *no, *next;
  struct volumedata *v;
  struct Message *msg;
  BOOL listbusy;
#if UNSAFEQUIT
	BOOL waited = FALSE;
#endif

	// DebugMsg("ACTION_DIE");
	ENTER("dd_Quit");

#if RECORDLOCKING
	FailRecordWaiters (g);
#endif
	NewList ((struct List *)&notifies);

	if (g->dieing)
		UpdateDisk (g);

	UninstallResetHandler(g);

	/* remove diskchangehandler */
	UninstallDiskChangeHandler(g);

	if (g->dieing)
	{
		/* Clients keep their NotifyRequests, with nr_Handler pointing
		 * at g->msgport, after the volume is gone, and later call
		 * EndNotify(). Take the notify objects of all volumes over, so
		 * they survive the volume removal below and can be matched
		 * against ACTION_REMOVE_NOTIFY until every one has been ended.
		 */
		for (v = HeadOf(&g->volumes); v->next; v = v->next)
		{
			for (no = HeadOf(&v->notifylist); (next = no->next); no = next)
			{
				MinRemove (no);
				MinAddHead (&notifies, no);
			}
		}

		for (;;) {
			if (g->currentvolume) {
				/* 'remove' disk */
				if (!SafeDiskRemoveSequence(g))
					Delay(5);
			}
#if UNSAFEQUIT
			/* wait for wb to return locks */
			if (!waited) {
				Delay(50);
				waited = TRUE;
			}
#endif
			/* check if packets queued. Also while the volume waits for the dos
			 * list what comes back counts: the handler waits for all of it */
			while (g->msgport && (msg = GetMsg(g->msgport)))
				QuitPacket (msg, &notifies, g);
			if (!g->currentvolume)
				break;
		}
	}

	/* check if notify replies queued */
	HandleNotifyReplies (g);

	Forbid ();

	/* remove devicenode */
	if (g->dieing && g->devnode)
		RemDosEntry ((struct DosList *)g->devnode);

	/* cleanup timer device (OK) */
	/* FreeSignal wil even niet..(signalnr!) */
	CloseTimer(g->flushrequest, g->flushtimeron, g);
	CloseTimer(g->trequest, g->timeron, g);
	if (g->timeport)
		DeleteMsgPort(g->timeport);

	/* clean up device */
	if (g->request) {
		/* Normal disk requests are synchronous; this request may never
		 * have been submitted if initialization failed. */
		CloseDevice((struct IORequest *)g->request);
		DeleteIORequest((struct IORequest *)g->request);
	}
	if (g->port)
		DeleteMsgPort(g->port);

#if EXTRAPACKETS
	if (g->sleepport)
		DeleteMsgPort(g->sleepport);
#endif

	FreeVec (g->mountname);
	FreeMemP (g->geom, g);
	FreeDataCache(g);
	DeallocLRU(g);
	if (alloc_data.reservedtobefreed)
		FreeMem (alloc_data.reservedtobefreed, sizeof(*alloc_data.reservedtobefreed) * alloc_data.rtbf_size);

	Permit ();

	if (g->dieing)
	{
		ULONG waitmask = (1 << g->msgport->mp_SigBit) | (1 << g->notifyport->mp_SigBit);

		/* Stay alive until everything that still references this
		 * handler has been returned: the locks and file handles of
		 * every volume still in g->volumes (a removed volume is kept
		 * there while it has locks, or until the dos list is free),
		 * every notify request (nr_Handler) and every notify message
		 * not yet replied (mn_ReplyPort == g->notifyport).
		 */
		for (;;)
		{
			HandleNotifyReplies (g);
			listbusy = !FreeGoneVolumes (NULL, g);
			if (IsMinListEmpty(&g->volumes) && IsMinListEmpty(&notifies) &&
				!g->notifymsgs)
				break;

			if ((msg = GetMsg (g->msgport)))
				QuitPacket (msg, &notifies, g);
			else if (listbusy)
				Delay (5);
			else
				Wait (waitmask);
		}
	}

	if (g->notifyport)
		DeleteMsgPort(g->notifyport);

	if (g->bufferPool)
		LibDeletePool (g->bufferPool);
	if (g->mainPool)
		LibDeletePool (g->mainPool);
}
