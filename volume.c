/* $Id: volume.c 11.34 1999/09/11 17:05:14 Michiel Exp Michiel $ */
/* $Log: volume.c $
 * Revision 11.34  1999/09/11  17:05:14  Michiel
 * bugfix version 18.4
 *
 * Revision 11.33  1999/05/14  11:31:34  Michiel
 * Long filename support implemented; bugfixes
 *
 * Revision 11.32  1999/03/23  05:57:39  Michiel
 * Autoupgrade bug involving MODE_SUPERDELDIR fixed
 *
 * Revision 11.31  1999/03/09  10:32:19  Michiel
 * 00136: 1024 byte sector support
 *
 * Revision 11.30  1999/02/22  16:25:30  Michiel
 * Changes for increasing deldir capacity
 *
 * Revision 11.29  1998/09/27  11:26:37  Michiel
 * Dynamic rootblock allocation in GetCurrentRoot
 * New ErrorMsg function that replaces macro
 *
 * Revision 11.28  1998/05/30  18:40:14  Michiel
 * Title of error requesters was wrong
 *
 * Revision 11.27  1998/05/27  21:00:08  Michiel
 * MODE_DATESTAMP is automatically turned on
 *
 * Revision 11.26  1998/05/22  22:59:58  Michiel
 * Datestamps added
 *
 * Revision 11.25  1997/03/03  22:04:04  Michiel
 * Release 16.21
 *
 * Revision 11.24  1996/03/29  17:00:11  Michiel
 * bugfix: rootblock was freed with FreeVec instead of with FreeBufmem
 *
 * Revision 11.23  1996/01/30  12:50:39  Michiel
 * Diskinsertsequence didn't used old instead of just read rootblock
 * --- working tree overlap ---
 *
 * Revision 11.22  1996/01/03  10:04:35  Michiel
 * simple change
 *
 * Revision 11.21  1995/11/15  16:00:05  Michiel
 * Rootblock extension detection, loading and automatic creation
 *
 * Revision 11.20  1995/11/07  15:07:18  Michiel
 * Adapted to new datacache (16.2)
 * FreeUnusedResources() checks if volume
 *
 * Revision 11.19  1995/09/01  11:18:05  Michiel
 * CheckCurrentVolumeBack added
 * NormalErrorMsg changed. Extra argument that specifies the
 * number of targets added.
 *
 * Revision 11.18  1995/08/21  04:23:11  Michiel
 * Create deldir if it isn't there
 *
 * Revision 11.17  1995/08/04  04:23:01  Michiel
 * use of MODE_SIZEFIELD added
 *
 * Revision 11.16  1995/07/21  06:58:07  Michiel
 * DELDIR adaptions: MakeVolumeData, FreeVolumeResources
 *
 * Revision 11.15  1995/07/11  17:29:31  Michiel
 * ErrorMsg () calls use messages.c variables now.
 *
 * Revision 11.14  1995/07/11  09:23:36  Michiel
 * DELDIR stuff
 *
 * Revision 11.13  1995/07/07  14:38:47  Michiel
 * AFSLITE stuff
 *
 * Revision 11.12  1995/07/07  10:14:12  Michiel
 * changed CheckVolume()
 *
 * Revision 11.11  1995/06/19  09:43:19  Michiel
 * softprotect of on diskchange
 *
 * Revision 11.10  1995/06/16  09:59:37  Michiel
 * using Allec & FreeBufMem
 *
 * Revision 11.9  1995/06/15  18:56:53  Michiel
 * pooled mem
 *
 * Revision 11.8  1995/05/20  12:12:12  Michiel
 * Updated messages to reflect Ami-FileLock
 * CUTDOWN version
 * protection update
 *
 * Revision 11.7  1995/03/30  18:55:39  Michiel
 * Initialization of notifylist added to MakeVolumeData()
 *
 * Revision 11.6  1995/02/15  16:43:39  Michiel
 * Release version
 * Using new headers (struct.h & blocks.h)
 *
 * Revision 11.5  1995/01/29  07:34:57  Michiel
 * Raw res read/write and LOCK update
 *
 * Revision 11.4  1995/01/24  09:54:14  Michiel
 * Cache hashing added
 *
 * Revision 11.3  1995/01/18  04:29:34  Michiel
 * Bugfixes. Now ready for beta release.
 *
 * Revision 11.2  1995/01/15  05:26:44  Michiel
 * fixed FreeVolumeResources bug
 * inhibited trackdisk specific parts
 *
 * Revision 11.1  1995/01/08  16:24:01  Michiel
 * Compiled (new MODE_BIG version)
 *
 * Revision 10.4  1994/11/15  17:52:30  Michiel
 * GURU book update
 *
 * Revision 10.3  1994/10/29  08:55:42  Michiel
 * changed process references to msgport references
 *
 * Revision 10.2  1994/10/27  11:38:17  Michiel
 * Killed old Update() routines, that now reside in new_Update()
 * MakeBlockDirty() now unconditionally sets g->dirty
 *
 * Revision 10.1  1994/10/24  11:16:28  Michiel
 * first RCS revision
 * */

//#define DEBUG 1
//#define DEBUGMODE 1
#define __USE_SYSBASE

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/devices.h>
#include <exec/io.h>
#include <exec/interrupts.h>
#include <devices/input.h>
#include <devices/timer.h>
#include <dos/filehandler.h>
#include <intuition/intuition.h>
#include <proto/intuition.h>
#include <clib/alib_protos.h>

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <ctype.h>

#include "debug.h"

// own includes
#include "blocks.h"
#include "struct.h"
#include "directory_protos.h"
#include "volume_protos.h"
#include "disk_protos.h"
#include "allocation_protos.h"
#include "anodes_protos.h"
#include "update_protos.h"
#include "lru_protos.h"
#include "ass_protos.h"
#include "init_protos.h"
#include "format_protos.h"

#include "kswrapper.h"

static VOID CreateInputEvent(BOOL inserted, globaldata *g);
static BOOL GetCurrentRoot(struct rootblock **rootblock, ULONG *newbs, globaldata *g);
void FreeNotifyObject(struct notifyobject *no, globaldata *g);

/**********************************************************************/
/*                               DEBUG                                */
/**********************************************************************/

#ifdef DEBUG
extern BOOL debug;
static UBYTE debugbuf[120];
#define DebugOn debug++
#define DebugOff debug=(debug?debug-1:0)
#define DebugMsg(msg) if(debug) {NormalErrorMsg(msg, NULL); debug=0;}
#define DebugMsgNum(msg, num) sprintf(debugbuf, "%s 0x%08lx.", msg, num); \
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
/*                             NEWVOLUME                              */
/*                             NEWVOLUME                              */
/*                             NEWVOLUME                              */
/**********************************************************************/

/* NewVolume
**
** I  Update diskchangenumber
**      :nochange->exit (tenzij FORCE = TRUE)
**      
** II New state = volume present?
**      :get id of new disk (read rootblock)
**      New disk = current disk?
**          :exit
**
** III Old state = volume present?
**      :diskremoved-sequence
**
** IV New state = volume present ?
**      :diskinserted-sequence
**-----
** II-III-IV ordering is essential because diskremove-sequence has to be done before
**      diskinsert-sequence and diskremove-sequence can only be executed if newvolume <>
**      currentvolume
**-----
** DiskRemove-sequence
**
** I Clear globaldata->currentvolume (prevent infinite recursive loop)
**
** II Changed blocks in cache ?
**      :request old volume (causes recursive call)
**      :update volume
**      :exit
**
** III Locks/files open on volume? 
**      yes: link locks in doslist
**           clear volume task field
**      no:  remove volume from doslist
**           free all volume resources
**-----
** DiskInsert-sequence
**
** I Search new disk in volumelist
**      found:  take over volume and locklist
**      ~found: make new volumestructure
**              link volume in doslist
**
** II Update globaldata->currentvolume
**----
** use FORCE to force a new volume even if the changecount is equal
*/
static BOOL SameDisk(struct rootblock *, struct rootblock *);
static BOOL SameDiskDL(struct rootblock *, struct DeviceList *);
static BOOL ChangedElsewhere(struct rootblock *, struct volumedata *);
static void TakeOverLocks(struct FileLock *, globaldata *);
static void FindEntriesAgain(globaldata *);
static BOOL DiskInsertSequence(struct rootblock *rootblock, globaldata *g);
static BOOL DiskRemoveSequence(globaldata *g);
static void LoadRBlkExtension(struct volumedata *volume, globaldata *g);
static LONG MountErrorMsg(CONST_STRPTR melding, APTR arg, ULONG notargets, globaldata *g);
void FailQueuedPackets(globaldata *g);

