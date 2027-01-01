/* $Id: lock.c 11.4 1999/02/22 16:33:43 Michiel Exp Michiel $ */
/* $Log: lock.c $
 * Revision 11.4  1999/02/22  16:33:43  Michiel
 * Changes for increasing deldir capacity
 *
 * Revision 11.3  1995/12/21  12:05:55  Michiel
 * bugfix: anodechain wasn't freed after closing file
 *
 * Revision 11.2  1995/12/07  15:25:38  Michiel
 * rollover support and bugfixes
 *
 * Revision 11.1  1995/10/03  11:19:27  Michiel
 * merged develop: anodechain
 *
 * Revision 10.15  1995/08/04  11:51:19  Michiel
 * Some memory-allocation fail conditions tests added
 *
 * Revision 10.14  1995/07/21  06:54:46  Michiel
 * MakeListEntry() adapted for DELDIR
 *
 * Revision 10.13  1995/07/18  06:56:13  Michiel
 * changed multiuser access functions
 *
 * Revision 10.12  1995/06/15  18:56:53  Michiel
 * pooled mem
 *
 * Revision 10.11  1995/06/07  19:17:19  Michiel
 * added multiuser routines
 *
 * Revision 10.10  1995/06/04  06:04:31  Michiel
 * minor
 *
 * Revision 10.9  1995/03/24  16:31:07  Michiel
 * MakeListEntry adapted for soflinks & bugfixed
 *
 * Revision 10.8  1995/02/28  18:26:58  Michiel
 * MakeListEntry resolves links now
 *
 * Revision 10.7  1995/02/15  16:43:39  Michiel
 * Release version
 * Using new headers (struct.h & blocks.h)
 *
 * Revision 10.6  1995/01/18  04:29:34  Michiel
 * Bugfixes. Now ready for beta release.
 *
 * Revision 10.5  1994/11/15  17:52:30  Michiel
 * GURU book update
 *
 * Revision 10.4  1994/10/29  08:55:03  Michiel
 * changed process references to msgport references
 *
 * Revision 10.3  1994/10/28  06:06:40  Michiel
 * use new listentry field 'anodenr'
 * this was essential for AccessConflict()
 *
 * Revision 10.1  1994/10/24  11:16:28  Michiel
 * first RCS revision
 * */

//#define DEBUG 1
#define __USE_SYSBASE

#include "debug.h"

#if RECORDLOCKING
#include <devices/timer.h>
#include <dos/record.h>
#endif

// own includes
#include "blocks.h"
#include "struct.h"
#include "lock_protos.h"
#include "directory_protos.h"
#include "volume_protos.h"
#include "anodes_protos.h"
#include "disk_protos.h"

#if RECORDLOCKING
/* from boot.c */
void ReturnPacket(struct DosPacket *, struct MsgPort *, globaldata *g);

static void FreeFileRecords(listentry_t *file, globaldata *g);
#endif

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
/*                          MAKE/REMOVE/FREE                          */
/*                          MAKE/REMOVE/FREE                          */
/*                          MAKE/REMOVE/FREE                          */
/**********************************************************************/

/* MakeListEntry
**
** Allocated filentry structure and fill it with data from objectinfo and
** listtype. The result should be freed with FreeListEntry.
**
** input : - info: objectinfo of object 
**		 - type: desired type (readlock, writelock, readfe, writefe)
**
** result: the fileentry, or NULL if failure
*/
struct listentry *MakeListEntry (union objectinfo *info, listtype type, SIPTR *error, globaldata *g)
{
  listentry_t *listentry;
  union objectinfo newinfo;
  ULONG size;
  struct extrafields extrafields;
#if DELDIR
  struct deldirentry *dde = 0;
#endif

	ENTER("MakeListEntry");

	// alloceren fileentry
	switch (type.flags.type)
	{
		case ETF_FILEENTRY:	size = sizeof(fileentry_t); break;
		case ETF_VOLUME:
		case ETF_LOCK:		size = sizeof(lockentry_t); break;
		default:			listentry = NULL; return listentry;
	}

	DB(Trace(1,"MakeListEntry","size = %lx\n",size));

#if DELDIR
	if (IsDelDir(*info) || IsVolume(*info) || IsDir(*info))
#else
	if (IsVolume(*info) || IsDir(*info))
#endif
		type.flags.dir = 1;

