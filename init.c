/* $Id: init.c 12.9 1999/09/11 17:05:14 Michiel Exp Michiel $ */
/* $Log: init.c $
 * Revision 12.9  1999/09/11  17:05:14  Michiel
 * bugfix version 18.4
 *
 * Revision 12.8  1999/05/14  11:31:34  Michiel
 * Long filename support implemented; bugfixes
 *
 * Revision 12.7  1999/02/22  16:25:30  Michiel
 * Changes for increasing deldir capacity
 *
 * Revision 12.6  1998/09/27  11:26:37  Michiel
 * Memory allocation mask check removed (issue 00126)
 * ErrorMsg param
 *
 * Revision 12.5  1998/09/03  07:12:14  Michiel
 * versie 17.4
 * bugfixes 118, 121, 123 and superindexblocks and td64 support
 *
 * Revision 12.4  1998/05/27  21:07:28  Mark
 * Added second DMAMask failover to include MEMF_LOCAL
 *
 * Revision 12.3  1997/03/03  22:04:04  Michiel
 * Release 16.21
 *
 * Revision 12.2  1996/03/07  10:05:24  Michiel
 * format fix (wt)
 *
 * Revision 12.1  1995/11/15  15:50:20  Michiel
 * Postponed operation handler 'DoPostponed' added
 *
 * Revision 11.17  1995/11/07  14:59:20  Michiel
 * initialization of new datacache (version 16.2)
 *
 * Revision 11.16  1995/10/04  14:03:53  Michiel
 * using new memorypool functions (from support.c 10.9)
 *
 * Revision 11.15  1995/09/01  11:19:39  Michiel
 * ErrorMsg adaption (see disk.c and volume.c)
 *
 * Revision 11.14  1995/08/21  04:21:36  Michiel
 * Initialise now creates the sleepport for MODE_SLEEP
 *
 * Revision 11.13  1995/07/17  12:22:34  Michiel
 * AFS User adaptions
 *
 * Revision 11.12  1995/07/11  17:29:31  Michiel
 * ErrorMsg () calls use messages.c variables now.
 *
 * Revision 11.11  1995/07/11  09:23:36  Michiel
 * DELDIR stuff
 *
 * Revision 11.10  1995/07/07  14:39:17  Michiel
 * AFSLITE stuff
 *
 * Revision 11.9  1995/06/16  10:01:02  Michiel
 * added pool for buffer memory
 *
 * Revision 11.8  1995/06/15  18:56:09  Michiel
 * pooled mem
 *
 * Revision 11.7  1995/05/20  12:12:12  Michiel
 * Updated messages to reflect Ami-FileLock
 * CUTDOWN version
 * protection update
 *
 * Revision 11.6  1995/03/30  18:57:49  Michiel
 * Initialization of notifyport added
 * Myproc has come back (for diskchangeint)
 *
 * Revision 11.5  1995/02/28  18:34:03  Michiel
 * MODE_HARDDISK, MDOE_SPLITTED_ANODES and MODE_DIR_EXTENSION added
 *
 * Revision 11.4  1995/02/15  16:43:39  Michiel
 * Release version
 * Using new headers (struct.h & blocks.h)
 *
 * Revision 11.3  1995/01/29  07:34:57  Michiel
 * Datacache now is BufMemType
 * Blockshift, directsize init added
 *
 * Revision 11.2  1995/01/15  05:25:29  Michiel
 * now always sets removable to true to
 * accommodate Syquest & Floptical
 *
 * Revision 11.1  1995/01/08  16:21:28  Michiel
 * Compiled (new MODE_BIG version)
 * added InitModules
 *
 * Revision 10.4  1994/11/15  17:52:30  Michiel
 * *** empty log message ***
 *
 * Revision 10.3  1994/10/29  08:54:34  Michiel
 * changed process references to msgport references
 *
 * Revision 10.2  1994/10/27  11:31:46  Michiel
 * *** empty log message ***
 *
 * Revision 10.1  1994/10/24  11:04:22  Michiel
 * first RCS revision
 * */

#define __USE_SYSBASE

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/devices.h>
#include <exec/interrupts.h>
#include <exec/execbase.h>
#include <exec/resident.h>
#include <devices/timer.h>
#include <devices/keyboard.h>
#include <dos/filehandler.h>
#include <resources/filesysres.h>
#include <clib/alib_protos.h>

#include <string.h>
#include "debug.h"