/* switch to logical block size bs and resize the data cache; falls back
 * to oldbs if the new data cache cannot be allocated
 */
BOOL SwitchBlockSize(ULONG bs, ULONG oldbs, globaldata *g)
{
	CalculateBlockSize (g, 0, bs);
	if (InitDataCache (g))
		return TRUE;
	CalculateBlockSize (g, 0, oldbs);
	InitDataCache (g);
	return FALSE;
}

void NewVolume (BOOL FORCE, globaldata *g)
{
  BOOL oldstate, newstate, changed;
  struct rootblock *rootblock;
  ULONG newbs;
  UWORD i;

	/* check if something changed */
	changed = UpdateChangeCount (g);
	if (!FORCE && !changed)
		return;

	ENTER("NewVolume");
	g->newvolumepending = FALSE;
	/* The data cache can hold dirty user data of the old volume that
	 * UpdateDisk of DiskRemoveSequence still has to write: only drop the
	 * clean (possibly stale) slots here.
	 */
	if (g->dc.ref)
		for (i = 0; i < g->dc.size; i++)
			if (!g->dc.ref[i].dirty)
				g->dc.ref[i].blocknr = 0;

	/* newstate <=> there is a PFS disk present */
	oldstate = g->currentvolume ? TRUE : FALSE;
	g->mountretries = 3;	/* for the whole mount: a retry reads the rootblock again */
	newstate = GetCurrentRoot (&rootblock, &newbs, g);

	/* undo error enforced softprotect */
	if ((g->softprotect == 1) && g->protectkey == ~0)
		g->softprotect = g->protectkey = 0;

	/* another disk, none, or ours changed in another machine: remove the
	 * old volume */
	if (oldstate && !(newstate && SameDisk (rootblock, g->currentvolume->rootblk) &&
		!ChangedElsewhere (rootblock, g->currentvolume)) &&
		!DiskRemoveSequence (g))
	{
		/* dos list locked: the old volume stays mounted while another disk
		 * may be in the drive, so no writes until the retry removes it */
		if (!g->softprotect)
		{
			g->softprotect = 1;
			g->protectkey = ~0;
			g->lasterror = NULL;
		}
		g->newvolumepending = TRUE;
	}

	if (newstate)
	{
		/* same disk, or the old volume is still mounted */
		if (g->currentvolume)
		{
			/* changed elsewhere, our changes are dropped by now: mount it anew */
			if (ChangedElsewhere (rootblock, g->currentvolume))
				g->newvolumepending = TRUE;
			FreeBufmem (rootblock, g);  /* @XLVII */
		}
		else
		{
			/* Only now, with the old volume updated and removed, is it
			 * safe to (re)initialize the LRU cache for the new volume's
			 * reserved block size (InitLRU frees all cached blocks when
			 * the size differs) and to switch to its logical block size
			 * (GetCurrentRoot restored the old one).
			 */
			if ((newbs != g->blocksize && !SwitchBlockSize (newbs, g->blocksize, g)) ||
				!InitLRU (g, rootblock->reserved_blksize) ||
				!DiskInsertSequence (rootblock, g))
			{
				/* A failed insertion may already own the root block
				 * and have reattached outstanding locks. Discard its
				 * uncommitted changes and remove it via the normal path. */
				if (g->currentvolume)
				{
					g->currentvolume->metadata_error = TRUE;
					g->dirty = FALSE;
					while (!DiskRemoveSequence(g))
						FailQueuedPackets(g);
				}
				else
					FreeBufmem (rootblock, g);
				g->disktype = ID_NOT_REALLY_DOS;
				CreateInputEvent (TRUE, g);
			}
		}
	}

	UpdateAndMotorOff(g);
	EXIT("NewVolume");
}


/* pre:
**  globaldata->currentvolume not necessarily present
** post:
**  the old currentvolume is updated en als 'removed' currentvolume == 0
** returns FALSE if the dos list was locked: the volume is still mounted
** used by NewVolume and ACTION_INHIBIT
*/
static BOOL DiskRemoveSequence(globaldata *g)
{
  struct volumedata *oldvolume = g->currentvolume;

	ENTER("DiskRemoveSequence");

	/* -I- update disk 
	** will ask for old volume if there are unsaved changes
	** causes recursive NewVolume call. That's why 'currentvolume'
	** has to be cleared first; UpdateDisk won't be called for the
	** same disk again
	*/
	if(oldvolume && g->dirty)
	{
		RequestCurrentVolumeBack(g);
		UpdateDisk(g);
		/* If the update failed even with the volume back, the changes
		 * cannot be saved. Drop them explicitly (UpdateDisk keeps
		 * g->dirty set on failure) so the volume can be removed on the
		 * next change event instead of requesting the volume back
		 * forever. What is open can then have blocks that are not its own
		 * on the disk: the next mount looks (FindEntriesAgain). The cache
		 * still has the changes: a volume that stays, as the dos list is
		 * locked, has to be mounted anew before anything writes them.
		 */
		if (g->dirty)
		{
			oldvolume->rootsum[0] = oldvolume->rootsum[1] = oldvolume->rootsum[2] = 0;
			g->newvolumepending = TRUE;
		}
		g->dirty = FALSE;
		return TRUE;
	}

	if (!AttemptLockDosList(LDF_VOLUMES | LDF_WRITE))
		return FALSE;

	/* disk removed */
	g->currentvolume = NULL;
	g->rootblock = NULL;
	FlushDataCache (g);

	/* -II- link locks in doslist 
	** lockentries: link to doslist...
	** fileentries: link them too...
	*/
	if(!IsMinListEmpty(&oldvolume->fileentries))
	{
		DB(Trace(1, "DiskRemoveSequence", "there are locks\n"));
		oldvolume->devlist->dl_LockList = MKBADDR(&(((listentry_t *)(HeadOf(&oldvolume->fileentries)))->lock));
		oldvolume->devlist->dl_Task = NULL;
		/* the date of the disk again (AddVolumeEntry), it is found by it */
		oldvolume->devlist->dl_VolumeDate.ds_Tick = oldvolume->rootblk->creationtick;
		FreeUnusedResources(oldvolume, g);
	}
	else
	{
		DB(Trace(1, "DiskRemoveSequence", "removing doslist\n"));
		RemDosEntry((struct DosList*)oldvolume->devlist);
		FreeDosEntry((struct DosList*)oldvolume->devlist);
		MinRemove(oldvolume);
		FreeVolumeResources(oldvolume, g);
	}
	UnLockDosList(LDF_VOLUMES | LDF_WRITE);

#ifdef TRACKDISK
	if(g->trackdisk)
	{
		g->request->iotd_Req.io_Command = CMD_CLEAR;
		DoIO((struct IORequest*)g->request);
	}
#endif

	CreateInputEvent(FALSE, g);

#if ACCESS_DETECT
	g->tdmode = ACCESS_UNDETECTED;
#endif

	EXIT("DiskRemoveSequence");
	return TRUE;
}

BOOL SafeDiskRemoveSequence(globaldata *g)
{
	while (g->currentvolume) {    /* inefficient.. */
		if (g->currentvolume->metadata_error)
			g->inhibit_metadata_error = TRUE;
		if (!DiskRemoveSequence(g))
			return FALSE;
		/* The update attempt can itself latch an error before a later
		 * iteration removes and possibly frees the volume.
		 */
		if (g->currentvolume && g->currentvolume->metadata_error)
			g->inhibit_metadata_error = TRUE;
	}
	return TRUE;
}

/* TRUE if the volume entry belongs to another mounted device, as with a disk
 * and its copy: the handler of that device still uses the entry
 * pre: dos list locked
 */
static BOOL EntryInUse(struct DosList *volume, struct DosList *doslist, globaldata *g)
{
	if (volume->dol_Task && volume->dol_Task != g->msgport)
		for (; doslist; doslist = BADDR(doslist->dol_Next))
			if (doslist->dol_Type == DLT_DEVICE && doslist->dol_Task == volume->dol_Task)
				return TRUE;
	return FALSE;
}

/* Puts a volume entry at the front of the dos list. DOS refuses a second
 * volume of the same name and date: the entry then gets another date.
 * pre: dos list locked
 */