	/* softlinks cannot directly be opened */
#if DELDIR
	if (info->deldir.special > SPECIAL_DELFILE && info->file.direntry->type == ST_SOFTLINK)
#else	
	if (!IsVolume(*info) && info->file.direntry->type == ST_SOFTLINK)
#endif
	{
		*error = ERROR_IS_SOFT_LINK;
		return NULL;
	}

	if (!(listentry = AllocMemP (size, g)))
	{
		*error = ERROR_NO_FREE_STORE;
		return NULL;
	}

	/* go after link and fetch the fileinfo of the real object
	 * (stored in 'newinfo'
	 */
#if DELDIR
	if (info->deldir.special > SPECIAL_DELFILE && (
#else
	if (!IsVolume(*info) && (
#endif
		(info->file.direntry->type == ST_LINKFILE) ||
		(info->file.direntry->type == ST_LINKDIR)))
	{
		struct canode linknode;

		/* The clustersize of the linknode (direntry.anode) 
		 * actually is the anodenr of the directory the linked to
		 * object is in. The object can be found by searching for
		 * 'anode == objectid'. This objectid can be found in
		 * the extrafields
		 */
		GetExtraFields(info->file.direntry, &extrafields);
		if (!GetAnode(&linknode, info->file.direntry->anode, g))
		{
			*error = PFS_ERROR_INCONSISTENT;
			FreeMemP(listentry, g);
			return NULL;
		}
		if (!FetchObject(linknode.clustersize, extrafields.link, &newinfo, error, g))
		{
			FreeMemP(listentry, g);
			return NULL;
		}
	}
	else
	{
		newinfo = *info;
	}

	// general
	listentry->type = type;
#if DELDIR
	switch (newinfo.delfile.special)
	{
		case 0:
			listentry->anodenr = ANODE_ROOTDIR; break;

		case SPECIAL_DELDIR:
			listentry->anodenr = 0; break;

		case SPECIAL_DELFILE:
			dde = GetDeldirEntryQuick(newinfo.delfile.slotnr, g);
			if (!dde)
			{
				FreeMemP(listentry, g);
				*error = PFS_ERROR_INCONSISTENT;
				return NULL;
			}
			listentry->anodenr = dde->anodenr;
			break;

		default:
			listentry->anodenr = newinfo.file.direntry->anode; break;
	}
#else
	listentry->anodenr = (newinfo.file.direntry) ? (newinfo.file.direntry->anode) : ANODE_ROOTDIR;
#endif

	listentry->info = newinfo;
	listentry->lock.fl_Access = (type.flags.access & 2) ? EXCLUSIVE_LOCK : SHARED_LOCK;
	listentry->lock.fl_Task   = g->msgport;
	listentry->lock.fl_Volume = MKBADDR(g->currentvolume->devlist);
	listentry->volume = g->currentvolume;

	// type specific
	switch (type.flags.type)
	{
		case ETF_VOLUME:
			listentry->lock.fl_Key    = 0; 
			// listentry->lock.fl_Volume = MKBADDR(newinfo.volume.volume->devlist);
			// listentry->volume		  = newinfo.volume.volume;
			break;

		case ETF_LOCK:
			/* every dirlock MUST have a different fl_Key (DOPUS!) */
			listentry->lock.fl_Key = listentry->anodenr;
			// listentry->lock.fl_Volume = MKBADDR(newinfo.file.dirblock->volume->devlist);
			// listentry->volume = newinfo.file.dirblock->volume;
			break;

		case ETF_FILEENTRY:
#define fe ((fileentry_t *)listentry)
			listentry->lock.fl_Key = listentry->anodenr;
			// listentry->lock.fl_Volume = MKBADDR(MKBADDR(newinfo.file.dirblock->volume->devlist);
			// listentry->volume = newinfo.file.dirblock->volume;
			fe->anodechain = GetAnodeChain (listentry->anodenr, g);
			if (!fe->anodechain) {
				*error = ERROR_NO_FREE_STORE;
				FreeMemP(listentry, g);
				return NULL;
			}
			fe->currnode = &fe->anodechain->head;

#if ROLLOVER
			/* Rollover file: set offset to rollfileoffset */
			/* check for rollover files */
			if (IsRollover(newinfo))
			{
				if (SeekInObject(fe, 0, OFFSET_BEGINNING, error, g) == -1)
				{
					DetachAnodeChain(fe->anodechain, g);
					FreeMemP(listentry, g);
					return NULL;
				}
			}
#endif /* ROLLOVER */
#undef fe
			break;

		default:
			listentry = NULL;
			return listentry;
	}

	return listentry;
}


/* AddListEntry
**
** Checks if the listentry causes access conflicts
** Adds the entry to the locklist 
*/
BOOL _AddListEntry (listentry_t *entry, globaldata *g)
{
  struct volumedata *volume;

	DB(Trace(1,"AddListEntry","fe = %lx\n", entry->volume->fileentries.mlh_Head));

	if (entry==NULL)
		return DOSFALSE;

	if (AccessConflict(entry))
	{
		DB(Trace(1,"AddListEntry","found accessconflict!"));
		return DOSFALSE;
	}

	volume = entry->volume;

	/* add to head of list; als link locks using BPTRs */
	if (!IsMinListEmpty(&volume->fileentries))
		entry->lock.fl_Link = MKBADDR(&(((listentry_t *)HeadOf(&volume->fileentries))->lock));
	else
		entry->lock.fl_Link = 0;

	MinAddHead (&volume->fileentries, entry);

	return DOSTRUE; 
}

/* RemoveListEntry
**
** removes 'entry' from the list and frees entry with FreeFileEntry 
**
** also think about empty lists: kill volume if empty and not present
** also	makes lock-links
*/
void RemoveListEntry (listentry_t *entry, globaldata *g)
{
  struct volumedata *volume;
  struct MinList *previous;

	/* get volume */
	volume = entry->volume;

	/* update FileLock link */
	previous = (struct MinList *)entry->prev;
	if (!IsHead(entry))
	{
		if (!IsTail(entry))
				((listentry_t *)previous)->lock.fl_Link = 
					MKBADDR(&(((listentry_t *)entry)->next->lock));
		else
			((listentry_t *)previous)->lock.fl_Link = 0;
	}

	/* remove from list, last: a node that was removed need not have its neighbours any more */
	MinRemove (entry);
	entry->lock.fl_Task = NULL;
#if RECORDLOCKING
	if (g->records)
		FreeFileRecords (entry, g);
#endif
	FreeListEntry (entry, g);

	if (g->currentvolume != volume)
	{
		/* check if last lock; yes:kill (only if not current disk)
		*/
		if (IsMinListEmpty (&volume->fileentries))
		{
			DB(Trace(1,"RemoveListEntry", "killing volumedata\n"));

			/* dos list locked: a task holding it may stand on the entry. Take
			 * it out now (writers hold the list in Forbid), free it later */
			if (!FreeGoneVolumes (volume, g))
			{
				Forbid ();
				RemDosEntry ((struct DosList *)volume->devlist);
				Permit ();
			}
		}
		/* update doslist->dl_LockList if necessary
		*/
		else if (previous == (struct MinList *)&volume->fileentries)
		{
//			LockDosList (LDF_VOLUMES|LDF_READ);
			Forbid ();
			volume->devlist->dl_LockList = MKBADDR(&(((fileentry_t *)HeadOf(&volume->fileentries))->le.lock));
//			UnLockDosList (LDF_VOLUMES|LDF_READ);
			Permit ();
		}
	}
}

/* FreeGoneVolumes
**
** takes 'volume' (if not NULL) out of the dos list and frees every volume
** that is gone and has no locks left, with the dos list locked: then no
** task can still stand on their entries
** returns FALSE if the dos list was locked: nothing done
*/
BOOL FreeGoneVolumes (struct volumedata *volume, globaldata *g)
{
  struct volumedata *next;

	if (!AttemptLockDosList (LDF_VOLUMES|LDF_WRITE))
		return FALSE;

	if (volume)
		RemDosEntry ((struct DosList *)volume->devlist);
	for (volume = HeadOf (&g->volumes); (next = volume->next); volume = next)
	{
		if (volume != g->currentvolume && IsMinListEmpty (&volume->fileentries))
		{
			FreeDosEntry ((struct DosList *)volume->devlist);
			MinRemove (volume);
			FreeVolumeResources (volume, g);
		}
	}

	UnLockDosList (LDF_VOLUMES|LDF_WRITE);
	return TRUE;
}

void FreeListEntry(listentry_t *entry, globaldata *g)
{
#define fe ((fileentry_t *)entry)
	if (IsFileEntry(entry) && fe->anodechain)
		DetachAnodeChain(fe->anodechain, g);
	FreeMemP(entry, g);
#undef fe
}

/**********************************************************************/
/*                               CHANGE                               */
/*                               CHANGE                               */
/*                               CHANGE                               */
/**********************************************************************/

BOOL _ChangeAccessMode(listentry_t *file, LONG mode, SIPTR *error, globaldata *g)
{
  UWORD oldmode, newmode;

	// -I- make dosmode compatible with listtype-mode
	switch(mode)
	{
		case MODE_NEWFILE:
		case EXCLUSIVE_LOCK:

			newmode = ET_EXCLWRITE;	break;

		default:			

			newmode = ET_SHAREDREAD; break;
	}

	// -II- check if mode is already correct		
	oldmode = file->type.flags.access;
	if (oldmode == newmode) 
		return TRUE;
	
	// -III- operation always ok if oldmode exclusive or newmode shared
	if (oldmode>1 || newmode<=1)
	{
		file->type.flags.access = newmode;
		file->lock.fl_Access = (newmode > 1) ? EXCLUSIVE_LOCK : SHARED_LOCK;
		return TRUE;
	}

	// -IV- otherwise: check for accessconflict
	MinRemove(file);	// prevents access conflict on itself 
	file->type.flags.access = newmode;
	file->lock.fl_Access = (newmode > 1) ? EXCLUSIVE_LOCK : SHARED_LOCK;
	if (!AccessConflict(file))
	{
		MinAddHead(&file->volume->fileentries, file);
		return DOSTRUE;
	}
	else
	{
		file->type.flags.access = oldmode;
		file->lock.fl_Access = (oldmode > 1) ? EXCLUSIVE_LOCK : SHARED_LOCK;
		MinAddHead(&file->volume->fileentries, file);
		*error = ERROR_OBJECT_IN_USE;
		return DOSFALSE;
	}
}

/**********************************************************************/
/*                               CHECK                                */
/*                               CHECK                                */
/*                               CHECK                                */
/**********************************************************************/

/* AccessConflict
**
** input : - [entry]: the object to be granted access
**    This object should contain valid references
**
** result: TRUE = accessconflict; FALSE = no accessconflict
**    All locks on same ANODE are checked. So a lock on a link can
**    be denied if the linked to file is locked exclusively.
**
** Because UpdateReference always updates all references to a dirblock,
** and the match object is valid, a flushed reference CANNOT point to
** the same dirblock. If it is a link, it CAN reference the same
** object
**
** Returns TRUE if either has an exclusive lock; shared opens for
** update (MODE_READWRITE) go together, as shared locks do
**
*/
BOOL AccessConflict (listentry_t *entry)
{
  ULONG anodenr;
  listentry_t *fe;
  struct volumedata *volume;

	DB(Trace(1,"Accessconflict","entry %lx\n",entry));

	// -I- get anodenr
	anodenr =  entry->anodenr;
	volume  = entry->volume;

	// -II- zoek locks naar zelfde object
	for(fe = HeadOf(&volume->fileentries); fe->next; fe=fe->next) 
	{
		if(fe->type.flags.type == ETF_VOLUME)
		{
			if(entry->type.flags.type == ETF_VOLUME &&
			   (!SHAREDLOCK(fe->type) || !SHAREDLOCK(entry->type)))
			{
				DB(Trace(1,"Accessconflict","on volume\n"));
				return(TRUE);
			}
		}	
		else if(fe->anodenr == anodenr)
		{
			// on of the two wants or has an exclusive lock?
			if(!SHAREDLOCK(fe->type) || !SHAREDLOCK(entry->type))
			{
				DB(Trace(1,"Accessconflict","exclusive lock\n"));
				return(TRUE);
			}
		}
	}
	
	return FALSE;	// no conflicting locks
}

/* ScanLockList
 *
 * checks <list> for a lock on the file with anode anodenr
 * ONLY FOR LOCKS TO CURRENTVOLUME
 */
BOOL ScanLockList (listentry_t *list, ULONG anodenr)
{
	for (;list->next; list=list->next)
	{
		if (list->anodenr == anodenr)
			return TRUE;
	}
	return FALSE;
}

#if RECORDLOCKING

/**********************************************************************/
/*                            RECORD LOCKS                            */
/**********************************************************************/

/* A record lock of a filehandle, or a packet that waits for one. They are
 * advisory: only other record locks look at them, reads and writes do not.
 */
struct recordlock
{
	struct timerequest timer;	/* timeout of a waiting one, must be first */
	struct recordlock *next;
	listentry_t *file;
	ULONG offset;
	ULONG length;
	BOOL shared;
	struct DosPacket *pkt;		/* the packet that waits, NULL once locked */
};

/* Does another handle of the file hold a lock that keeps 'rec' out? */
static BOOL RecordConflict(struct recordlock *rec, globaldata *g)
{
	struct recordlock *r;

	for (r = g->records; r; r = r->next)
	{
		if (r->pkt || r->file == rec->file || (r->shared && rec->shared) ||
			r->file->anodenr != rec->file->anodenr || r->file->volume != rec->file->volume)
			continue;
		if (r->length && rec->length && (r->offset <= rec->offset ?
			rec->offset - r->offset < r->length : r->offset - rec->offset < rec->length))
			return TRUE;
	}
	return FALSE;
}

/* Answer the packet that waits for 'rec', its timer has to be done */
static void AnswerRecord(struct recordlock *rec, LONG error, globaldata *g)
{
	struct DosPacket *pkt = rec->pkt;

	rec->pkt = NULL;
	pkt->dp_Res1 = error ? DOSFALSE : DOSTRUE;
	pkt->dp_Res2 = error;
	ReturnPacket(pkt, g->msgport, g);
}

static void StopRecordTimer(struct recordlock *rec, globaldata *g)
{
	if (!CheckIO((struct IORequest *)&rec->timer))
		AbortIO((struct IORequest *)&rec->timer);
	WaitIO((struct IORequest *)&rec->timer);
}

/* Give the waiting packets the records that are free now, oldest first */
static void GrantRecords(globaldata *g)
{
	struct recordlock *r;

	for (r = g->records; r; r = r->next)
	{
		if (r->pkt && !RecordConflict(r, g))
		{
			StopRecordTimer(r, g);
			AnswerRecord(r, 0, g);
		}
	}
}

/* ACTION_LOCK_RECORD. A packet that has to wait clears g->action, it is
 * answered by GrantRecords, RecordTimeout, FreeFileRecords or FailRecordWaiters.
 */
BOOL LockRecordPacket(listentry_t *file, struct DosPacket *pkt, globaldata *g)
{
	struct recordlock *rec, **tail;
	ULONG mode = pkt->dp_Arg4, ticks = pkt->dp_Arg5;
	BOOL wait;

	if (mode > REC_SHARED_IMMED)
	{
		pkt->dp_Res2 = ERROR_BAD_NUMBER;
		return DOSFALSE;
	}
	if (!(rec = AllocMemP(sizeof(struct recordlock), g)))
	{
		pkt->dp_Res2 = ERROR_NO_FREE_STORE;
		return DOSFALSE;
	}
	rec->next = NULL;
	rec->file = file;
	rec->offset = pkt->dp_Arg2;
	rec->length = pkt->dp_Arg3;
	rec->shared = mode >= REC_SHARED;
	rec->pkt = NULL;

	wait = RecordConflict(rec, g);
	if (wait && (mode == REC_EXCLUSIVE_IMMED || mode == REC_SHARED_IMMED || !ticks))
	{
		FreeMemP(rec, g);
		pkt->dp_Res2 = (mode == REC_EXCLUSIVE || mode == REC_SHARED) ?
			ERROR_LOCK_TIMEOUT : ERROR_LOCK_COLLISION;
		return DOSFALSE;
	}

	for (tail = &g->records; *tail; tail = &(*tail)->next)
		;
	*tail = rec;
	if (wait)
	{
		rec->pkt = pkt;
		rec->timer = *g->trequest;
		rec->timer.tr_node.io_Message.mn_Node.ln_Type = NT_MESSAGE;	/* not done yet, for CheckIO */
		rec->timer.tr_node.io_Command = TR_ADDREQUEST;
		rec->timer.tr_time.tv_secs = ticks / TICKS_PER_SECOND;
		rec->timer.tr_time.tv_micro = ticks % TICKS_PER_SECOND * (1000000 / TICKS_PER_SECOND);
		SendIO((struct IORequest *)&rec->timer);
		g->action = NULL;
	}
	return DOSTRUE;
}

/* ACTION_FREE_RECORD */
BOOL FreeRecordPacket(listentry_t *file, struct DosPacket *pkt, globaldata *g)
{
	struct recordlock *r, **link;

	for (link = &g->records; (r = *link); link = &r->next)
	{
		if (!r->pkt && r->file == file &&
			r->offset == (ULONG)pkt->dp_Arg2 && r->length == (ULONG)pkt->dp_Arg3)
		{
			*link = r->next;
			FreeMemP(r, g);
			GrantRecords(g);
			return DOSTRUE;
		}
	}
	pkt->dp_Res2 = ERROR_RECORD_NOT_LOCKED;
	return DOSFALSE;
}

/* The filehandle goes away, and with it its locks and the packets that wait on it */
static void FreeFileRecords(listentry_t *file, globaldata *g)
{
	struct recordlock *r, **link = &g->records;

	while ((r = *link))
	{
		if (r->file != file)
		{
			link = &r->next;
			continue;
		}
		*link = r->next;
		if (r->pkt)
		{
			StopRecordTimer(r, g);
			AnswerRecord(r, ERROR_LOCK_COLLISION, g);
		}
		FreeMemP(r, g);
	}
	GrantRecords(g);
}

static void FailRecord(struct recordlock *rec, LONG error, globaldata *g)
{
	struct recordlock **link;

	for (link = &g->records; *link != rec; link = &(*link)->next)
		;
	*link = rec->next;
	AnswerRecord(rec, error, g);
	FreeMemP(rec, g);
}

/* The timer of a waiting packet came back to g->timeport */
void RecordTimeout(struct recordlock *rec, globaldata *g)
{
	FailRecord(rec, ERROR_LOCK_TIMEOUT, g);
}

/* The handler quits: no packet may wait on, nor a timer run */
void FailRecordWaiters(globaldata *g)
{
	struct recordlock *r, *next;

	for (r = g->records; r; r = next)
	{
		next = r->next;
		if (r->pkt)
		{
			StopRecordTimer(r, g);
			FailRecord(r, ERROR_DEVICE_NOT_MOUNTED, g);
		}
	}
}

#endif /* RECORDLOCKING */


#if MULTIUSER

/*****************************************************************************/
/* muFS routines  															 */
/*****************************************************************************/

/*
 * Check if access allowed 
 * protection is the LW protection of the object
 * flags are flags of GetRelationshipA
 * returns error
 */

ULONG muFS_CheckReadAccess (ULONG protection, ULONG flags, globaldata *g)
{
	if (flags & (muRelF_UID_MATCH | muRelF_NO_OWNER))
	{
		if (protection & FIBF_READ)
			return ERROR_READ_PROTECTED;
	}
	else if (flags & (muRelF_GID_MATCH))
	{
		if (!(protection & FIBF_GRP_READ))
			return ERROR_READ_PROTECTED;
	}
	else if (!(protection & FIBF_OTR_READ))
		return ERROR_READ_PROTECTED;

	return NULL;
}

ULONG muFS_CheckWriteAccess (ULONG protection, ULONG flags, globaldata *g)
{
	if (flags & (muRelF_UID_MATCH | muRelF_NO_OWNER))
	{
		if (protection & FIBF_WRITE)
			return ERROR_WRITE_PROTECTED;
	}
	else if (flags & (muRelF_GID_MATCH))
	{
		if (!(protection & FIBF_GRP_WRITE))
			return ERROR_WRITE_PROTECTED;
	}
	else if (!(protection & FIBF_OTR_WRITE))
		return ERROR_WRITE_PROTECTED;

	return NULL;
}

ULONG muFS_CheckDeleteAccess (ULONG protection, ULONG flags, globaldata *g)
{
	if (flags & (muRelF_UID_MATCH | muRelF_NO_OWNER))
	{
		if (protection & FIBF_DELETE)
			return ERROR_DELETE_PROTECTED;
	}
	else if (flags & (muRelF_GID_MATCH))
	{
		if (!(protection & FIBF_GRP_DELETE))
			return ERROR_DELETE_PROTECTED;
	}
	else if (!(protection & FIBF_OTR_DELETE))
		return ERROR_DELETE_PROTECTED;

	return NULL;
}

#endif