/* own includes */
#include "blocks.h"
#include "struct.h"
#include "versionhistory.doc"
#include "init_protos.h"
#include "volume_protos.h"
#include "anodes_protos.h"
#include "directory_protos.h"
#include "lru_protos.h"
#include "allocation_protos.h"
#include "disk_protos.h"

#include "kswrapper.h"

/* external globals
 */
#if defined(__GNUC__) && !defined(__MORPHOS__) && !defined(__AROS__)
extern ULONG DiskChangeHandler(register struct globaldata *g asm("a1"));
#else
extern void DiskChangeHandler(void);
#endif
#if defined(__SASC)
extern void __asm ResetHandler(void);
#elif defined(__GNUC__) && !defined(__MORPHOS__) && !defined(__AROS__)
extern ULONG ResetHandler(register struct globaldata *g asm("a1"));
#else
extern void ResetHandler(void);
#endif

/* prototypes
 */
static BOOL OpenDiskDevice(struct FileSysStartupMsg * , struct MsgPort ** , struct IOExtTD **, BOOL *, BOOL *, globaldata *);
static BOOL init_device_unit_sema(struct FileSysStartupMsg *, globaldata *);
static BOOL OpenTimerDevice(struct MsgPort ** , struct timerequest ** , ULONG, globaldata * );
static BOOL TestRemovability(globaldata *);
static BOOL InstallDiskChangeHandler(globaldata *);
static void InstallResetHandler(struct globaldata *);
#if VERSION23
static void DoPostponed (struct volumedata *volume, globaldata *g);
#endif

#if !defined(__MORPHOS__) || defined(DISK_BASED_FILESYSTEM)
/* MorphOS ROM build uses other means to add the filesystem.resource entry */
void AddToFSResource(ULONG, BPTR, struct ExecBase*);
#endif

/**********************************************************************/
/*                             INITIALIZE                             */
/*                             INITIALIZE                             */
/*                             INITIALIZE                             */
/**********************************************************************/

#ifdef DEBUGMODE
BOOL Initialize(DSTR mountname, struct FileSysStartupMsg *fssm, struct DeviceNode *devnode, globaldata *g)
{
	return(TRUE);
}
#else
/* Fields read or written beyond de_TableSize are not part of the table.
 * A table holding at least the cylinder range but not every field up to
 * de_DosType is copied to *copy and padded with defaults, so neither
 * garbage is read nor memory past the DOS-owned table written. The copy
 * never holds a DosType. Returns the table to use, or NULL if the
 * partition cannot be located.
 */
static struct DosEnvec *PadDosEnvec(struct DosEnvec *env, struct DosEnvec *copy)
{
	ULONG n = env->de_TableSize;
	ULONG *src = (ULONG *)env, *dst = (ULONG *)copy;
	UWORD i;

	if (n >= DE_DOSTYPE)
		return env;
	if (n < DE_UPPERCYL)
		return NULL;
	for (i = 0; i <= n; i++)
		dst[i] = src[i];
	if (n < DE_NUMBUFFERS)
		copy->de_NumBuffers = 30;
	if (n < DE_MEMBUFTYPE)
		copy->de_BufMemType = MEMF_PUBLIC;
	if (n < DE_MAXTRANSFER)
		copy->de_MaxTransfer = 0x20000;
	if (n < DE_MASK)
	{
		copy->de_Mask = 0xFFFFFFFE;
		copy->de_TableSize = DE_MASK;
	}
	copy->de_DosType = 0;
	return copy;
}