static BOOL AddVolumeEntry(struct DeviceList *volume, globaldata *g)
{
  int i;

	for (i = 0; i < 10; i++, volume->dl_VolumeDate.ds_Tick++)
		if (AddDosEntry((struct DosList *)volume))
			return TRUE;
	return FALSE;
}

static BOOL DiskInsertSequence(struct rootblock *rootblock, globaldata *g)
{
  struct DosList *doslist, *known = NULL, *original = NULL;
  struct DosInfo *di;
  struct DeviceList *devlist;
  BOOL found = FALSE, added = FALSE, hadext, changed;
  UBYTE diskname[DNSIZE];       // or should it be a DSTR??
  SIPTR locklist;

	ENTER("DiskInsertSequence");

	/* fresh volume: report update failures anew */
	g->updatefailshown = FALSE;

	/* -I- Search new disk in volumelist */

	BCPLtoCString(diskname, sizeof(diskname), rootblock->diskname);
	/* nothing changed yet: the main loop tries again */
	if (!AttemptLockDosList(LDF_VOLUMES | LDF_WRITE))
	{
		FreeBufmem (rootblock, g);
		g->newvolumepending = TRUE;
		return TRUE;
	}
	di = BADDR(((struct RootNode *)DOSBase->dl_Root)->rn_Info);

	/* known: this disk was mounted before, original: it is a copy of a mounted one */
	for (doslist = BADDR(di->di_DevInfo);doslist;doslist = BADDR(doslist->dol_Next))
	{
		if (doslist->dol_Type == DLT_VOLUME && SameDiskDL(rootblock, (struct DeviceList *)doslist))
		{
			if (EntryInUse(doslist, BADDR(di->di_DevInfo), g))
				original = original ? original : doslist;
			else
				known = known ? known : doslist;
		}
	}
	doslist = known;
	found = known != NULL;

//  while(!found)
//  {
//      doslist = NextDosEntry(doslist, LDF_VOLUMES);
//
//      if(doslist && (doslist = FindDosEntry(doslist, diskname, LDF_VOLUMES)))
//          found = SameDiskDL(rootblock, (struct DeviceList *)doslist);
//      else
//          break;
//  }

	if (found)
	{
		DB(Trace(1, "DiskInsertSequence", "found\n"));

		devlist = (struct DeviceList *)doslist;
		locklist = (SIPTR)BADDR(devlist->dl_LockList);

		/* take over volume
		** use LOCKTOFILEENTRY(lock)->volume to get volumepointer
		*/
		if(locklist)
		{
		  fileentry_t *fe;

			/* get volumepointer @XLXV */
			fe = LOCKTOFILEENTRY(locklist);
			if(fe->le.type.flags.type == ETF_VOLUME)
				g->currentvolume = fe->le.info.volume.volume;
			else
				g->currentvolume = fe->le.volume;

			/* update rootblock */
			FreeBufmem (g->currentvolume->rootblk, g);
			g->rootblock =
			g->currentvolume->rootblk = rootblock;
			g->currentvolume->metadata_error = FALSE;

			/* take over filelocks
			** lockentries: takeover, change taskfield
			** fileentries: don't change taskfield
			*/
			TakeOverLocks((struct FileLock *)locklist, g);
			devlist = (struct DeviceList *)doslist;
			devlist->dl_LockList = 0;
			devlist->dl_Task = g->msgport;
			if (original)
			{
				RemDosEntry(doslist);
				added = AddVolumeEntry(devlist, g);
			}
		}
		else
		{
			RemDosEntry(doslist);   // @@ freeing rootblk etc?
			FreeDosEntry(doslist);
			found = FALSE;      // an empty doslistentry is useless to us
		}
	}

	if(!found)
	{
		DB(Trace(1, "DiskInsertSequence", "not found %s\n", diskname));

		/* make new doslist entry (MOET eerst (zie blz67 schrift) */
		devlist = (struct DeviceList *)MakeDosEntry(diskname, DLT_VOLUME);
		if(devlist)
		{
			/* devlist invullen. Diskname NIET @XLIX */
			devlist->dl_Task        = g->msgport;
			devlist->dl_VolumeDate.ds_Days   = rootblock->creationday;
			devlist->dl_VolumeDate.ds_Minute = rootblock->creationminute;
			devlist->dl_VolumeDate.ds_Tick   = rootblock->creationtick;
			devlist->dl_LockList    = 0; // no locks open yet
			devlist->dl_DiskType    = rootblock->disktype;
			added = AddVolumeEntry(devlist, g);
		}
	}
	if (added && original)
	{
		/* DOS takes the first entry of a name: that stays the disk that was
		 * mounted before its copy */
		RemDosEntry(original);
		AddVolumeEntry((struct DeviceList *)original, g);
	}
	UnLockDosList(LDF_VOLUMES | LDF_WRITE);

	if(!found)
	{
		/* check if things worked out */
		if(!devlist || !added)      // duplicate disks or out of memory
		{
			ErrorMsg (AFS_ERROR_DOSLIST_ADD, NULL, g);
			if(devlist)
				FreeDosEntry((struct DosList *)devlist);
			return FALSE;
		}

		/* Only link a volume after its DosList entry was installed. */
		g->currentvolume = MakeVolumeData(rootblock, g);
		MinAddHead(&g->volumes, g->currentvolume);
		g->currentvolume->devlist = devlist;
	}
	changed = found && ChangedElsewhere (rootblock, g->currentvolume);
	g->currentvolume->rootsum[0] = g->currentvolume->rootsum[1] = g->currentvolume->rootsum[2] = RootSum (rootblock);

	/* no requester while the volume is read in: until it is answered no
	 * packet is, and a window opened in the meantime covers it. ErrorMsg
	 * still protects the volume, one that cannot be used is not a DOS disk */
	g->ErrorMsg = MountErrorMsg;
	hadext = rootblock->extension && (rootblock->options & MODE_EXTENSION);
	LoadRBlkExtension (g->currentvolume, g);

	/* Reconfigure modules to new volume */
	g->currentvolume->metadata_error = FALSE;
	InitModules (g->currentvolume, FALSE, g);
	if (changed && !g->currentvolume->metadata_error)
		FindEntriesAgain (g);
	g->ErrorMsg = _NormalErrorMsg;
	if (g->currentvolume->metadata_error)
		return FALSE;

	/* an extension that cannot be read: a new one in its place would lose
	 * the deldir and the name length with the first write. A torn root: the
	 * first write would go over blocks in use. The volume can be read, names
	 * at any length, nothing is written until it is repaired
	 */
	if (hadext && (!g->currentvolume->rblkextension || IsRootTorn (g)))
	{
		g->fnsize = FNSIZE - 1;
		g->currentvolume->metadata_error = TRUE;
		CreateInputEvent(TRUE, g);
		return TRUE;
	}

	/* create rootblockextension if its not there yet */
	if (!g->currentvolume->rblkextension &&
		g->diskstate != ID_WRITE_PROTECTED)
	{
		MakeRBlkExtension (g);
	}

#if DELDIR
	/* upgrade deldir */
	if (rootblock->deldir &&
		g->diskstate != ID_WRITE_PROTECTED &&
		g->currentvolume->rblkextension)
	{
		struct cdeldirblock *ddblk;
		int i, nr;
		BOOL upgradeok = TRUE;

		/* kill current deldir */
		ddblk = (struct cdeldirblock *)AllocLRURead(g);
		if (!ddblk)
			return FALSE;
		if (RawRead ((UBYTE*)&ddblk->blk, RESCLUSTER, rootblock->deldir, g) != 0 ||
			ddblk->blk.id != DELDIRID)
			upgradeok = FALSE;
		else
		{
			for (i=0; i<DELENTRIES_PER_BLOCK; i++)
			{
				nr = ddblk->blk.entries[i].anodenr;
				if (nr && !FreeAnodesInChain(nr, g))
				{
					upgradeok = FALSE;
					break;
				}
			}
		}
		FreeLRU ((struct cachedblock *)ddblk);
		if (!upgradeok)
			return FALSE;

		/* create new deldir */
		if (SetDeldir(1, g))
			return FALSE;
		ResToBeFreed(rootblock->deldir, g);
		rootblock->deldir = 0;
		rootblock->options |= MODE_SUPERDELDIR;
	}
#endif

	/* a delete that DoPostponed left: the medium can come back writable while
	 * the volume stays, but new files would get blocks the next mount frees */
	if (g->diskstate == ID_WRITE_PROTECTED && g->currentvolume->rblkextension &&
		g->currentvolume->rblkextension->blk.tobedone.operation_id)
		g->currentvolume->metadata_error = TRUE;

	/* update datestamp and enable */
	rootblock->options |= MODE_DATESTAMP; 
	rootblock->datestamp++;
	/* protected, by a read error above, the user or the medium: the date
	 * cannot be written and would only bring requesters */
	if (!g->softprotect && g->diskstate != ID_WRITE_PROTECTED)
		g->dirty = TRUE;

	CreateInputEvent(TRUE, g);

	EXIT("DiskInsertSequence");
	return TRUE;
}

/* check if rootblocks are of the same disk */
static BOOL SameDisk(struct rootblock *disk1, struct rootblock *disk2)
{
  BOOL result;

	result = disk1->creationday    == disk2->creationday &&
			 disk1->creationminute == disk2->creationminute &&
			 disk1->creationtick   == disk2->creationtick &&
			 ddstricmp(disk1->diskname, disk2->diskname);

	return(result);
}

/* Our disk, but written to in another machine meanwhile, or a copy of it from
 * another day: its root is not the last one we know there, nor the one we wrote
 * or tried to write since (WriteRoot)
 */
static BOOL ChangedElsewhere(struct rootblock *disk, struct volumedata *volume)
{
	ULONG sum = RootSum(disk);

	if (sum == volume->rootsum[1])
		volume->rootsum[2] = sum;	/* it is there, whatever the drive said, but the one before can come back */
	return sum != volume->rootsum[0] && sum != volume->rootsum[2];
}

/* checks is devicelist belongs to rootblock */
static BOOL SameDiskDL(struct rootblock *disk1, struct DeviceList *disk2)
{
  BOOL result;

	result = ddstricmp(disk1->diskname, BADDR(disk2->dl_Name)) &&
			 disk1->creationday    == disk2->dl_VolumeDate.ds_Days &&
			 disk1->creationminute == disk2->dl_VolumeDate.ds_Minute &&
			 disk1->creationtick   == disk2->dl_VolumeDate.ds_Tick;

	return(result);
}

/* make and fill in volume structure
 * uses g->geom!
 * returns 0 is fails
 */
struct volumedata *MakeVolumeData (struct rootblock *rootblock, globaldata *g)
{
  struct volumedata *volume;
  struct MinList *list;

	ENTER("MakeVolumeData");

	volume = AllocMemPR (sizeof(struct volumedata), g);

	volume->rootblk = rootblock;
	volume->rootblockchangeflag = FALSE;
	volume->metadata_error = FALSE;
	volume->pendingblocks = FALSE;
	volume->ixgiveupnext = 0;

	/* lijsten initieren */
	for (list = &volume->fileentries; list <= &volume->notifylist; list++)
		NewList((struct List *)list);

	/* andere gegevens invullen */
	volume->numsofterrors   = 0;
	volume->diskstate       = ID_VALIDATED;

	/* these could be put in rootblock @@ see also HD version */
	/* usable blocks, accounting for the alignment of the partition
	 * start to the logical block size (SetPartitionLimits): with an
	 * unaligned partition, dg_TotalSectors >> blocklogshift counts one
	 * block too many, and the allocator would hand out a phantom block
	 * beyond g->lastblock.
	 */
	volume->numblocks       = g->lastblock - g->firstblock + 1;
	volume->bytesperblock   = BLOCKSIZE;
	volume->rescluster      = rootblock->reserved_blksize / volume->bytesperblock;

	/* Calculate minimum fake block size that keeps total block count less than 16M.
	 * Workaround for programs (including WB) that calculate free space using
	 * "in use * 100 / total" formula that overflows if in use is block count is larger
	 * than 16M blocks with 512 block size. Used only in ACTION_INFO.
	 */
	g->infoblockshift = 0;
	if (g->largeDiskSafeOS) {
		UWORD blockshift = 0;
		ULONG bpb = volume->bytesperblock;
		while (bpb > 512) {
			blockshift++;
			bpb >>= 1;
		}
		// Calculate smallest safe fake block size, up to max 32k. (512=0,1024=1,..32768=6)
		while ((volume->numblocks >> blockshift) >= 0x02000000 && g->infoblockshift < 6) {
			g->infoblockshift++;
			blockshift++;	
		}
	}

	EXIT("MakeVolumeData");
	return volume;
}

/* load the rootblock extension (if it is present). A volume that comes back
 * with locks still has the one from before, the disk can have another.
 */
static void LoadRBlkExtension (struct volumedata *volume, globaldata *g)
{
	struct rootblock *rootblock = volume->rootblk;
	struct crootblockextension *rext;

	if (volume->rblkextension)
		FreeBufmem (volume->rblkextension, g);
	volume->rblkextension = NULL;
	volume->extnr = 0;

	if (!rootblock->extension || !(rootblock->options & MODE_EXTENSION))
		return;

	rext = AllocBufmemR (sizeof(struct cachedblock) + rootblock->reserved_blksize, g);
	memset (rext, 0, sizeof(struct cachedblock) + rootblock->reserved_blksize);
	if (RawRead ((UBYTE *)&rext->blk, volume->rescluster, rootblock->extension, g) != 0)
		ErrorMsg (AFS_ERROR_READ_EXTENSION, NULL, g);
	else if (rext->blk.id != EXTENSIONID)
		ErrorMsg (AFS_ERROR_EXTENSION_INVALID, NULL, g);
	else
	{
		rext->volume = volume;
		rext->blocknr = rootblock->extension;
		volume->rblkextension = rext;
		KnowExtension (volume);
		return;
	}
	FreeBufmem (rext, g);
	rootblock->options ^= MODE_EXTENSION;
}

/* fill in my process at the task fields of the locks */
static void TakeOverLocks (struct FileLock *locklist, globaldata *g)
{
	while (locklist)
	{
		locklist->fl_Task = g->msgport;
		locklist = (struct FileLock *)BADDR(locklist->fl_Link);
	}
}

/* The disk was written to elsewhere while these locks and files were open: their
 * entries can be in another place by now, and their blocks another file's. Finds
 * each entry again, by its anode. One that is gone, or has another name (the anode
 * can be a new object's by now), or a file that has other blocks, gives an error
 * from now on: UpdateLE cannot load block ~0
 */
static void FindEntriesAgain (globaldata *g)
{
  listentry_t *le;
  fileentry_t *fe;
  struct anodechainnode *node;
  struct canode anode;
  union objectinfo info;
  SIPTR error;
  BOOL found, protect = g->softprotect != 0;

	/* Where they were is not known any more, nor where a listing was. First for all: a block
	 * that is loaded for one of them would take back all that were in one of its number (UpdateReference)
	 */
	for (le = HeadOf (&g->currentvolume->fileentries); le->next; le = le->next)
	{
		if (le->dirblocknr)
			le->dirblocknr = ~0;
		if (le->type.flags.dir && ((lockentry_t *)le)->nextdirblocknr)
			((lockentry_t *)le)->nextdirblocknr = ~0;
	}

	for (le = HeadOf (&g->currentvolume->fileentries); le->next; le = le->next)
	{
		fe = IsFileEntry (le) ? (fileentry_t *)le : NULL;
		node = fe && fe->anodechain ? &fe->anodechain->head : NULL;
		for (found = TRUE; found && node; node = node->next)
			found = GetAnode (&anode, node->an.nr, g) &&
				!memcmp (&anode, &node->an, sizeof (anode)) &&
				/* a deleted file keeps its anodes when others get its blocks */
				!(IsDelFile (le->info) && BlockTaken (&anode, g));

		/* 0: the volume, .DELDIR or a file in it */
		if (found && le->dirblocknr)
		{
			found = FetchObject (le->diranodenr, le->anodenr, &info, &error, g) &&
				(le->type.flags.dir ? IsRealDir (info) : IsFile (info)) &&
				NameSum (info.file.direntry) == le->namesum;
			if (found)
			{
				le->info = info;
				le->dirblocknr = le->dirblockoffset = 0;
			}
		}
		if (!found)
		{
			/* a new file can have its anode by now, and would get its chain */
			le->anodenr = 0;
			le->dirblocknr = ~0;
			if (fe && fe->anodechain)
			{
				DetachAnodeChain (fe->anodechain, g);
				fe->anodechain = NULL;
			}
		}
		UNLOCKALL ();
	}

	/* what is not found is no error of the volume */
	if (!protect)
		g->softprotect = g->protectkey = 0;
}