BOOL Initialize(DSTR mountname, struct FileSysStartupMsg *fssm, struct DeviceNode *devnode, globaldata *g)
{
	LONG i;
	struct DosEnvec *env;

	ENTER("Initialize");
	g->ErrorMsg = _NormalErrorMsg;

	/*
	 * Assign memory functions; pooled or not depending
	 * on exec version (V16: always used LibPool functions
	 * Quit() uses them even if the initialization fails.
	 */
	g->allocmemp = AllocPooledVec;
	g->freememp = FreePooledVec;
	g->allocbufmem = AllocPooledBuf;
	g->freebufmem = FreePooledBuf;

	if (!mountname || !*mountname || !fssm || !fssm->fssm_Device || !fssm->fssm_Environ || !devnode)
		return FALSE;

	g->dosenvec = (struct DosEnvec *)BADDR(fssm->fssm_Environ);

	/* A short table is padded with defaults (see PadDosEnvec); the sector
	 * size must be 1..1024 longwords, i.e. 4..4096 bytes (further checked
	 * below). An unset
	 * MaxTransfer would fail every disk request.
	 */
	env = PadDosEnvec(g->dosenvec, &g->envcopy);
	if (!env)
		return FALSE;
	g->dosenvec = env;
	if (g->dosenvec->de_SizeBlock - 1 >= 4096 / 4)
		return FALSE;
	if (!g->dosenvec->de_MaxTransfer)
		g->dosenvec->de_MaxTransfer = 0x20000;

	/* mountname can be something like "pfs:hello". I only need 
	** the "pfs" part. <i> will be the mountnamelen.
	** sizeof(mountname) MUST be >0
	*/

	for (i=1; i<*mountname+1 && mountname[i]!=':'; i++);
	/* now mountname[i]==':' || i==*mountname+1 ==> i=sizeof(mnname) */
	g->mountname    = AllocMemR (i, 0, g);
	g->mountname[0] = i-1; 
	CopyMem(mountname+1, g->mountname+1, i-1);

	/* allocate messageport for notify */
	g->notifyport = CreateMsgPort();

	g->myproc   = (struct Process *)FindTask(NULL);
	g->msgport  = devnode->dn_Task;
	g->devnode  = devnode;
	g->startup  = fssm;
	g->currentvolume = NULL;

	if (!g->notifyport)
		return FALSE;

	if (!(g->mainPool = LibCreatePool (MEMF_CLEAR, 2*1024, 1*1024)))
	{
		ErrorMsg (AFS_ERROR_MEMORY_POOL, NULL, g);
		return FALSE;
	}

	g->bufferPool = LibCreatePool (g->dosenvec->de_BufMemType, 20*1024, 16*1024);
	if (g->bufferPool)
	{
#if 0
Removed because of problems with Phase 5 boards

		/* check if memory allocated is ok (First fail-over) */
		if (((ULONG)LibAllocPooled(g->bufferPool, 8)) & ~g->dosenvec->de_Mask)
		{
			g->dosenvec->de_BufMemType |= MEMF_24BITDMA;
			LibDeletePool (g->bufferPool);
			g->bufferPool = LibCreatePool (g->dosenvec->de_BufMemType, 20*1024, 16*1024);
		}
		/* check if memory allocated is ok (Second fail-over) */
		if (((ULONG)LibAllocPooled(g->bufferPool, 8)) & ~g->dosenvec->de_Mask)
		{
			g->dosenvec->de_BufMemType |= MEMF_LOCAL;
			LibDeletePool (g->bufferPool);
			g->bufferPool = LibCreatePool (g->dosenvec->de_BufMemType, 20*1024, 16*1024);
		}
#endif
	}

	if (!g->bufferPool)
	{
		ErrorMsg (AFS_ERROR_MEMORY_POOL, NULL, g);
		return FALSE;
	}

	CalculateBlockSize(g, 0, 0);

	/* refuse mountlists whose sector size is not a power of two (the
	 * block size itself is normalized by CalculateBlockSize, but it can
	 * not be smaller than the sector size)
	 */
	if (g->blocksize_phys < 512 ||
		(g->blocksize_phys & (g->blocksize_phys - 1)) ||
		(g->blocksize & (g->blocksize - 1)))
	{
		return FALSE;
	}

	if (!(g->geom = AllocMemP (sizeof(struct DriveGeometry), g)))
		return FALSE;

	NewList((struct List *)&g->volumes);    /* %9.1 */
	NewList((struct List *)&g->idlelist);

	if (!OpenDiskDevice(fssm, &g->port, &g->request, &g->trackdisk, &g->scsidevice, g) )
		return FALSE;

	DB(Trace(4,"Init","result = %ld",(ULONG)g->trackdisk));

	if (!init_device_unit_sema(fssm, g))
		return FALSE;

	/* mode now always big */
	g->harddiskmode = TRUE;

	if (!InitDataCache(g)) {
		return FALSE;
	}

	if (!OpenTimerDevice(&g->timeport, &g->trequest, UNIT_VBLANK, g) )
		return FALSE;

	/* Use the same reply port, but a separate relative timer: ordinary disk
	 * activity may extend the motor timeout, never the writeback deadline.
	 */
	g->flushrequest = (struct timerequest *)
		CreateIORequest(g->timeport, sizeof(struct timerequest));
	if (!g->flushrequest)
		return FALSE;
	if (OpenDevice(TIMERNAME, UNIT_VBLANK,
		(struct IORequest *)g->flushrequest, 0))
	{
		DeleteIORequest((struct IORequest *)g->flushrequest);
		g->flushrequest = NULL;
		return FALSE;
	}

#if EXTRAPACKETS
	g->sleepport = CreateMsgPort();
	if (!g->sleepport)
		return FALSE;
#endif

	g->removable = TestRemovability(g);
	if (g->removable && !InstallDiskChangeHandler(g))
		return FALSE;

	InstallResetHandler(g);

#if !defined(__MORPHOS__) || defined(DISK_BASED_FILESYSTEM)
	/* de_DosType is only valid if the table is long enough to hold it */
	if (g->dosenvec->de_TableSize >= DE_DOSTYPE)
		AddToFSResource (g->dosenvec->de_DosType, ((struct DosList *)devnode)->dol_misc.dol_handler.dol_SegList, SysBase);
#endif

	DB(Trace(1,"Initialize","Removable = %ld", (ULONG)g->removable));
	EXIT("initialize");

	return TRUE;
}