/* free all resources (memory) taken by volume accept doslist
** it is assumed all this data can be discarded (not checked here!)
** it is also assumed this volume is no part of any volumelist
*/
void FreeVolumeResources(struct volumedata *volume, globaldata *g)
{
	struct notifyobject *no, *next;

	ENTER("Free volume resources");

	if (volume)
	{
		FreeUnusedResources (volume, g);
		for (no = HeadOf(&volume->notifylist); no && (next = no->next); no = next)
			FreeNotifyObject (no, g);
#if VERSION23
		if (volume->rblkextension)
			FreeBufmem (volume->rblkextension, g);
#endif
#if DELDIR
	//	if (g->deldirenabled)
	//		FreeBufmem (volume->deldir, g);
#endif
		FreeBufmem (volume->rootblk, g);
		FreeMemP (volume, g);
	}

	EXIT("FreeVolumeResources");
}

void FreeUnusedResources(struct volumedata *volume, globaldata *g)
{
  struct MinList *list;
  struct MinNode *node, *next;

	ENTER("FreeUnusedResources");

	/* check if volume passed */
	if (!volume)
		return;

	/* start with anblks!, fileentries are to be kept! */
	for (list = volume->anblks; list<=&volume->bmindexblks; list++)
	{
		node = (struct MinNode *)HeadOf(list);
		while ((next = node->mln_Succ))
		{
			FlushBlock((struct cachedblock *)node, g);
			FreeLRU((struct cachedblock *)node);
			node = next;
		}
	}
}


/* CreateInputEvent
**
** generate a `disk inserted/removed' event, in order to get Workbench to
** rescan the DosList and update the list of volume icons.
**
** function supplied by Nicola Salmoria
*/
static VOID CreateInputEvent(BOOL inserted, globaldata *g)
{
  struct MsgPort *port;

	port = CreateMsgPort();
	if (port)
	{
	  struct IOStdReq *io;

#ifdef __SASC
		io = CreateStdIO(port);
#else
		io = CreateIORequest(port, sizeof(*io));
#endif
		if (io)
		{
			if (!OpenDevice("input.device",0,(struct IORequest *)io,0))
			{
			  struct InputEvent ie;

				memset(&ie,0,sizeof(struct InputEvent));
				ie.ie_Class = inserted ? IECLASS_DISKINSERTED : IECLASS_DISKREMOVED;
				io->io_Command = IND_WRITEEVENT;
				io->io_Data = &ie;
				io->io_Length = sizeof(struct InputEvent);
				DoIO((struct IORequest *)io);

				CloseDevice((struct IORequest *)io);
			}

#ifdef __SASC
			DeleteStdIO(io);
#else
			DeleteIORequest(io);
#endif
		}

		DeleteMsgPort(port);
	}
}


/**********************************************************************/
/*                        OTHER VOLUMEROUTINES                        */
/*                        OTHER VOLUMEROUTINES                        */
/*                        OTHER VOLUMEROUTINES                        */
/**********************************************************************/

/* Update the changecount
** returns TRUE if changecount changed
*/
BOOL UpdateChangeCount(globaldata *g)
{
  struct IOExtTD *request = g->request;
  ULONG changecount;
  BOOL result;

	if(g->removable)
	{
		ENTER("UpdateChangeCount");
		request->iotd_Req.io_Command = TD_CHANGENUM;
		if(DoIO((struct IORequest *)request) == 0)
			changecount = request->iotd_Req.io_Actual;  
		else
			changecount = ~0;

		result = (changecount != g->changecount);
		g->changecount = changecount;
		return(result);
	}
	else
	{
		return 0;   /* no change */
	}
}

/* checks if disk is changed. If so calls NewVolume()
** NB: new volume might be NOVOLUME or NOTAFDSDISK
*/
void UpdateCurrentDisk(globaldata *g)
{
	NewVolume(0, g);
}

/* CheckVolume checks if a volume (ve lock) is (still) present.
** If volume==NULL (no disk present) then FALSE is returned (@XLII).
** result: requested volume present/not present TRUE/FALSE
*/
BOOL CheckVolume(struct volumedata *volume, BOOL write, SIPTR *error, globaldata *g)
{
	if(!volume || !g->currentvolume)
	{
		switch(g->disktype)
		{

			case ID_UNREADABLE_DISK:
			case ID_NOT_REALLY_DOS:
				*error = ERROR_NOT_A_DOS_DISK;
				return(DOSFALSE);

			case ID_NO_DISK_PRESENT:
				if(!volume && !g->currentvolume)
				{
					*error = ERROR_NO_DISK;
					return(DOSFALSE);
				}

			default:
				*error = ERROR_DEVICE_NOT_MOUNTED;
				return(DOSFALSE);
		}
	}
	else if(g->currentvolume == volume)
	{
		switch(g->diskstate)
		{
			case ID_WRITE_PROTECTED:
				if(write)
				{
					*error = ERROR_DISK_WRITE_PROTECTED;
					return(DOSFALSE);
				}

			case ID_VALIDATING:
				if(write)
				{
					*error = ERROR_DISK_NOT_VALIDATED;
					return(DOSFALSE);
				}

			case ID_VALIDATED:
				if(write && g->softprotect)
				{
					*error = ERROR_DISK_WRITE_PROTECTED;
					return(DOSFALSE);
				}

			default:
				return(DOSTRUE);
		}
	}
	else
	{
		*error = ERROR_DEVICE_NOT_MOUNTED;
		return(DOSFALSE);
	}
}


/**********************************************************************/
/*                             REQUESTERS                             */
/*                             REQUESTERS                             */
/*                             REQUESTERS                             */
/**********************************************************************/

/*
 * ErrorMsg wrapper function
 */
LONG ErrorMsg(CONST_STRPTR msg, APTR arg, globaldata *g)
{
	LONG rv;
	char charbuffer[256], *b;

	b = stpcpy(charbuffer, "Device ");
	strncpy(b, &g->mountname[1], g->mountname[0]);
	b += g->mountname[0];
	b = stpcpy(b, ":\n");
	b = stpcpy(b, msg);

	/* the volume is already protected by this error: a scan over damaged
	 * blocks would repeat it once per block */
	if (g->softprotect && g->protectkey == ~0 && g->lasterror == msg)
		rv = 0;
	else
		rv = (g->ErrorMsg)(charbuffer,arg,1,g);
	g->lasterror = msg;
	if (!g->softprotect) {
		g->softprotect = 1;
		g->protectkey = ~0;
	}
	if (g->currentvolume)
		g->currentvolume->numsofterrors++;
	return rv;
} 


/* All possible ErrorMsg routines
**
** Displays easyrequest with error message
** Intuition library has to be opened 
*/
static const CONST_STRPTR gadgets[] =
{
	"OK", "RETRY|CANCEL"
};

LONG _NormalErrorMsg(CONST_STRPTR melding, APTR arg, ULONG notargets, globaldata *g)
{
  struct EasyStruct req;

	/*
	 * Make sure we don't hold the performance semaphore while displaying
	 * a requester. Note that unlock_device_unit is safe to call multiple
	 * times, and even when not holding a lock. Unlock also is safe to call
	 * before init has been called.
	 */
	unlock_device_unit(g);

	req.es_StructSize   = sizeof(req);
	req.es_Flags        = 0;
	req.es_Title        = "PFS-III Error Requester";
	req.es_TextFormat   = (STRPTR)melding;
	req.es_GadgetFormat = (STRPTR)gadgets[notargets-1];
	return EasyRequestArgs(NULL, &req, NULL, arg);
}


/* Don't show up a error requester. Used by GetCurrentRoot */
static LONG NoErrorMsg(CONST_STRPTR melding, APTR arg, ULONG dummy, globaldata *g)
{
	return 0;
}

/* Nobody is asked while a volume mounts: a failed read is tried again a few times */
static LONG MountErrorMsg(CONST_STRPTR melding, APTR arg, ULONG notargets, globaldata *g)
{
	if (notargets != 2 || !g->mountretries)
		return 0;
	g->mountretries--;
	return 1;
}

/***********************************************************************/
/*                              LOWLEVEL                               */
/*                              LOWLEVEL                               */
/*                              LOWLEVEL                               */
/***********************************************************************/