/* added from HDVersion7.0B 11-4-94 */
static BOOL TestRemovability(globaldata *g)
{
#ifdef TRACKDISK

  struct DriveGeometry *geom = g->geom;
  struct IOExtTD *request = g->request;
  BOOL result;

	if(g->trackdisk)
	{
		request->iotd_Req.io_Data = g->geom;
		request->iotd_Req.io_Command = TD_GETGEOMETRY;
		request->iotd_Req.io_Length = sizeof(struct DriveGeometry);

		if(DoIO((struct IORequest *)request) == 0)
			result = geom->dg_Flags & DGF_REMOVABLE;
		else
			result = 1;     /* trackdisk assumed to be removable */
	}
	else
	{
	  struct DosEnvec *env = g->dosenvec;

		if(((env->de_Surfaces <= 2) && (env->de_LowCyl == 0)) || (env->de_Interleave & DEF_SUPERFLOPPY))
			result = 1;     /* to accomodate things like the diskspare.device */
		else
			result = 0;     /* disk is assumed to be NOT removable by default */
	}

	return(result);

#else
	return 1;           /* to accomodate SyQuest, Floptical etc */
#endif
}

/* added from HDVersion7.0B 11-4-94 */
static BOOL InstallDiskChangeHandler(struct globaldata *g)
{
  struct IOExtTD *request;
  struct Interrupt *di;
  UBYTE *intname;
  static const UBYTE *const intext = "_interrupt";

	g->diskchangesigbit = AllocSignal(-1);
	if (g->diskchangesigbit == -1)
		return FALSE;
	g->diskchangesignal = 1UL << g->diskchangesigbit;

	intname = AllocMemR (g->mountname[0]+strlen(intext)+1, MEMF_PUBLIC, g);
	CopyMem(g->mountname+1,intname,g->mountname[0]);
	CopyMem((APTR)intext,intname+g->mountname[0],strlen(intext)+1);
	DB(Trace(1,"Installdiskchangehandler","intname: %s\n",intname));

	di = g->diskinterrupt = AllocMemR (sizeof(struct Interrupt), MEMF_PUBLIC|MEMF_CLEAR, g);
	di->is_Node.ln_Type = NT_INTERRUPT;
	di->is_Node.ln_Name = intname;
	di->is_Data = (APTR)g;
	di->is_Code = (void (*)(void))DiskChangeHandler;

	/* make special request structure for inthandler */
	request = g->handlrequest = (struct IOExtTD *)
					AllocMemR (sizeof(struct IOExtTD), MEMF_PUBLIC, g);
	CopyMem(g->request, request, sizeof(*request));

	request->iotd_Req.io_Length  = sizeof(struct Interrupt);
	request->iotd_Req.io_Data    = (APTR)di;
	request->iotd_Req.io_Command = TD_ADDCHANGEINT;
	SendIO((struct IORequest *)request);
	return TRUE;
}

void UninstallDiskChangeHandler(struct globaldata *g)
{
	struct IOExtTD *request = g->handlrequest;

	if (!g->diskinterrupt)
		return;
	request->iotd_Req.io_Length  = sizeof(struct Interrupt);
	request->iotd_Req.io_Data    = (APTR)g->diskinterrupt;
	request->iotd_Req.io_Command = TD_REMCHANGEINT;
	DoIO ((struct IORequest *)request);
	FreeVec (request);
	FreeVec (g->diskinterrupt->is_Node.ln_Name);
	FreeVec (g->diskinterrupt);
	FreeSignal (g->diskchangesigbit);
}