/* Load the rootblock of the volume that is currently in the drive.
 * Returns FLASE if no disk or no PFS disk and TRU if it is a PFS disk.
 * Sets disktype in globaldata->disktype
 * Should NOT change globaldata->currentvolume
 *
 * Allocates space in 'rootblock' which is freed if an error occurs.
 */

#ifdef TRACKDISK
static void UpdateDosEnvec(globaldata *g);
#endif

// if we have original geometry: simply copy it over
static void GetExtBlockGeometry(struct rootblock *rootblock, ULONG rblsize, globaldata *g)
{
	struct rootblockextension *rext;
	ULONG *env = (ULONG *)g->dosenvec;
	ULONG rescluster;

	(void)rblsize;
	if (g->trackdisk || env[DE_LOWCYL] != 0 || !(rootblock->options & MODE_EXTENSION) || !(rootblock->options & MODE_STORED_GEOM))
		return;
	if (rootblock->extension < rootblock->firstreserved || rootblock->extension > rootblock->lastreserved)
		return;

	rescluster = rootblock->reserved_blksize >> BLOCKSHIFT;
	if (!rescluster)
		return;

	rext = AllocBufmemR(rescluster << BLOCKSHIFT, g);
	/* RawRead returns 0 on success. Apply the stored geometry only if the
	 * extension block was actually read and is valid; a failed read must
	 * not touch the DosEnvec (the buffer contents are undefined then).
	 */
	if (RawRead((UBYTE *)rext, rescluster, rootblock->extension, g) == 0 &&
		rext->id == EXTENSIONID && rext->dosenvec[1] != 0) {
		int minlen = env[0] > rext->dosenvec[0] ? rext->dosenvec[0] : env[0];
		if (minlen > 10)
			minlen = 10; // de_SizeBlock to de_HighCyl
		memcpy(&env[1], &rext->dosenvec[1], minlen * sizeof(ULONG));
		GetDriveGeometry(g);
	}
	FreeBufmem(rext, g);
}

static WORD IsRBBlock(UBYTE *rbpt)
{
	struct rootblock *rootblock = (struct rootblock*)rbpt;
	if (rootblock->disktype != ID_PFS_DISK && rootblock->disktype != ID_PFS2_DISK
		&& rootblock->disktype != ID_PFS3_DISK
		)
		return 0;
	if (rootblock->options == 0 || rootblock->reserved_blksize == 0)
		return -1; // boot block
	return 1; // root block
}

/* Bitmap index blocks live in the reserved area; the allocator reads and
 * writes whatever block number the rootblock names. (The reserved area
 * geometry itself is validated by InitAllocation.)
 */
static BOOL CheckBitmapIndex(struct rootblock *rbp)
{
	ULONG n;
	UWORD i;

	if (rbp->options & MODE_SPLITTED_ANODES)
		for (i = 0; i <= MAXBITMAPINDEX; i++)
		{
			n = rbp->idx.large.bitmapindex[i];
			if (n && (n < rbp->firstreserved || n > rbp->lastreserved))
				return FALSE;
		}

	return TRUE;
}

static BOOL ProbeRootBlock(struct rootblock **rootblock, globaldata *g)
{
  BOOL changestate;
  ULONG error;
  struct IOExtTD *request = g->request;
  int rblsize;
  UWORD resblksize;
  struct rootblock *rbp;
  UBYTE *rbpt;

	ENTER("GetCurrentRoot");

	*rootblock = NULL;
	if (g->removable)
	{
		/* init */
		UpdateChangeCount(g);

		/* added %9.5.1
		** ESSENTIAL for diskspare.device
		** if not present problems with interleaving FFS disks
		*/
#ifdef TRACKDISK
		if (g->trackdisk)
		{
			g->request->iotd_Req.io_Command = CMD_CLEAR;
			DoIO((struct IORequest*)g->request);
		}
#endif

		/* Get volumepresentstate */
		request->iotd_Req.io_Command = TD_CHANGESTATE;
		if (DoIO((struct IORequest *)request) == 0)
		{
			/* changestate <=> there is a disk present */
			changestate = !request->iotd_Req.io_Actual;
			if (!changestate)
			{
				if ((g->disktype == ID_NOT_REALLY_DOS) || (g->disktype == ID_UNREADABLE_DISK))
					CreateInputEvent(FALSE, g);
				g->disktype = ID_NO_DISK_PRESENT;
				return DOSFALSE;
			}
		}
	}

	/* get drive geometry table (V4.3) */
	GetDriveGeometry(g);
	
	/* Get diskprotection @XLI */
	request->iotd_Req.io_Command = TD_PROTSTATUS;
	if (DoIO((struct IORequest *)request) == 0)
	{
		if (request->iotd_Req.io_Actual)
			g->diskstate = ID_WRITE_PROTECTED;
		else
			g->diskstate = ID_VALIDATED;
	}
	else
	{
		g->diskstate = ID_VALIDATED;
		DB(Trace(1, "GetCurrentRoot", "TD_PROTSTATUS failed\n"));
	}

	/* check if disk is PFS disk.
	 * A previous probe may have left a smaller block size: start with
	 * the configured one, before BLOCKSIZE sized buffers are allocated.
	 */
	CalculateBlockSize (g, 0, 0);
	*rootblock = AllocBufmemR (BLOCKSIZE * 2, g);
	rbp = *rootblock;
	rbpt = (UBYTE*)rbp;
	g->ErrorMsg = NoErrorMsg;   // prevent readerrormsg

#if ACCESS_DETECT
	/* Detect best access mode, TD32, TD64, NSD or DirectSCSI */
	if (!detectaccessmode((UBYTE*)*rootblock, g))
		goto nrd_error;
#endif

	// check if pre-v20 partition has >512 block size,
	// if detected, set block size to 512. (NewVolume resizes the data
	// cache for it once the previous volume is gone)
	for (UWORD rbcnt = 0; rbcnt < 2; rbcnt++)
	{
		// Read boot block
		error = RawRead(rbpt + BLOCKSIZE, 1, BOOTBLOCK1, g);
		if (error)
		{
			goto end_error;
		}
		// Read root block
		error = RawRead(rbpt, 1, ROOTBLOCK, g);
		if (error)
		{
			goto end_error;
		}
		if (IsRBBlock(rbpt) > 0 && IsRBBlock(rbpt + BLOCKSIZE))
		{
			break;
		}
		// Recheck with 512 byte block size if blocksize >512
		if (rbcnt || g->dosenvec->de_SectorPerBlock <= 1)
		{
			goto nrd_error;
		}
		CalculateBlockSize(g, 1, 0);
	}

	g->ErrorMsg = MountErrorMsg;
	g->disktype = ID_PFS_DISK;

	/* check size and read all rootblock blocks */
	// 17.10: with 1024 byte blocks rblsize can be 1!
	rblsize = rbp->rblkcluster;
	// only harddisk mode (big anodes, bitmap index) is supported
	if (rblsize < 1 || rblsize > 521 || !(rbp->options & MODE_HARDDISK))
	{
		goto nrd_error;
	}

	// original PFS_DISK with PFS2_DISK features -> don't mount
	if (rbp->disktype == ID_PFS_DISK && ((rbp->options & MODE_LARGEFILE) || (rbp->reserved_blksize > 1024)))
	{
		goto nrd_error;
	}
	// indexed directories exist on PFS\3 only, and PFS\3 always has them
	if ((rbp->disktype == ID_PFS3_DISK) != !!(rbp->options & MODE_INDEXING))
	{
		goto nrd_error;
	}
#if !LARGE_FILE_SIZE
	// this build does not read the size bits above 32 (fsizex)
	if (rbp->options & MODE_LARGEFILE)
	{
		goto nrd_error;
	}
#endif

	/* reserved_blksize must be a power of two, at least the logical
	 * block size and at most 4096; anything else breaks the
	 * rescluster arithmetic (rescluster 0 -> division by zero) and
	 * the reserved-block cache
	 */
	if (rbp->reserved_blksize < BLOCKSIZE || rbp->reserved_blksize > 4096 ||
		(rbp->reserved_blksize & (rbp->reserved_blksize - 1)))
	{
		goto nrd_error;
	}

	/* NOTE: InitLRU is deliberately NOT called here. GetCurrentRoot may
	 * run while another volume is still current and dirty (disk swap,
	 * RequestCurrentVolumeBack polling): reinitializing the LRU for a
	 * different reserved block size would free that volume's cached
	 * blocks - including dirty ones - and its update would then write
	 * from freed memory. NewVolume calls InitLRU after the old volume
	 * has been removed.
	 */

	resblksize = rbp->reserved_blksize;
	FreeBufmem(rbpt, g);
	*rootblock = AllocBufmemR (rblsize << BLOCKSHIFT, g);
	rbp = *rootblock;
	rbpt = (UBYTE*)rbp;

	error = RawRead(rbpt, rblsize, ROOTBLOCK, g);
	/* The second read must describe the buffer we actually allocated. */
	if (error || rbp->rblkcluster != rblsize ||
		rbp->reserved_blksize != resblksize)
	{
		goto nrd_error;
	}

	/* The on-disk BSTR must fit inside the fixed diskname field. */
	if (rbp->diskname[0] >= sizeof(rbp->diskname))
		goto nrd_error;

	if ((rbp->options & MODE_EXTENSION) &&
		(rbp->extension < rbp->firstreserved || rbp->extension > rbp->lastreserved))
	{
		goto nrd_error;
	}

	// override env with data from rbext if available and superfloppy mode
	GetExtBlockGeometry(rbp, rblsize, g);

	/* size check */
	if ((rbp->options & MODE_SIZEFIELD) && (g->geom->dg_TotalSectors != rbp->disksize))
	{
		goto nrd_error;
	}

	if (!CheckBitmapIndex(rbp))
	{
		goto nrd_error;
	}

	return DOSTRUE;

nrd_error:
	g->ErrorMsg = _NormalErrorMsg;
	g->disktype = ID_NOT_REALLY_DOS;
	CreateInputEvent(TRUE, g);
	FreeBufmem (rbpt, g);
	*rootblock = NULL;
	return DOSFALSE;

end_error:
	if (error == TDERR_DiskChanged)
	{
		if ((g->disktype == ID_NOT_REALLY_DOS) || (g->disktype == ID_UNREADABLE_DISK))
			CreateInputEvent(FALSE, g);
		g->disktype = ID_NO_DISK_PRESENT;
		FreeBufmem (rbpt, g);
		*rootblock = NULL;
		return DOSFALSE;
	}
	else
	{
		if (g->diskstate != ID_WRITE_PROTECTED)
			g->diskstate = ID_VALIDATING;

		g->disktype = ID_UNREADABLE_DISK;
		CreateInputEvent(TRUE, g);
		FreeBufmem (rbpt, g);
		*rootblock = NULL;
		return DOSFALSE;
	}
}