static void InstallResetHandler(struct globaldata *g)
{
	static const char handlername[] = "_resethandler";
	struct Interrupt *ri;
	ri = AllocMemR( sizeof(*ri) + g->mountname[0] + sizeof(handlername), MEMF_PUBLIC, g);
	if (ri)
	{
		LONG sigbit = AllocSignal(-1);
		if (sigbit != -1)
		{
			ri->is_Node.ln_Type = NT_INTERRUPT;
			ri->is_Node.ln_Pri  = -32; /* Lowest possible software interrupt priority, after everything else */
			ri->is_Node.ln_Name = (char *) (ri + 1);
			ri->is_Data = (APTR) g;
			ri->is_Code = (void (*)(void)) ResetHandler;
			CopyMem(g->mountname + 1, ri->is_Node.ln_Name, g->mountname[0]);
			CopyMem((APTR)handlername, ri->is_Node.ln_Name + g->mountname[0], sizeof(handlername));
#if defined(__MORPHOS__) && defined(SYSTEM_PRIVATE)
			AddResetHandler(ri);
			g->resethandlerinterrupt = ri;
			g->resethandlersigbit    = sigbit;
			g->resethandlersignal    = 1L << sigbit;
			ri = 0;
			sigbit = -1;
#else
			{
			struct MsgPort mp;
			struct IOStdReq *ioreq;
			memset(&mp, 0, sizeof(mp));
			mp.mp_Node.ln_Type = NT_MSGPORT;
			mp.mp_Flags = PA_SIGNAL;
			mp.mp_SigBit = sigbit;
			mp.mp_SigTask = FindTask(0);
			NewList(&mp.mp_MsgList);

			ioreq = CreateIORequest(&mp, sizeof(*ioreq));
			if (ioreq)
			{
				if (OpenDevice("keyboard.device", 0, (APTR) ioreq, 0) == 0)
				{
					ioreq->io_Command = KBD_ADDRESETHANDLER;
					ioreq->io_Data    = ri;
					ioreq->io_Length  = sizeof(struct Interrupt);
					if (DoIO((APTR) ioreq) == 0)
					{
						g->resethandlerioreq     = ioreq;
						g->resethandlerinterrupt = ri;
						g->resethandlersigbit    = sigbit;
						g->resethandlersignal    = 1L << sigbit;
						SetSignal(0, g->resethandlersignal);
						ioreq->io_Message.mn_ReplyPort = 0;
						ioreq = 0;
						ri = 0;
						sigbit = -1;
					}
					else
						CloseDevice((APTR) ioreq);
				}
				if (ioreq)
					DeleteIORequest(ioreq);
			}
			}
#endif
			if (sigbit != -1)
				FreeSignal(sigbit);
		}
		FreeVec(ri);
	}
}

#if !(defined(__MORPHOS__) && defined(SYSTEM_PRIVATE))
/* Sends command with the reset interrupt ri to keyboard.device and waits
 * for it on a port that lives only for the call
 */
static void ResetHandlerIO(UWORD command, struct Interrupt *ri, struct globaldata *g)
{
	struct IOStdReq *ioreq = g->resethandlerioreq;
	struct MsgPort mp;

	memset(&mp, 0, sizeof(mp));
	mp.mp_Node.ln_Type = NT_MSGPORT;
	mp.mp_Flags = PA_SIGNAL;
	mp.mp_SigBit = g->resethandlersigbit;
	mp.mp_SigTask = FindTask(0);
	NewList(&mp.mp_MsgList);

	ioreq->io_Message.mn_ReplyPort = &mp;
	ioreq->io_Command = command;
	ioreq->io_Data    = ri;
	ioreq->io_Length  = sizeof(struct Interrupt);
	DoIO((APTR) ioreq);
	ioreq->io_Message.mn_ReplyPort = 0;
}
#endif

void HandshakeResetHandler(struct globaldata *g)
{
	struct Interrupt *ri = g->resethandlerinterrupt;
	if (ri)
	{
#if defined(__MORPHOS__) && defined(SYSTEM_PRIVATE)
		FinishResetHandler(ri);
#else
		ResetHandlerIO(KBD_RESETHANDLERDONE, ri, g);
#endif
	}
}

void UninstallResetHandler(struct globaldata *g)
{
	struct Interrupt *ri = g->resethandlerinterrupt;
	g->resethandlerinterrupt = 0;
	if (ri)
	{
#if defined(__MORPHOS__) && defined(SYSTEM_PRIVATE)
		RemResetHandler(ri);
#else
		ResetHandlerIO(KBD_REMRESETHANDLER, ri, g);
		CloseDevice((APTR) g->resethandlerioreq);
		DeleteIORequest((APTR) g->resethandlerioreq);
#endif
		FreeVec(ri);
		FreeSignal(g->resethandlersigbit);
	}
}

#endif

/* OpenDiskDevice
**
** Used by L2.InitUnit()
** 
** Opens the diskdevice specified by 'startup' and generates the corresponding
** messageport and requeststructure which are returned in 'port' and 'request'
**
** in startup
** out port, request, trackdisk
*/
static BOOL OpenDiskDevice(struct FileSysStartupMsg *startup, struct MsgPort **port,
		struct IOExtTD **request, BOOL *trackdisk, BOOL *scsidevice, globaldata *g)
{
  UBYTE name[256];

	*port = CreateMsgPort();
	if(*port)
	{
		*request = (struct IOExtTD *)CreateIORequest(*port, sizeof(struct IOExtTD));
		if(*request)
		{
			BCPLtoCString(name, sizeof(name), (UBYTE *)BADDR(startup->fssm_Device));
			*trackdisk = (strcmp(name, "trackdisk.device") == 0) || (strcmp(name, "diskspare.device") == 0);
			*scsidevice = strcmp(name, "scsi.device") == 0;
			if(OpenDevice(name, startup->fssm_Unit, (struct IORequest *)*request, startup->fssm_Flags) == 0)
				return TRUE;
			DeleteIORequest(*request);
			*request = 0;
		}
		DeleteMsgPort(*port);
		*port = 0;
	}
	return FALSE;
}

static BOOL init_device_unit_sema(struct FileSysStartupMsg *startup, globaldata *g)
{
	struct {
		struct SignalSemaphore ss;
		char   name[1];
	} *sema;
	sema = AllocVec(sizeof(*sema) + 4 + ((UBYTE *)BADDR(startup->fssm_Device))[0] + 14, MEMF_PUBLIC);
	if (sema)
	{
		strcpy(sema->name, "PFS_");
		BCPLtoCString(&sema->name[4], ((UBYTE *)BADDR(startup->fssm_Device))[0] + 1,
			(UBYTE *)BADDR(startup->fssm_Device));
		strcat(sema->name, "/");
		stcu_d(&sema->name[strlen(sema->name)], startup->fssm_Unit);

		Forbid();
		g->device_unit_lock_sema = FindSemaphore(sema->name);
		if (g->device_unit_lock_sema)
		{
			FreeVec(sema);
		}
		else
		{
			memset(&sema->ss, 0, sizeof(sema->ss));
			InitSemaphore(&sema->ss);
			sema->ss.ss_Link.ln_Name = sema->name;
			sema->ss.ss_Link.ln_Pri  = -128;
			sema->ss.ss_Link.ln_Type = NT_SIGNALSEM;
			// Pre-2.x AddSemaphore() is broken.
			if (g->v37EXEC) {
				AddSemaphore(&sema->ss);
			} else {
				Enqueue(&SysBase->SemaphoreList, &sema->ss.ss_Link);
			}
			g->device_unit_lock_sema = &sema->ss;
		}
		Permit();
		g->device_unit_lock_count = 0;
		return TRUE;
	}
	return FALSE;
}

void lock_device_unit(struct globaldata *g)
{
	if (g->device_unit_lock_count++ == 0)
		ObtainSemaphore(g->device_unit_lock_sema);
}

void unlock_device_unit(struct globaldata *g)
{
	if (g->device_unit_lock_count)
	{
		if (--g->device_unit_lock_count == 0)
			ReleaseSemaphore(g->device_unit_lock_sema);
	}
}


static BOOL OpenTimerDevice(struct MsgPort **port, struct timerequest **request,
	ULONG unit, globaldata *g)
{
	*port = CreateMsgPort();
	if(*port)
	{
		*request = (struct timerequest *)
			CreateIORequest(*port, sizeof(struct timerequest));
		if(*request)
		{
			if(!OpenDevice(TIMERNAME, unit, (struct IORequest *)*request, 0))
				return(TRUE);
			DeleteIORequest((struct IORequest *)*request);
			*request = NULL;
		}
		DeleteMsgPort(*port);
		*port = NULL;
	}
	return(FALSE);
}