/* Probe the disk that is in the drive without side effects on the
 * current volume: the probes run with error requesters disabled, and
 * the resulting error-enforced softprotect with its last message, the
 * error handler and the block size (which the probe may have lowered
 * to 512) are restored afterwards. A previous volume may still be dirty
 * and must be flushed with its own geometry. If newbs is given, it
 * receives the block size of the disk that was found (valid if TRUE is
 * returned).
 */
static BOOL GetCurrentRoot(struct rootblock **rootblock, ULONG *newbs, globaldata *g)
{
  BOOL ok;
  ULONG bs = g->blocksize;
  ULONG protectkey = g->protectkey;
  BYTE softprotect = g->softprotect;
  CONST_STRPTR lasterror = g->lasterror;
  LONG (*errormsg)(CONST_STRPTR, APTR, ULONG, struct globaldata *) = g->ErrorMsg;

	ok = ProbeRootBlock(rootblock, g);
	if (newbs)
		*newbs = g->blocksize;
	CalculateBlockSize(g, 0, bs);
	g->softprotect = softprotect;
	g->protectkey = protectkey;
	g->lasterror = lasterror;
	g->ErrorMsg = errormsg;
	return ok;
}

static void SetPartitionLimits(globaldata *g)
{
	ULONG lo, hi, cs, one, mask, maxcyl, first, end;

	/* g->geom is not allocated yet when called from the early
	 * CalculateBlockSize() in Initialize(); the limits are recomputed
	 * via GetDriveGeometry() once the geometry is known.
	 */
	if (!g->geom)
		return;	

	lo = g->dosenvec->de_LowCyl;
	hi = g->dosenvec->de_HighCyl;
	cs = g->geom->dg_CylSectors;
	one = 1UL << g->blocklogshift;
	mask = one - 1;

	/* An invalid partition (no cylinder size, start beyond 2^32
	 * sectors, LowCyl > HighCyl, HighCyl ~0 as left by a geometry
	 * without cylinders, less than one logical block) fails closed:
	 * firstblock > lastblock makes InPartition() reject every access,
	 * instead of wrapping to limits that cover other partitions.
	 */
	g->firstblocknative = g->firstblock = 1;
	g->lastblocknative = g->lastblock = 0;
	maxcyl = cs ? 0xFFFFFFFFUL / cs : 0;
	if (cs && lo <= maxcyl && lo <= hi && hi != 0xFFFFFFFFUL)
	{
		first = lo * cs;
		/* saturate instead of wrapping at 2^32 sectors (2TB with
		 * 512-byte sectors): a wrapped end made lastblock ~0xFFFFFFFF,
		 * which disabled the partition bounds checks entirely (losing
		 * the last partial block by saturating is the safe direction)
		 */
		end = (hi >= maxcyl) ? 0xFFFFFFFFUL : (hi + 1) * cs;
		if (end - first >= one)
		{
			// Align to block size if partition was not already block size aligned.
			// Pre OS3.2 HDToolbox versions only guarantee up to 2 block alignment.
			first = (first + mask) & ~mask;
			end = (end - one) & ~mask;
			if (first <= end)
			{
				g->firstblocknative = first;
				g->lastblocknative = end + mask;
				g->firstblock = first >> g->blocklogshift;
				g->lastblock = end >> g->blocklogshift;
			}
		}
	}

	g->maxtransfermax = 0x7ffffffe;
#if LIMIT_MAXTRANSFER
	if (g->scsidevice)
	{
		struct Library *d;
		Forbid();
		d = (struct Library*)FindName(&SysBase->DeviceList, "scsi.device");
		if (d && d->lib_Version >= 36 && d->lib_Version < OS_VERSION_SAFE_LARGE_DISK) 
		{
			/* A600/A1200/A4000 ROM scsi.device ATA spec max transfer bug workaround */
			g->maxtransfermax = LIMIT_MAXTRANSFER;
		}
		Permit();
	}
#endif
}

void CalculateBlockSize(globaldata *g, ULONG spb, ULONG blocksize)
{
	ULONG t;
	WORD i;
	ULONG bs;

	if (!spb)
	{
		spb = g->dosenvec->de_SectorPerBlock;
		if (!spb)
		{
			spb = 1;
		}
	}
	bs = g->dosenvec->de_SizeBlock << 2;
	/* a zero (or overflowed) sector size from a bad mountlist would
	 * make the shift loop below run forever
	 */
	if (!bs)
		bs = 512;
	if (!blocksize)
	{
		blocksize = bs * spb;
	}
	/* Normalize to a power of two (round down), at least the physical
	 * sector size, at most 4096. A non-power-of-two size (e.g.
	 * DE_SECSPERBLK = 3) would yield mutually inconsistent
	 * blockshift/blocklogshift values: the trackdisk and DirectSCSI
	 * paths would then address different physical sectors for the same
	 * logical block.
	 */
	if (blocksize >= 4096)
		blocksize = 4096;
	else if (blocksize >= 2048)
		blocksize = 2048;
	else if (blocksize >= 1024)
		blocksize = 1024;
	else
		blocksize = 512;
	if (blocksize < bs)
	{
		blocksize = bs;
	}
    g->blocksize_phys = bs;
    g->blocksize = blocksize;
    g->blocklogshift = 0;
    while (bs < g->blocksize)
   	{
    	bs <<= 1;
    	g->blocklogshift++;
    }
    
	t = BLOCKSIZE;
	for (i=-1; t; i++)
	{
		t >>= 1;
	}
	g->blockshift = i;
	g->directsize = 16*1024>>i;

#if ACCESS_DETECT == 0
#define DE(x) g->dosenvec->de_##x
	g->tdmode = ACCESS_STD;
	if ((DE(HighCyl)+1)*DE(BlocksPerTrack)*DE(Surfaces) >= (1UL << (32-BLOCKSHIFT))) {
#if TD64
		g->tdmode = ACCESS_TD64;
#elif NSD
		g->tdmode = ACCESS_NSD;
#elif SCSIDIRECT
		g->tdmode = ACCESS_DS;
#endif
	}
#undef DE
#endif

	SetPartitionLimits(g);
}

/* Get drivegeometry from diskdevice.
** If TD_GETGEOMETRY fails the DOSENVEC values are taken
** Dosenvec is taken into consideration
*/
void GetDriveGeometry(globaldata *g)
{
  IPTR *env = (IPTR *)g->dosenvec;
  struct DriveGeometry *geom = g->geom;
  BOOL forceDS = (env[DE_INTERLEAVE] & DEF_SCSIDIRECT) != 0;
  BOOL SuperFloppy = (env[DE_INTERLEAVE] & DEF_SUPERFLOPPY) != 0;

#ifdef TRACKDISK
	if(g->trackdisk)
	{
		struct IOExtTD *request = g->request;
		request->iotd_Req.io_Data = geom;
		request->iotd_Req.io_Command = TD_GETGEOMETRY;
		request->iotd_Req.io_Length = sizeof(struct DriveGeometry);
		if(!DoIO((struct IORequest *)request)) {
			SuperFloppy = TRUE;
			goto gotgeom;
		}
	}
#endif

	if (forceDS && SuperFloppy) {
		if (get_scsi_geometry(g)) {
			goto gotgeom;
		}
	}

	geom->dg_SectorSize     = env[DE_SIZEBLOCK] << 2;
	geom->dg_Cylinders      = env[DE_UPPERCYL] - env[DE_LOWCYL] + 1;
	geom->dg_CylSectors     = env[DE_NUMHEADS] * env[DE_BLKSPERTRACK];
	/* saturate: a wrapped size would defeat the MAXDISKSIZE check of FDSFormat */
	geom->dg_TotalSectors   = 0xFFFFFFFFUL;
	if (!geom->dg_CylSectors ||
		env[DE_UPPERCYL] - env[DE_LOWCYL] < 0xFFFFFFFFUL / geom->dg_CylSectors)
		geom->dg_TotalSectors = geom->dg_Cylinders * geom->dg_CylSectors;
	geom->dg_Heads          = env[DE_NUMHEADS];
	geom->dg_TrackSectors   = env[DE_BLKSPERTRACK];
	geom->dg_BufMemType     = env[DE_MEMBUFTYPE];
	geom->dg_DeviceType     = DG_UNKNOWN;
	geom->dg_Flags          = 0;

gotgeom:

	if (SuperFloppy)
		UpdateDosEnvec(g);

	SetPartitionLimits(g);

	DB(Trace(1,"GetDriveGeometry","firstblk %lu lastblk %lu\n",g->firstblock,g->lastblock));
}

#ifdef TRACKDISK
/* UpdateDosEnvec
** Adapt dosenvec to the current drivegeometry
** DO NOT call this function if you use partitions (ONLY called by GetDriveGeometry) 
*/
static void UpdateDosEnvec(globaldata *g)
{
  ULONG *env;
  struct DriveGeometry *geom;
  ULONG size;

//  LockDosList(LDF_DEVICES|LDF_READ);
	Forbid();

	geom = g->geom;
	env = (ULONG *)g->dosenvec;
	size = env[DE_TABLESIZE];

	if(size > DE_SIZEBLOCK)
		env[DE_SIZEBLOCK] = geom->dg_SectorSize >> 2;

	if(size > DE_NUMHEADS)
		env[DE_NUMHEADS] = geom->dg_Heads;

	if(size > DE_BLKSPERTRACK)
		env[DE_BLKSPERTRACK] = geom->dg_TrackSectors;

	if(size > DE_LOWCYL)
		env[DE_LOWCYL]  = 0;

	if(size > DE_UPPERCYL)
		env[DE_UPPERCYL] = geom->dg_Cylinders - 1;

//  UnLockDosList(LDF_DEVICES|LDF_READ);
	Permit();
}
#endif


/* Get the currentvolume back in the drive
*/
void RequestCurrentVolumeBack(globaldata *g)
{
  UBYTE volumename[DNSIZE];
  struct volumedata *volume = g->currentvolume;

	ENTER("GetCurrentVolumeBack");

	BCPLtoCString(volumename, sizeof(volumename), volume->rootblk->diskname);

	while(!CheckCurrentVolumeBack(g))
		ErrorReport(ABORT_BUSY, REPORT_VOLUME, (IPTR)MKBADDR(volume->devlist), NULL);
}   

/* Our disk was not found. Is it there, but for blocks of its root? When a write of
 * them fails, a drive may not read them until they are written again. That of another
 * disk can be like that, too: the extension tells whose it is
 */
static BOOL OnlyRootLost (struct volumedata *volume, globaldata *g)
{
  struct rootblock *rbl;
  BOOL ours = FALSE;

	if (!(rbl = AllocBufmem (BLOCKSIZE, g)))
		return FALSE;
	g->dc.quiet = TRUE;
	g->disktype = RawRead ((UBYTE *)rbl, 1, BOOTBLOCK1, g) ? ID_UNREADABLE_DISK : ID_NOT_REALLY_DOS;
	if (g->disktype == ID_NOT_REALLY_DOS && IsRBBlock ((UBYTE *)rbl))
	{
		if (!RawRead ((UBYTE *)rbl, 1, ROOTBLOCK, g))
			ours = !ChangedElsewhere (rbl, volume);
		else if (volume->extnr && !RawRead ((UBYTE *)rbl, 1, volume->extnr, g))
			ours = RootSum (rbl) == volume->extsum;
		else
			g->disktype = ID_UNREADABLE_DISK;
	}
	g->dc.quiet = FALSE;
	FreeBufmem (rbl, g);
	return ours;
}

BOOL CheckCurrentVolumeBack (globaldata *g)
{
  BOOL ready, pending = g->newvolumepending;
  struct rootblock *rootblock;
  struct volumedata *volume = g->currentvolume;
  struct DriveGeometry geom = *g->geom;
  ULONG *env = (ULONG *)g->dosenvec + 1, envgeom[10], diskstate = g->diskstate, changecount = g->changecount;
  UBYTE tdmode = g->tdmode;

	/* one that is being formatted is in no dos list yet and has no root to look for:
	 * it is there as long as no disk was taken out or put in */
	if (volume && !volume->devlist && !UpdateChangeCount(g))
		return TRUE;
	memcpy (envgeom, env, sizeof(envgeom));
	g->newvolumepending = FALSE;	/* else nothing is read (RawReadWrite_TD) */
	/* without a current volume (first mount) any readable disk will do */
	ready = GetCurrentRoot(&rootblock, NULL, g) && (!volume || SameDisk(volume->rootblk, rootblock) ||
		!ChangedElsewhere(rootblock, volume));		/* a new name is not on the disk yet (RenameDisk) */
	/* our volume stays mounted: with the state of a disk that cannot be read, or of
	 * another one, it would refuse every write from now on (CheckVolume), with the
	 * geometry and access mode of that one it would read and write another place,
	 * with its change count nobody would see that it is there (UpdateCurrentDisk)
	 */
	if (!ready && volume)
	{
		g->changecount = changecount;
		memcpy (env, envgeom, sizeof(envgeom));
		*g->geom = geom;
		SetPartitionLimits (g);
		g->tdmode = tdmode;
		ready = !rootblock && OnlyRootLost (volume, g);	/* one whose root was read is another disk */
		if (!ready)
			g->diskstate = diskstate;
		else if (g->diskstate == ID_VALIDATING)	/* that is only the lost root */
			g->diskstate = ID_VALIDATED;
	}
	/* our changes would go over what the other machine wrote, also those on
	 * their way to the disk (a write that is tried again). The main
	 * loop mounts it anew: until then nothing we know of it counts
	 */
	if (rootblock && ready && volume && ChangedElsewhere (rootblock, volume))
	{
		g->newvolumepending = TRUE;
		volume->metadata_error = TRUE;
		if (!g->softprotect)	/* a lock of the user stays */
		{
			g->softprotect = 1;
			g->protectkey = ~0;
			g->lasterror = NULL;
		}
	}
	/* another disk: the main loop mounts it. Without one that can be read nothing changes */
	else if (!volume || (!ready && g->disktype == ID_UNREADABLE_DISK))
		g->newvolumepending = pending;
	else
		g->newvolumepending = !ready;
	if (rootblock)
		FreeBufmem (rootblock, g);
	return ready;
}