/* Reconfigure the filesystem from a rootblock
** GetDriveGeometry already called by GetCurrentRoot, which does
** g->firstblock and g->lastblock.
** rootblockextension must have been loaded
*/
void InitModules (struct volumedata *volume, BOOL formatting, globaldata *g)
{
  rootblock_t *rootblock = volume->rootblk;

	g->rootblock = rootblock;
	g->uip = 0;
	g->harddiskmode = (rootblock->options & MODE_HARDDISK) != 0;
	g->anodesplitmode = (rootblock->options & MODE_SPLITTED_ANODES) != 0;
	g->dirextension = (rootblock->options & MODE_DIR_EXTENSION) != 0;
#if DELDIR
	g->deldirenabled = (rootblock->options & MODE_DELDIR) && 
	g->dirextension && volume->rblkextension && (volume->rblkextension->blk.deldirsize > 0);
#endif
	g->supermode = (rootblock->options & MODE_SUPERINDEX) != 0;
	g->fnsize = (volume->rblkextension) ? (volume->rblkextension->blk.fnsize) : 32;
	if (g->fnsize < 30) g->fnsize = 32;
	else if (g->fnsize >= FNSIZE) g->fnsize = FNSIZE - 1;
	g->largefile = (rootblock->options & MODE_LARGEFILE) && g->dirextension && LARGE_FILE_SIZE;
	g->indexing = (rootblock->options & MODE_INDEXING) != 0;

	InitAnodes (volume, formatting, g);
	if (g->harddiskmode && !andata.anblkbitmap)
		volume->metadata_error = TRUE;
	if (volume->metadata_error)
		return;
	InitAllocation (volume, g);
	if (volume->metadata_error)
		return;

#if VERSION23
	if (!formatting)
		DoPostponed (volume, g);
#endif
}


#if VERSION23
static void DoPostponed (struct volumedata *volume, globaldata *g)
{
  struct crootblockextension *rext;
  struct anodechain *achain;
  struct postponed_op *postponed;
  struct canode anode;

	/* on a write protected medium it is left for a later mount */
	rext = volume->rblkextension;
	if (rext && g->diskstate != ID_WRITE_PROTECTED)
	{
		postponed = &rext->blk.tobedone;

		/* no operation names an unreadable anode or a directory (its block is
		 * reserved): that is damage, dropped instead of refusing the volume */
		if (postponed->operation_id && (!GetAnode (&anode, postponed->argument1, g) ||
			(anode.blocknr >= volume->rootblk->firstreserved &&
			 anode.blocknr <= volume->rootblk->lastreserved)))
			postponed->operation_id = 0;

		switch (postponed->operation_id)
		{
			case PP_FREEBLOCKS_FREE:

				achain = GetAnodeChain (postponed->argument1, g);
				if (!achain)
					goto failed;
				if (!FreeBlocksAC (achain, postponed->argument2, freeanodes, g))
				{
					DetachAnodeChain(achain, g);
					goto failed;
				}
				DetachAnodeChain(achain, g);
				break;

			case PP_FREEBLOCKS_KEEP:

				/* corrupt "blocks done" must not wrap the counters */
				if (postponed->argument3 > alloc_data.clean_blocksfree)
					goto failed;
				achain = GetAnodeChain (postponed->argument1, g);
				if (!achain)
					goto failed;
				alloc_data.clean_blocksfree -= postponed->argument3;
				alloc_data.alloc_available = (alloc_data.alloc_available > postponed->argument3) ?
					alloc_data.alloc_available - postponed->argument3 : 0;
				if (!FreeBlocksAC (achain, postponed->argument2, keepanodes, g))
				{
					DetachAnodeChain(achain, g);
					goto failed;
				}
				DetachAnodeChain(achain, g);
				break;

			case PP_FREEANODECHAIN:

				if (!FreeAnodesInChain (postponed->argument1, g))
					goto failed;
				break;
		}

		postponed->operation_id = 0;
		postponed->argument1 = 0;
		postponed->argument2 = 0;
		postponed->argument3 = 0;
	}
	return;

failed:
	volume->metadata_error = TRUE;
	g->dirty = TRUE;
}
#endif
