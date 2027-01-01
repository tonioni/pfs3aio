/* $Id: disk.c 15.12 1999/03/25 22:05:00 Michiel Exp Michiel $ */
/* $Log: disk.c $
 * Revision 15.12  1999/03/25  22:05:00  Michiel
 * fixed deldir related (beta) bug
 *
 * Revision 15.11  1999/02/22  16:25:30  Michiel
 * Changes for increasing deldir capacity
 *
 * Revision 15.10  1998/09/27  11:26:37  Michiel
 * ErrorMsg param
 *
 * Revision 15.9  1998/09/03  07:12:14  Michiel
 * versie 17.4
 * bugfixes 118, 121, 123 and superindexblocks and td64 support
 *
 * Revision 15.8  1998/04/23  22:27:07  Michiel
 * FakeCachedRead toegevoegd om munglist check hits te voorkomen
 * Bug in WriteToFile opgelost: toevoeging CorrectAnodeAc
 *
 * Revision 15.7  1997/03/03  22:04:04  Michiel
 * Release 16.21
 *
 * Revision 15.6  1996/03/14  19:32:56  Michiel
 * Fixed ChangeFileSize bug: had no effect when # blocks remained constant
 *
 * Revision 15.5  1996/01/03  09:58:36  Michiel
 * replaced CopyMem() by memcpy()
 *
 * Revision 15.4  1995/12/21  11:59:31  Michiel
 * bugfixes: ValidateCache() block flushing and
 * WriteToFile expensive last block
 *
 * Revision 15.3  1995/12/21  11:32:44  Michiel
 * code cleanup
 *
 * Revision 15.2  1995/12/14  13:24:08  Michiel
 * Direct SCSI support
 *
 * Revision 15.1  1995/12/05  15:47:27  Michiel
 * Rollover files implemented
 * Restructured: ReadFromObject, WriteToObject etc
 * bugfixes
 *
 * Revision 14.4  1995/11/15  15:44:40  Michiel
 * WriteToFile, ChangeFileSize adapted to postponed op.
 *
 * Revision 14.3  1995/11/07  14:57:31  Michiel
 * support for online directory update in WriteToFile and ChangeFileSize
 * ReservedAreaLock check
 *
 * Revision 14.2  1995/10/11  23:25:24  Michiel
 * UpdateSlot added: improved sequential write
 *
 * Revision 14.1  1995/10/11  22:18:30  Michiel
 * new data-caching algorithm
 *
 * Revision 13.2  1995/10/05  11:01:32  Michiel
 * minor changes
 *
 * Revision 13.1  1995/10/03  11:08:55  Michiel
 * merged with developtree: anodecache
 *
 * Revision 12.15  1995/09/04  09:57:10  Michiel
 * mask check now starts at first whole block and includes last block
 *
 * Revision 12.14  1995/09/01  11:20:15  Michiel
 * RawRead and RawWrite error handling changed:
 * on error a retry|cancel requester appears. Retry and
 * same volumecheck changed. Numsofterrors update added.
 *
 * Revision 12.13  1995/08/24  13:48:26  Michiel
 * TD_DiskChange checking enabled
 *
 * Revision 12.12  1995/08/21  04:25:48  Michiel
 * better checks for out of memory
 *
 * Revision 12.11  1995/08/04  04:13:15  Michiel
 * extra CUTDOWN protection
 *
 * Revision 12.10  1995/07/21  06:48:51  Michiel
 * DELDIR adaptions
 * bugfix: MaxTransfer now doesn't have to be multiple of blocksize
 *
 * Revision 12.9  1995/07/11  17:29:31  Michiel
 * ErrorMsg () calls use messages.c variables now.
 *
 * Revision 12.8  1995/07/07  14:39:17  Michiel
 * AFSLITE stuff
 *
 * Revision 12.7  1995/06/19  09:42:45  Michiel
 * Rawwrite returns error if softprotect is on
 *
 * Revision 12.6  1995/06/16  10:00:15  Michiel
 * using Allec & FreeBufMem
 *
 * Revision 12.5  1995/06/16  04:06:29  Michiel
 * No Touch () in write, just MakeBlockDirty
 *
 * Revision 12.4  1995/05/20  12:12:12  Michiel
 * Updated messages to reflect Ami-FileLock
 * CUTDOWN version
 * protection update
 *
 * Revision 12.3  1995/03/30  11:54:29  Michiel
 * Write & Setfilesize now set the checknotify flag
 *
 * Revision 12.2  1995/02/15  16:43:39  Michiel
 * Release version
 * Using new headers (struct.h & blocks.h)
 *
 * Revision 12.1  1995/02/02  11:26:11  Michiel
 * Version number fix. No changes.
 *
 * Revision 11.8  1995/01/29  07:34:57  Michiel
 * Major update
 * ReadFromFile, WriteToFile completely rewritten
 * CachedRead added
 * DataCaching updated
 *
 * Revision 11.7  1995/01/26  12:20:42  Michiel
 * a minor change
 *
 * Revision 11.6  1995/01/24  17:44:34  Michiel
 * bug fixes
 *
 * Revision 11.5  1995/01/24  15:54:20  Michiel
 * DirectRead, CachedRead etc
 *
 * Revision 11.4  1995/01/23  16:43:35  Michiel
 * Directwrite in WriteToFile added
 *
 * Revision 11.3  1995/01/18  04:29:34  Michiel
 * Bugfixes. Now ready for beta release.
 *
 * Revision 11.2  1995/01/15  05:24:44  Michiel
 * trackdisk specific parts inhibited
 *
 * Revision 11.1  1995/01/08  16:17:32  Michiel
 * Compiled (new MODE_BIG version)
 *
 * Revision 10.4  1994/11/15  18:06:58  Michiel
 * __USE_SYSBASE moved..
 *
 * Revision 10.3  1994/10/28  06:06:40  Michiel
 * uses new listentry field anodenr
 *
 * Revision 10.2  1994/10/27  11:30:12  Michiel
 * *** empty log message ***
 *
 * Revision 10.1  1994/10/24  11:16:28  Michiel
 * first RCS revision
 * */

#define TESTING 1

//#define DEBUG 1
#define __USE_SYSBASE

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/devices.h>
#include <exec/io.h>
#include <exec/errors.h>
#include <dos/filehandler.h>
//#include <sprof.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <limits.h>
#include "debug.h"

// own includes
#include "blocks.h"
#include "struct.h"
#include "disk_protos.h"
#include "allocation_protos.h"
#include "volume_protos.h"
#include "directory_protos.h"
#include "anodes_protos.h"
#include "update_protos.h"
#include "checkaccess_protos.h"

#include "kswrapper.h"

#define PROFILE_OFF()
#define PROFILE_ON()

/**********************************************************************/
/*                               DEBUG                                */
/**********************************************************************/

#ifdef DEBUG
static UBYTE debugbuf[120];
extern BOOL debug;
#define DebugOn debug++
#define DebugOff debug=0
#define DebugMsg(msg) if(debug) {NormalErrorMsg(msg, NULL);debug=0;}
#define DebugMsgNum(msg, num) sprintf(debugbuf, "%s 0x%08lx.", msg, num); \
			if(debug) {NormalErrorMsg(debugbuf, NULL);debug=0;}
#define DebugMsgName(msg, name) sprintf(debugbuf, "%s >%s<.", msg, name); \
			if(debug) {NormalErrorMsg(debugbuf, NULL);debug=0;}
#else
#define DebugOn
#define DebugOff
#define DebugMsg(m)
#define DebugMsgNum(msg,num)
#define DebugMsgName(msg, name)
#endif

enum vctype {read, write};
static int CheckDataCache(ULONG blocknr, globaldata *g);
static int CachedRead(ULONG blocknr, SIPTR *error, BOOL fake, globaldata *g);
static UBYTE *CachedReadD(ULONG blknr, SIPTR *err, globaldata *g);
static int CachedWrite(UBYTE *data, ULONG blocknr, globaldata *g);
static void ValidateCache(ULONG blocknr, ULONG numblocks, enum vctype, globaldata *g);
static ULONG UpdateSlot(int slotnr, globaldata *g);
static int GetFreeSlot(SIPTR *error, globaldata *g);
static ULONG ReadFromRollover(fileentry_t *file, UBYTE *buffer, ULONG size, SIPTR *error, globaldata *g);
static ULONG WriteToRollover(fileentry_t *file, UBYTE *buffer, ULONG size, SIPTR *error, globaldata *g);
static SFSIZE SeekInRollover(fileentry_t *file, SFSIZE offset, LONG mode, SIPTR *error, globaldata *g);
static SFSIZE ChangeRolloverSize(fileentry_t *file, SFSIZE releof, LONG mode, SIPTR *error, globaldata *g);
static ULONG ReadFromFile(fileentry_t *file, UBYTE *buffer, ULONG size, SIPTR *error, globaldata *g);
static ULONG WriteToFile(fileentry_t *file, UBYTE *buffer, ULONG size, SIPTR *error, globaldata *g);

/* File data never resides in the boot block. Check the anode before adding
 * the offset so a corrupt zero anode cannot address another reserved block.
 */
static BOOL DataBlockNumber(struct anodechainnode *node, ULONG offset,
	ULONG *blocknr, SIPTR *error)
{
	ULONG start = node->an.blocknr;
	if (!start || start == (ULONG)-1 || offset > (ULONG)-2 - start)
	{
		*error = PFS_ERROR_INCONSISTENT;
		return FALSE;
	}
	*blocknr = start + offset;
	return TRUE;
}

/**********************************************************************/
/*                            READ & WRITE                            */
/*                            READ & WRITE                            */
/*                            READ & WRITE                            */
/**********************************************************************/

ULONG ReadFromObject(fileentry_t *file, UBYTE *buffer, ULONG size,
	SIPTR *error, globaldata *g)
{
	if (!CheckReadAccess(file,error,g))
		return -1;

	/* check anodechain, make if not there */
	if (!file->anodechain)
	{
		DB(Trace(2,"ReadFromObject","getting anodechain"));
		if (!(file->anodechain = GetAnodeChain(file->le.anodenr, g)))
		{
			*error = ERROR_NO_FREE_STORE;
			return -1;
		}
	}

#if ROLLOVER
	if (IsRollover(file->le.info))
		return ReadFromRollover(file,buffer,size,error,g);
	else
#endif
		return ReadFromFile(file,buffer,size,error,g);
}

ULONG WriteToObject(fileentry_t *file, UBYTE *buffer, ULONG size,
	SIPTR *error, globaldata *g)
{
	/* check write access */
	if (!CheckWriteAccess(file, error, g))
		return -1;

	/* check anodechain, make if not there */
	if (!file->anodechain)
	{
		if (!(file->anodechain = GetAnodeChain(file->le.anodenr, g)))
		{
			*error = ERROR_NO_FREE_STORE;
			return -1;
		}
	}

	/* changing file -> set notify flag */
	file->checknotify = 1;
	g->dirty = 1;

#if ROLLOVER
	if (IsRollover(file->le.info))
		return WriteToRollover(file,buffer,size,error,g);
	else
#endif
		return WriteToFile(file,buffer,size,error,g);
}

SFSIZE SeekInObject(fileentry_t *file, SFSIZE offset, LONG mode, SIPTR *error,
	globaldata *g)
{
	/* check access */
	if (!CheckOperateFile(file,error,g))
		return -1;

	/* check anodechain, make if not there */
	if (!file->anodechain)
	{
		if (!(file->anodechain = GetAnodeChain(file->le.anodenr, g)))
		{
			*error = ERROR_NO_FREE_STORE;
			return -1;
		}
	}

#if ROLLOVER
	if (IsRollover(file->le.info))
		return SeekInRollover(file,offset,mode,error,g);
	else
#endif
		return SeekInFile(file,offset,mode,error,g);
}

SFSIZE ChangeObjectSize(fileentry_t *file, SFSIZE releof, LONG mode,
	SIPTR *error, globaldata *g)
{
	/* check access */
	if (!CheckChangeAccess(file, error, g))
		return -1;

	/* Changing file -> set notify flag */
	file->checknotify = 1;
	*error = 0;

	/* check anodechain, make if not there */
	if (!file->anodechain)
	{
		if (!(file->anodechain = GetAnodeChain(file->le.anodenr, g)))
		{
			*error = ERROR_NO_FREE_STORE;
			return -1;
		}
	}

#if ROLLOVER
	if (IsRollover(file->le.info))
		return ChangeRolloverSize(file,releof,mode,error,g);
	else
#endif
		return ChangeFileSize(file,releof,mode,error,g);
}



/**********************************************************************
 *
 **********************************************************************/

#if ROLLOVER

/* Rollover metadata stores both positions in 32 bits, even when large-file
 * support is enabled. Offsets at the physical end are valid and distinct
 * from zero until the next transfer wraps.
 */
static BOOL RolloverPosition(fileentry_t *file, struct extrafields *fields, ULONG *physicalsize, ULONG *virtualoffset, SIPTR *error, globaldata *g)
{
	FSIZE real = GetDEFileSize(file->le.info.file.direntry, g);
	GetExtraFields(file->le.info.file.direntry, fields);
	if (real <= 0 || real > (FSIZE)0xffffffffUL ||
		fields->rollpointer > real || fields->virtualsize >= real ||
		file->offset > real)
	{
		*error = PFS_ERROR_INCONSISTENT;
		return FALSE;
	}
	*physicalsize = (ULONG)real;
	if (file->offset >= fields->rollpointer)
		*virtualoffset = (ULONG)file->offset - fields->rollpointer;
	else
		*virtualoffset = *physicalsize - (fields->rollpointer - (ULONG)file->offset);
	return TRUE;
}

/* Read from rollover: at end of file,
 * goto start
 */
static ULONG ReadFromRollover(fileentry_t *file, UBYTE *buffer, ULONG size, SIPTR *error, globaldata *g)
{
	struct extrafields extrafields;
	ULONG physicalsize, virtualoffset, remaining, q, t, read = 0;

	DB(Trace(1,"ReadFromRollover","size = %lx offset = %lx\n",size,file->offset));
	if (!size) return 0;
	if (!RolloverPosition(file, &extrafields, &physicalsize, &virtualoffset, error, g))
		return (ULONG)-1;

	/* limit access to end of file */
	/* A different handle (or SetFileSize) may have shortened the virtual
	 * file since this handle was positioned. Do not turn a negative
	 * remaining length into a huge unsigned read.
	 */
	if (virtualoffset >= extrafields.virtualsize)
		return 0;
	remaining = min(size, extrafields.virtualsize - virtualoffset);
	while (remaining)
	{
		q = min(remaining, physicalsize - (ULONG)file->offset);
		if (!q)
		{
			if (SeekInFile(file, 0, OFFSET_BEGINNING, error, g) == -1)
				return (ULONG)-1;
			continue;
		}
		t = ReadFromFile(file, buffer, q, error, g);
		if (t == (ULONG)-1)
			return t;
		read += t;
		if (t != q)
			return read;
		remaining -= t;
		buffer += t;
	}
	return read;
}

/* Write to rollover file. First write upto end of rollover. Then
 * flip to start.
 * Max virtualsize = filesize-1
 */
static ULONG WriteToRollover(fileentry_t *file, UBYTE *buffer, ULONG size, SIPTR *error, globaldata *g)
{
#define direntry_m file->le.info.file.direntry

	struct extrafields extrafields;
	struct direntry *destentry;
	union objectinfo directory;
	struct fileinfo fi;
	UBYTE entrybuffer[MAX_ENTRYSIZE];
	ULONG physicalsize, virtualoffset, virtualend, remaining, written = 0, q, t;
	BOOL extend = FALSE;

	DB(Trace(1,"WriteToRollover","size = %lx offset=%lx, file=%lx\n",size,file->offset,file));
	if (!size)
		return 0;
	if (!RolloverPosition(file, &extrafields, &physicalsize, &virtualoffset, error, g))
		return (ULONG)-1;

	remaining = size;
	while (remaining)
	{
		q = min(remaining, physicalsize - (ULONG)file->offset);
		if (!q)
		{
			if (SeekInFile(file, 0, OFFSET_BEGINNING, error, g) == -1)
			{
				if (!written)
					return (ULONG)-1;
				break;
			}
			continue;
		}
		t = WriteToFile(file, buffer, q, error, g);
		if (t == (ULONG)-1)
		{
			if (!written)
				return (ULONG)-1;
			break;
		}
		written += t;
		if (t != q)
			break;
		remaining -= t;
		buffer += t;
	}

	if (!written)
		return 0;

	/* new virtual size */
	virtualend = virtualoffset >= physicalsize - 1 ||
		written >= physicalsize - 1 - virtualoffset ?
		physicalsize - 1 : virtualoffset + written;
	if (virtualend >= extrafields.virtualsize)
	{
		extrafields.virtualsize = virtualend;
		extend = TRUE;
	}

	/* change rollpointer etc */
	if (extend && extrafields.virtualsize == physicalsize - 1)
	{
		if ((ULONG)file->offset >= physicalsize - 1)
			extrafields.rollpointer = (ULONG)file->offset - (physicalsize - 1);
		else
			extrafields.rollpointer = (ULONG)file->offset + 1;  /* byte PAST eof is offset 0 */
	}
	destentry = (struct direntry *)entrybuffer;
	memcpy(destentry, direntry_m, direntry_m->next);
	AddExtraFields(destentry, &extrafields);

	/* commit changes */
	if (!GetParent(&file->le.info, &directory, error, g))
		return (ULONG)-1;
	if (!ChangeDirEntry(file->le.info.file, destentry, &directory, &fi, g))
	{
		*error = ERROR_DISK_FULL;
		return (ULONG)-1;
	}

	return (ULONG)written;

#undef direntry_m
}

static SFSIZE SeekInRollover(fileentry_t *file, SFSIZE offset, LONG mode, SIPTR *error, globaldata *g)
{
#define direntry_m file->le.info.file.direntry

	struct extrafields extrafields;
	ULONG physicalsize, oldvirtualoffset;
	long long virtualoffset;
	ULONG anodeoffset, blockoffset;

	DB(Trace(1,"SeekInRollover","offset = %ld mode=%ld\n",offset,mode));
	if (!RolloverPosition(file, &extrafields, &physicalsize, &oldvirtualoffset, error, g))
		return -1;
	if (oldvirtualoffset > extrafields.virtualsize)
		oldvirtualoffset = extrafields.virtualsize;

	switch (mode)
	{
		case OFFSET_BEGINNING:
			virtualoffset = offset;
			break;

		case OFFSET_END:
			if (offset > 0)
			{
				*error = ERROR_SEEK_ERROR;
				return -1;
			}
			virtualoffset = (long long)extrafields.virtualsize + offset;
			break;
		
		case OFFSET_CURRENT:
			if (offset > (long long)extrafields.virtualsize - oldvirtualoffset ||
				offset < -(long long)oldvirtualoffset)
			{
				*error = ERROR_SEEK_ERROR;
				return -1;
			}
			virtualoffset = (long long)oldvirtualoffset + offset;
			break;
		
		default:
			*error = ERROR_SEEK_ERROR;
			return -1;
	}

	if ((virtualoffset > extrafields.virtualsize) || virtualoffset < 0)
	{
		*error = ERROR_SEEK_ERROR;
		return -1;
	}

	/* calculate real offset */
	if ((ULONG)virtualoffset >= physicalsize - extrafields.rollpointer)
		file->offset = (ULONG)virtualoffset - (physicalsize - extrafields.rollpointer);
	else
		file->offset = (ULONG)virtualoffset + extrafields.rollpointer;

	/* calculate new values */
	anodeoffset = file->offset >> BLOCKSHIFT;
	blockoffset = file->offset & BLOCKSIZEMASK;
	file->currnode = &file->anodechain->head;
	CorrectAnodeAC(&file->currnode, &anodeoffset, g);
	
	file->anodeoffset  = anodeoffset;
	file->blockoffset  = blockoffset;

	return oldvirtualoffset;

#undef direntry_m
}


static SFSIZE ChangeRolloverSize(fileentry_t *file, SFSIZE releof, LONG mode, SIPTR *error, globaldata *g)
{
#define direntry_m file->le.info.file.direntry

	listentry_t *fe;
	struct extrafields extrafields;
	long long virtualeof;
	ULONG myanode, physicalsize, virtualoffset, feoffset;
	union objectinfo directory;
	struct fileinfo fi;
	struct direntry *destentry;
	UBYTE entrybuffer[MAX_ENTRYSIZE];

	DB(Trace(1,"ChangeRolloverSize","offset = %ld mode=%ld\n",releof,mode));
	if (!RolloverPosition(file, &extrafields, &physicalsize, &virtualoffset, error, g))
		return -1;

	switch (mode)
	{
		case OFFSET_BEGINNING:
			virtualeof = releof;
			break;

		case OFFSET_END:
			if (releof > LLONG_MAX - (long long)extrafields.virtualsize)
			{
				*error = ERROR_SEEK_ERROR;
				return -1;
			}
			virtualeof = (long long)extrafields.virtualsize + releof;
			break;

		case OFFSET_CURRENT:
			if (releof > LLONG_MAX - (long long)virtualoffset)
			{
				*error = ERROR_SEEK_ERROR;
				return -1;
			}
			virtualeof = (long long)virtualoffset + releof;
			break;
		default: /* bogus parameter -> ERROR_SEEK_ERROR */
			virtualeof = -1;
			break;
	}
  
	if (virtualeof < 0)
	{
		*error = ERROR_SEEK_ERROR;
		return -1;
	}

	/* change virtual size */
	if (virtualeof >= physicalsize)
		extrafields.virtualsize = physicalsize - 1;
	else
		extrafields.virtualsize = virtualeof;

	/* commit directoryentry changes */
	destentry = (struct direntry *)entrybuffer;
	memcpy(destentry, direntry_m, direntry_m->next);
	AddExtraFields(destentry, &extrafields);

	/* commit changes */
	if (!GetParent(&file->le.info, &directory, error, g))
		return -1;
	if (!ChangeDirEntry(file->le.info.file, destentry, &directory, &fi, g))
	{
		*error = ERROR_DISK_FULL;
		return -1;
	}

	/* change filehandles (including own) */
	if (g->currentvolume)
	{
		myanode = file->le.anodenr;
		for (fe = HeadOf(&g->currentvolume->fileentries); fe && fe->next; fe = fe->next)
		{
			if (fe->anodenr == myanode && IsFileEntry(fe))
			{
				if (RolloverPosition((fileentry_t *)fe, &extrafields, &physicalsize, &feoffset, error, g) &&
					feoffset > extrafields.virtualsize)
				{
					SeekInRollover((fileentry_t *)fe, extrafields.virtualsize, OFFSET_BEGINNING, error, g);
				}
			}
		}
	}
	else if (virtualoffset > extrafields.virtualsize)
	{
		SeekInRollover(file, extrafields.virtualsize, OFFSET_BEGINNING, error, g);
	}

	return extrafields.virtualsize;

#undef direntry_m
}

#endif /* ROLLOVER */

/* <ReadFromFile>
**
** Specification:
**
** Reads 'size' bytes from file to buffer (if not readprotected)
** result: #bytes read; -1 = error; 0 = eof
*/
static ULONG ReadFromFile(fileentry_t *file, UBYTE *buffer, ULONG size,
				SIPTR *error, globaldata *g)
{
	ULONG anodeoffset, blockoffset, blockstoread, blocknr;
	ULONG fullblks, bytesleft;
	ULONG t;
	FSIZE tfs;
	UBYTE *data = NULL, *dataptr;
	BOOL directread =  FALSE;
	struct anodechainnode *chnode;
#if DELDIR
	struct deldirentry *dde;
#endif

	DB(Trace(1,"ReadFromFile","size = %lx offset = %lx\n",size,file->offset));
	if (!CheckReadAccess(file, error, g))
		return -1;

	/* correct size and check if zero */
#if DELDIR
	if (IsDelFile(file->le.info)) {
		if (!(dde = GetDeldirEntryQuick(file->le.info.delfile.slotnr, g)))
		{
			*error = PFS_ERROR_INCONSISTENT;
			return -1;
		}
		tfs = GetDDFileSize(dde, g) - file->offset;
	}
	else
#endif
		tfs = GetDEFileSize(file->le.info.file.direntry, g) - file->offset;

	if (!(size = min(tfs, size)))
		return 0;

	/* initialize */
	anodeoffset = file->anodeoffset;
	blockoffset = file->blockoffset;
	chnode = file->currnode;
	/* at the end of its node the position moves on once the file has grown past it */
	if (anodeoffset >= chnode->an.clustersize)
		CorrectAnodeAC(&chnode, &anodeoffset, g);
	t = blockoffset + size;
	fullblks = t>>BLOCKSHIFT;       /* # full blocks */
	bytesleft = t&BLOCKSIZEMASK;    /* # bytes in last incomplete block */

	/* check mask, both at start and end */
	t = (((IPTR)(buffer-blockoffset+BLOCKSIZE))&~g->dosenvec->de_Mask) ||
		(((IPTR)(buffer+size-bytesleft))&~g->dosenvec->de_Mask);
	t = !t;

	/* read indirect if
	 * - mask failure
	 * - too small
	 * - larger than one block (use 'direct' cached read for just one)
	 */
	if (!t || (fullblks<2*DIRECTSIZE && (blockoffset+size>BLOCKSIZE) &&
			  (blockoffset || (bytesleft&&fullblks<DIRECTSIZE))))
	{
		/* full indirect read */
		blockstoread = fullblks + (bytesleft>0);
		if (!(data = AllocBufmem (blockstoread<<BLOCKSHIFT, g)))
		{
			*error = ERROR_NO_FREE_STORE;
			return -1;
		}
		dataptr = data;
	}
	else
	{
		/* direct read */
		directread = TRUE;
		blockstoread = fullblks;
		dataptr = buffer;

		/* read first blockpart */
		if (blockoffset)
		{
			if (DataBlockNumber(chnode, anodeoffset, &blocknr, error))
				data = CachedReadD(blocknr, error, g);
			if (data)
			{
				NextBlockAC(&chnode, &anodeoffset, g);

				/* calc numbytes */
				t = BLOCKSIZE-blockoffset;
				t = min(t, size);
				memcpy(dataptr, data+blockoffset, t);
				dataptr+=t;
				if (blockstoread)
					blockstoread--;
				else
					bytesleft = 0;      /* single block access */
			}
		}
	}

	/* read middle part */
	while (blockstoread && !*error) 
	{
		if ((blockstoread + anodeoffset) >= chnode->an.clustersize)
			t = chnode->an.clustersize - anodeoffset;   /* read length */
		else
			t = blockstoread;

		if (!DataBlockNumber(chnode, anodeoffset, &blocknr, error))
			break;
		*error = DiskRead(dataptr, t, blocknr, g);
		if (!*error)
		{
			blockstoread -= t;
			dataptr      += t<<BLOCKSHIFT;
			anodeoffset  += t;
			CorrectAnodeAC(&chnode, &anodeoffset, g);
		}
	}
	
	/* read last block part/ copy read data to buffer */
	if (!*error)
	{
		if (!directread)
			memcpy(buffer, data+blockoffset, size);
		else if (bytesleft)
		{
			data = NULL;
			if (DataBlockNumber(chnode, anodeoffset, &blocknr, error))
				data = CachedReadD(blocknr, error, g);
			if (data)
				memcpy(dataptr, data, bytesleft);
		}
	}

	if (!directread)
		FreeBufmem(data, g);
	if (!*error)
	{
		file->anodeoffset += fullblks;
		file->blockoffset = (file->blockoffset + size)&BLOCKSIZEMASK;   // not bytesleft!!
		CorrectAnodeAC(&file->currnode, &file->anodeoffset, g);
		file->offset += size;
		return size;
	}
	else
	{
		DB(Trace(1,"Read","failed\n"));
		return -1;
	}
}



/* <WriteToFile> 
**
** Specification:
**
** - Copy data in file at current position;
** - Automatic fileextension;
** - Error = bytecount <> opdracht
** - On error no position update
**
** - Clear Archivebit -> done by Touch()
**V- directory protection (amigados does not do this)
**
** result: num bytes written; DOPUS wants -1 = error;
**
** Implementation parts
**
** - Test on writeprotection; yes -> error;
** - Initialisation
** - Extend filesize
** - Write firstblockpart
** - Write all whole blocks
** - Write last block
** - | Update directory (if no errors)
**   | Deextent filesize (if error)
*/
static ULONG WriteToFile(fileentry_t *file, UBYTE *buffer, ULONG size,
			SIPTR *error, globaldata *g)
{
	ULONG maskok, t;
	ULONG totalblocks, oldblocksinfile;
	FSIZE oldfilesize, newfileoffset;
	ULONG newblocksinfile, bytestowrite, blockstofill;
	ULONG anodeoffset, blockoffset, blocknr;
	UBYTE *data = NULL, *dataptr;
	BOOL directwrite = FALSE;
	struct anodechainnode *chnode;
	int slotnr;

	DB(Trace(1,"WriteToFile","size = %lx offset=%lx, file=%lx\n",size,file->offset,file));
	/* initialization values */
	chnode = file->currnode;
	anodeoffset = file->anodeoffset;
	blockoffset = file->blockoffset;
	totalblocks = (blockoffset + size + BLOCKSIZEMASK)>>BLOCKSHIFT;   /* total # changed blocks */
	if (!(bytestowrite = size))                                     /* # bytes to be done */
		return 0;
	if (!chnode->an.blocknr)
	{
		*error = PFS_ERROR_INCONSISTENT;
		return -1;
	}

	/* filesize extend */
	oldfilesize = GetDEFileSize(file->le.info.file.direntry, g);
	newfileoffset = file->offset + size;

	/* Check if too large (QUAD) or overflowed (ULONG)? */
	if (newfileoffset > MAX_FILE_SIZE || newfileoffset < file->offset || (LARGE_FILE_SIZE && newfileoffset > MAXFILESIZE32 && !g->largefile)) {
		*error = ERROR_DISK_FULL;
		return -1;
	}
	if (!PrepareFileSize(file, newfileoffset, error, g))
		return -1;

	oldblocksinfile = (oldfilesize + BLOCKSIZEMASK)>>BLOCKSHIFT;
	newblocksinfile = (newfileoffset + BLOCKSIZEMASK)>>BLOCKSHIFT;
	if (newfileoffset > oldfilesize)
		file->sizechanged = TRUE;
	if (newblocksinfile > oldblocksinfile)
	{
		t = newblocksinfile - oldblocksinfile;
		if (!AllocateBlocksAC(file->anodechain, t, &file->le.info.file, g))
		{
			SetDEFileSize(file->le.info.file.direntry, oldfilesize, g);
			*error = ERROR_DISK_FULL;
			return -1;
		}
	}
	/* BUG 980422: this CorrectAnodeAC mode because of AllocateBlockAC!! AND
	 * because anodeoffset can be outside last block! (filepointer is
	 * byte 0 new block
	 */
	CorrectAnodeAC(&chnode,&anodeoffset,g);

	/* check mask */
	maskok = (((IPTR)(buffer-blockoffset+BLOCKSIZE))&~g->dosenvec->de_Mask) ||
			 (((IPTR)(buffer-blockoffset+(totalblocks<<BLOCKSHIFT)))&~g->dosenvec->de_Mask);
	maskok = !maskok;

	/* write indirect if
	 * - mask failure
	 * - too small
	 */
	if (!maskok || (totalblocks<2*DIRECTSIZE && (blockoffset+size>BLOCKSIZE*2) &&
			  (blockoffset || totalblocks<DIRECTSIZE)))
	{
		/* indirect */
		/* allocate temporary data buffer */
		if (!(dataptr = data = AllocBufmem(totalblocks<<BLOCKSHIFT, g)))
		{
			*error = ERROR_NO_FREE_STORE;
			goto wtf_error;
		}

		/* first blockpart */
		if (blockoffset)
		{
			if (DataBlockNumber(chnode, anodeoffset, &blocknr, error))
				*error = DiskRead(dataptr, 1, blocknr, g);
			bytestowrite += blockoffset;
			if (bytestowrite<BLOCKSIZE)
				bytestowrite = BLOCKSIZE;   /* the first could also be the last block */
		}

		/* copy all 'to be written' to databuffer */
		memcpy(dataptr+blockoffset, buffer, size);
	}
	else
	{
		/* direct */
		dataptr = buffer;
		directwrite = TRUE;

		/* first blockpart */
		if (blockoffset || (totalblocks==1 && newfileoffset > oldfilesize))
		{
			ULONG fbp;  /* first block part */
			UBYTE *firstblock;

			if (blockoffset) 
			{
				if (!DataBlockNumber(chnode, anodeoffset, &blocknr, error))
					goto wtf_error;
				slotnr = CachedRead(blocknr, error, FALSE, g);
				if (*error)
					goto wtf_error;
			}
			else
			{
				/* for one block no offset growing file */
				if (!DataBlockNumber(chnode, anodeoffset, &blocknr, error))
					goto wtf_error;
				slotnr = CachedRead(blocknr, error, TRUE, g);
				if (*error)
					goto wtf_error;
			}

			/* copy data to cache and mark block as dirty */
			firstblock = &g->dc.data[slotnr<<BLOCKSHIFT];
			fbp = BLOCKSIZE-blockoffset;
			fbp = min(bytestowrite, fbp);       /* the first could also be the last block */
			memcpy(firstblock+blockoffset, buffer, fbp);
			MarkDataDirty(slotnr);

			NextBlockAC(&chnode, &anodeoffset, g);
			bytestowrite -= fbp;
			dataptr += fbp;
			totalblocks--;
		}
	}

	/* write following blocks. If done, then blockoffset always 0 */
	if (newfileoffset > oldfilesize)
	{
		blockstofill = totalblocks;
	}
	else
	{
		blockstofill = bytestowrite>>BLOCKSHIFT;
	}

	while (blockstofill && !*error)
	{
		UBYTE *lastpart = NULL;
		UBYTE *writeptr;

		if (blockstofill + anodeoffset >= chnode->an.clustersize)
			t = chnode->an.clustersize - anodeoffset;   /* t is # blocks to write now */
		else
			t = blockstofill;
		
		writeptr = dataptr;
		// last write, writing to end of file and last block won't be completely filled?
		// all this just to prevent out of bounds memory read access.
		if (t == blockstofill && (bytestowrite & BLOCKSIZEMASK) && newfileoffset > oldfilesize)
		{
			// limit indirect to max 2 * DIRECTSIZE
			if (t > 2 * DIRECTSIZE) {
				// > 2 * DIRECTSIZE: write only last partial block indirectly
				t--;
			} else {
				// indirect write last block(s), including final partial block.
				if (!(lastpart = AllocBufmem(t<<BLOCKSHIFT, g)))
				{
					if (t == 1)
					{
						// no memory, do slower cached final partial block write
						goto indirectlastwrite;
					}
					t /= 2;
				} else {
					memcpy(lastpart, dataptr, bytestowrite);
					writeptr = lastpart;
				}
			}
		}

		if (DataBlockNumber(chnode, anodeoffset, &blocknr, error))
			*error = DiskWrite(writeptr, t, blocknr, g);
		if (!*error)
		{
			blockstofill  -= t;
			dataptr       += t<<BLOCKSHIFT;
			bytestowrite  -= t<<BLOCKSHIFT;
			anodeoffset   += t;
			CorrectAnodeAC(&chnode, &anodeoffset, g);
		}
		
		if (lastpart) {
			bytestowrite = 0;
			FreeBufmem(lastpart, g);
		}
	}   

indirectlastwrite:
	/* write last block (RAW because cache direct), preserve block's old contents */
	if (bytestowrite && !*error)
	{
		UBYTE *lastblock;

		if (DataBlockNumber(chnode, anodeoffset, &blocknr, error))
		{
			slotnr = CachedRead(blocknr, error, FALSE, g);
			if (!*error)
			{
				lastblock = &g->dc.data[slotnr<<BLOCKSHIFT];
				memcpy(lastblock, dataptr, bytestowrite);
				MarkDataDirty(slotnr);
			}
		}
	}

	/* free mem for indirect write */
	if (!directwrite)
		FreeBufmem(data, g);
	if (!*error)
	{
		file->anodeoffset += (blockoffset + size)>>BLOCKSHIFT; 
		file->blockoffset  = (blockoffset + size)&BLOCKSIZEMASK;
		CorrectAnodeAC(&file->currnode, &file->anodeoffset, g);
		file->offset      += size;
		SetDEFileSize(file->le.info.file.direntry, max(oldfilesize, file->offset), g);
		MakeBlockDirty((struct cachedblock *)file->le.info.file.dirblock, g);
		return size;
	}

wtf_error:
	if (newblocksinfile>oldblocksinfile)
	{
		BOOL freed;
		/* restore old state of file */
#if VERSION23
		SetDEFileSize(file->le.info.file.direntry, oldfilesize, g);
		MakeBlockDirty((struct cachedblock *)file->le.info.file.dirblock, g);
		freed = FreeBlocksAC(file->anodechain, newblocksinfile-oldblocksinfile, freeanodes, g);
#else
		freed = FreeBlocksAC(file->anodechain, newblocksinfile-oldblocksinfile, freeanodes, g);
		SetDEFileSize(file->le.info.file.direntry, oldfilesize, g);
		MakeBlockDirty((struct cachedblock *)file->le.info.file.dirblock, g);
#endif
		/* We reach wtf_error with *error already set to the original
		 * failure, which we keep. If the rollback free itself could not
		 * be completed, FreeBlocksAC has recorded a postponed op and set
		 * g->dirty so the extra blocks are reclaimed later; make sure an
		 * error is reported in any case.
		 */
		if (!freed && !*error)
			*error = (g->currentvolume && g->currentvolume->metadata_error) ?
				PFS_ERROR_INCONSISTENT : ERROR_DISK_FULL;
	}

	DB(Trace(1,"WriteToFile","failed\n"));
	return -1;
}


/* SeekInFile
**
** Specification:
**
** - set fileposition
** - if wrong position, resultposition unknown and error
** - result = old position to start of file, -1 = error
**
** - the end of the file is 0 from end
*/
SFSIZE SeekInFile(fileentry_t *file, SFSIZE offset, LONG mode, SIPTR *error, globaldata *g)
{
	SFSIZE oldoffset, newoffset;
	ULONG anodeoffset, blockoffset;
#if DELDIR
	struct deldirentry *delfile = NULL;

	DB(Trace(1,"SeekInFile","offset = %ld mode=%ld\n",offset,mode));
	if (IsDelFile(file->le.info))
		if (!(delfile = GetDeldirEntryQuick(file->le.info.delfile.slotnr, g)))
		{
			*error = PFS_ERROR_INCONSISTENT;
			return -1;
		}
#endif

	/* do the seeking */
	oldoffset = file->offset;
	newoffset = -1;

	/* TODO: 32-bit wraparound checks */

	switch (mode)
	{
		case OFFSET_BEGINNING:
			newoffset = offset;
			break;
		
		case OFFSET_END:
#if DELDIR
			if (delfile)
				newoffset = GetDDFileSize(delfile, g) + offset;
			else
#endif
				newoffset = GetDEFileSize(file->le.info.file.direntry, g) + offset;
			break;
		
		case OFFSET_CURRENT:
			newoffset = oldoffset + offset;
			break;
		
		default:
			*error = ERROR_SEEK_ERROR;
			return -1;
	}

#if DELDIR
	if ((newoffset > (delfile ? GetDDFileSize(delfile, g) :
		GetDEFileSize(file->le.info.file.direntry, g))) || (newoffset < 0))
#else
	if ((newoffset > GetDEFileSize(file->le.info.file.direntry, g)) || (newoffset < 0))
#endif
	{
		*error = ERROR_SEEK_ERROR;
		return -1;
	}

	/* calculate new values */
	anodeoffset = newoffset >> BLOCKSHIFT;
	blockoffset = newoffset & BLOCKSIZEMASK;
	file->currnode = &file->anodechain->head;
	CorrectAnodeAC(&file->currnode, &anodeoffset, g);
	/* DiskSeek(anode.blocknr + anodeoffset, g); */
	
	file->anodeoffset  = anodeoffset;
	file->blockoffset  = blockoffset;
	file->offset       = newoffset;
	return oldoffset;
}


/* Changes the length of a file
** Returns new length; -1 if failure
**
** Check if allowed
** 'Seek with extend'
** change other locks
** change direntry
*/
SFSIZE ChangeFileSize(fileentry_t *file, SFSIZE releof, LONG mode, SIPTR *error,
	globaldata *g)
{
	listentry_t *fe;
	SFSIZE abseof;
	LONG t;
	ULONG myanode, oldblocksinfile, newblocksinfile;
	FSIZE oldfilesize;

	/* check access */
	DB(Trace(1,"ChangeFileSize","offset = %ld mode=%ld\n",releof,mode));
	if (!CheckChangeAccess(file, error, g))
		return -1;

	/* Changing file -> set notify flag */
	file->checknotify = 1;
	*error = 0;

	/* TODO: 32-bit wraparound checks */

	/* calculate new eof (ala 'Seek') */
	switch (mode)
	{
		case OFFSET_BEGINNING:
			abseof = releof;
			break;
		
		case OFFSET_END:
			abseof = GetDEFileSize(file->le.info.file.direntry, g) + releof;
			break;
		
		case OFFSET_CURRENT:
			abseof = file->offset + releof;
			break;
		
		default:
			*error = ERROR_SEEK_ERROR;
			return DOSFALSE;
	}

	/* < 0 check still needed because QUAD is signed */
	if (abseof < 0 || abseof > MAX_FILE_SIZE || (LARGE_FILE_SIZE && abseof > MAXFILESIZE32 && !g->largefile))
	{
		*error = ERROR_SEEK_ERROR;
		return -1;
	}

	if (!PrepareFileSize(file, abseof, error, g))
		return -1;

	/* change allocation (ala WriteToFile) */
	oldfilesize = GetDEFileSize(file->le.info.file.direntry, g);
	oldblocksinfile = (GetDEFileSize(file->le.info.file.direntry, g) + BLOCKSIZEMASK)>>BLOCKSHIFT;
	newblocksinfile = (abseof+BLOCKSIZEMASK)>>BLOCKSHIFT;
	if (abseof != oldfilesize)
		file->sizechanged = TRUE;

	if (newblocksinfile > oldblocksinfile)
	{
		/* new blocks, 4*allocated anode, dirblock */
		t = newblocksinfile - oldblocksinfile; 
		if (!AllocateBlocksAC(file->anodechain, t, &file->le.info.file, g))
		{
			SetDEFileSize(file->le.info.file.direntry, oldfilesize, g);
			*error = ERROR_DISK_FULL;
			return -1;
		}

		/* change directory: in case of allocate this has to be done
		 * afterwards
		 */
		SetDEFileSize(file->le.info.file.direntry, abseof, g);
		MakeBlockDirty((struct cachedblock *)file->le.info.file.dirblock, g);
	}
	else if (oldblocksinfile > newblocksinfile)
	{
		/* change directoryentry beforehand (needed for postponed delete but not
		 * allowed for online updating allocate).
		 */
		SetDEFileSize(file->le.info.file.direntry, abseof, g);
		MakeBlockDirty((struct cachedblock *)file->le.info.file.dirblock, g);

		t = oldblocksinfile - newblocksinfile;
		/* FreeBlocksAC now reports failure when an anode could not be
		 * saved or the free could not be completed. Propagate it instead
		 * of silently returning success: the directory entry has already
		 * been shrunk and FreeBlocksAC has recorded a postponed operation
		 * (and set g->dirty) so the tail blocks are reclaimed later, but
		 * the caller must learn the resize did not fully complete now.
		 */
		if (!FreeBlocksAC(file->anodechain, t, freeanodes, g))
		{
			/* PFS_ERROR_INCONSISTENT when a metadata save was actually
			 * lost (latched flag), matching directory.c; otherwise the
			 * free was merely incomplete (space pressure / postponed).
			 */
			*error = (g->currentvolume && g->currentvolume->metadata_error) ?
				PFS_ERROR_INCONSISTENT : ERROR_DISK_FULL;
			return -1;
		}

		/* PS: there will always be an anode left, since FreeBlocksAC
		 * doesn't delete the last anode
		 */
	}
	else
	{
		/* no change in number of blocks, just change directory entry */
		SetDEFileSize(file->le.info.file.direntry, abseof, g);
		MakeBlockDirty((struct cachedblock *)file->le.info.file.dirblock, g);
	}

	/* change filehandles (including own) */
	myanode = file->le.anodenr;
	for (fe = HeadOf(&g->currentvolume->fileentries); fe->next; fe=fe->next)
	{
		if (fe->anodenr == myanode)
		{
			if (IsFileEntry(fe) && ((fileentry_t *)fe)->offset >= abseof)
				SeekInFile((fileentry_t *)fe, abseof, OFFSET_BEGINNING, error, g);
		}
	}

	return abseof;
}


/**********************************************************************/
/*                           CACHE STUFF                              */
/**********************************************************************/

void FreeDataCache(globaldata *g)
{
	FreeVec(g->dc.ref);
	FreeVec(g->dc.data);
	g->dc.ref = NULL;
	g->dc.data = NULL;
	g->dc.size = 0;
}

BOOL InitDataCache(globaldata *g)
{
	FreeDataCache(g);
	/* data cache */
	g->dc.size = DATACACHELEN;
	g->dc.mask = DATACACHEMASK;
	g->dc.roving = 0;
	g->dc.ref = AllocMemR(DATACACHELEN * sizeof(struct reftable), MEMF_CLEAR, g);
	g->dc.data = AllocMemR(DATACACHELEN * BLOCKSIZE, g->dosenvec->de_BufMemType, g);
	if (!g->dc.ref || !g->dc.data) {
		FreeDataCache(g);
		return FALSE;
	}

	/* check memory against mask */
	if (((IPTR)g->dc.data) & ~g->dosenvec->de_Mask)
		ErrorMsg(AFS_WARNING_MEMORY_MASK, NULL, g);
		
	return TRUE;
}

/* check datacache. return cache slotnr or -1
 * if not found
 */
static int CheckDataCache(ULONG blocknr, globaldata *g)
{
	struct reftable *ref = g->dc.ref;
	int i;

	if (!blocknr || blocknr == (ULONG)-1)
		return -1;
	for (i = 0; i < g->dc.size; i++, ref++)
	{
		if (ref->blocknr == blocknr)
			return i;
	}

	return -1;
}

/* find a cache slot for a new block: use the roving victim, writing it
 * out first if it is dirty. If that write fails the victim must not be
 * discarded (its contents exist nowhere else); fall back to any clean
 * slot. Returns -1 (with *error set to the write error) if the whole
 * cache is dirty and unwritable.
 */
static int GetFreeSlot(SIPTR *error, globaldata *g)
{
	int i, j;
	ULONG err;

	*error = 0;
	i = g->dc.roving;
	g->dc.roving = (g->dc.roving+1)&g->dc.mask;
	if (!(g->dc.ref[i].dirty && g->dc.ref[i].blocknr))
		return i;
	err = UpdateSlot(i, g);
	if (!err)
		return i;
	for (j = (i+1)&g->dc.mask; j != i; j = (j+1)&g->dc.mask)
	{
		if (!(g->dc.ref[j].dirty && g->dc.ref[j].blocknr))
		{
			g->dc.roving = (j+1)&g->dc.mask;
			return j;
		}
	}
	*error = (SIPTR)err;
	return -1;
}

/* get block from cache or put it in cache if it wasn't
 * there already. return cache slotnr, or -1 if no cache slot could be
 * made available. errors are indicated by 'error' (null = ok)
 */
static int CachedRead(ULONG blocknr, SIPTR *error, BOOL fake, globaldata *g)
{
	int i;

	*error = 0;
	if (!blocknr || blocknr == (ULONG)-1)
	{
		*error = PFS_ERROR_INCONSISTENT;
		return -1;
	}
	i = CheckDataCache(blocknr, g);
	if (i != -1) return i;
	i = GetFreeSlot(error, g);
	if (i == -1)
		return -1;

	if (fake)
		memset(&g->dc.data[i<<BLOCKSHIFT], 0xAA, BLOCKSIZE);
	else
	{
		*error = RawRead(&g->dc.data[i<<BLOCKSHIFT], 1, blocknr, g);
		if (*error)
		{
			/* Do not tag the slot with this blocknr: a later cache hit
			 * would return the garbage contents as valid data, and
			 * read-modify-write of partial blocks would merge user data
			 * into garbage and write it back.
			 */
			g->dc.ref[i].dirty = 0;
			g->dc.ref[i].blocknr = 0;
			return i;
		}
	}
	g->dc.ref[i].dirty = 0;
	g->dc.ref[i].blocknr = blocknr;
	return i;
}

static UBYTE *CachedReadD(ULONG blknr, SIPTR *err, globaldata *g)
{ 
	int i;

	i = CachedRead(blknr, err, FALSE, g);
	if (*err)   
		return NULL;
	else
		return &g->dc.data[i<<BLOCKSHIFT];
}

/* write block in cache. if block was already cached,
 * overwrite it. return slotnr, or -1 if no cache slot could be made
 * available (cache full of dirty, unwritable data).
 */
static int CachedWrite(UBYTE *data, ULONG blocknr, globaldata *g)
{
	int i;
	SIPTR error;

	if (!blocknr || blocknr == (ULONG)-1)
		return -1;
	i = CheckDataCache(blocknr, g);
	if (i == -1)
	{
		i = GetFreeSlot(&error, g);
		if (i == -1)
			return -1;
	}
	memcpy(&g->dc.data[i<<BLOCKSHIFT], data, BLOCKSIZE);
	g->dc.ref[i].dirty = 1;
	g->dc.ref[i].blocknr = blocknr;
	return i;
}


/* flush all blocks in datacache (without updating them first).
 */
void FlushDataCache(globaldata *g)
{
	int i;

	for (i=0; i<g->dc.size; i++)
		g->dc.ref[i].blocknr = 0;
}

/* write all dirty blocks to disk. returns 0 if all were written, else
 * an errornr (the remaining slots stay dirty and are retried later).
 */
ULONG UpdateDataCache(globaldata *g)
{
	ULONG error = 0, err;
	int i;

	for (i=0; i<g->dc.size; i++)
		if (g->dc.ref[i].dirty && g->dc.ref[i].blocknr)
			if ((err = UpdateSlot (i, g)))
				error = err;
	return error;
}


/* update a data cache slot, and any adjacent blocks.
 * result: errornr, 0 = ok. The dirty flags are only cleared when the
 * write succeeded; on failure the data stays in the cache (still
 * dirty) and g->dirty is set so a retry is scheduled - the write may
 * have been reported successful to the application already.
 */
static ULONG UpdateSlot(int slotnr, globaldata *g)
{
	ULONG blocknr;
	ULONG error;
	int i;

	blocknr = g->dc.ref[slotnr].blocknr;

	/* find out how many adjacent blocks can be written */
	for (i=slotnr; i<g->dc.size; i++)
	{
		if (g->dc.ref[i].blocknr != blocknr++)
			break;
	}

	/* write them */
	error = RawWrite(&g->dc.data[slotnr<<BLOCKSHIFT], i-slotnr, g->dc.ref[slotnr].blocknr, g);
	if (!error)
	{
		while (--i >= slotnr)
			g->dc.ref[i].dirty = 0;
	}
	else
	{
		g->dirty = TRUE;
	}
	return error;
}

/* update cache to reflect blocks read to or written
 * from disk. to be called before disk is accessed.
 */
static void ValidateCache(ULONG blocknr, ULONG numblocks, enum vctype vctype, globaldata *g)
{
	struct reftable *ref = g->dc.ref;
	int i;

	ENTER("ValidateCache");
	for (i=0; i<g->dc.size; i++, ref++)
	{
		if (ref->blocknr >= blocknr && ref->blocknr < blocknr + numblocks)
		{
			if (vctype == read)
			{
				if (ref->dirty)
					UpdateSlot(i, g);
			}
			else    // flush
				ref->blocknr = 0;
		}
	}
}


/**********************************************************************/
/*                           DEVICECOMMANDS                           */
/*                           DEVICECOMMANDS                           */
/*                           DEVICECOMMANDS                           */
/**********************************************************************/


/* DiskRead
**
** Reads 'blocks' complete blocks in a caller supplied buffer.
**
** input : - buffer: buffer for data
**         - blockstoread: number of blocks to read
**         - blocknr: starting block
**       
** global: - disk is used to get request struct
**
** result: errornr, 0=ok
*/
ULONG DiskRead(UBYTE *buffer, ULONG blockstoread, ULONG blocknr, globaldata *g)
{
	SIPTR error;
	ULONG rawerror;
	int slotnr, i;

	DB(Trace(1, "DiskRead", "%ld blocks from %ld firstblock %ld\n",
		 (ULONG)blockstoread, (ULONG)blocknr, g->firstblock));

	if (!blockstoread)
		return 0;
	if (!blocknr || blockstoread > (ULONG)-1 - blocknr)
		return PFS_ERROR_INCONSISTENT;

	if (blockstoread == 1)
	{
		slotnr = CachedRead(blocknr, &error, FALSE, g);
		if (slotnr < 0)
		{
			/* no cache slot available (dirty, unwritable data):
			 * bypass the cache */
			return RawRead(buffer, 1, blocknr, g);
		}
		if (!error)
			memcpy(buffer, &g->dc.data[slotnr<<BLOCKSHIFT], BLOCKSIZE);
		return error;
	}
	ValidateCache(blocknr, blockstoread, read, g);
	rawerror = RawRead(buffer, blockstoread, blocknr, g);
	if (!rawerror)
	{
		struct reftable *ref = g->dc.ref;

		/* overlay any still-dirty cached blocks in the range (their
		 * flush in ValidateCache failed): the cache is newer than the
		 * disk contents just read
		 */
		for (i=0; i<g->dc.size; i++, ref++)
		{
			if (ref->dirty && ref->blocknr >= blocknr &&
				ref->blocknr < blocknr + blockstoread)
			{
				memcpy(buffer + ((ref->blocknr - blocknr)<<BLOCKSHIFT),
					&g->dc.data[i<<BLOCKSHIFT], BLOCKSIZE);
			}
		}
	}
	return rawerror;
}


/* DiskWrite
**
** Writes 'blocks' complete blocks from a buffer.
**
** input : - buffer: the data
**         - blockstowrite: number of blocks to write
**         - blocknr: starting block
**       
** global: - disk is used to get request struct
**
** result: errornr, 0=ok
*/
ULONG DiskWrite(UBYTE *buffer, ULONG blockstowrite, ULONG blocknr, globaldata *g)
{
	LONG slotnr;
	ULONG error = 0;

	DB(Trace(1, "DiskWrite", "%ld blocks from %ld + %ld\n", blockstowrite, blocknr,
			g->firstblock));

	if (!blockstowrite)
		return 0;
	if (!blocknr || blockstowrite > (ULONG)-1 - blocknr)
		return PFS_ERROR_INCONSISTENT;

	if (blockstowrite == 1)
	{
		if (CachedWrite(buffer, blocknr, g) < 0)
		{
			/* no cache slot available: write through directly so the
			 * application gets the real result instead of a fake ok */
			return RawWrite(buffer, 1, blocknr, g);
		}
		return 0;
	}
	ValidateCache(blocknr, blockstowrite, write, g);
	error = RawWrite(buffer, blockstowrite, blocknr, g);

	/* cache last block written */
	if (!error)
	{
		buffer += ((blockstowrite-1)<<BLOCKSHIFT);
		slotnr = CachedWrite(buffer, blocknr+blockstowrite-1, g);
		if (slotnr >= 0)
			g->dc.ref[slotnr].dirty = 0;    // we just wrote it
	}
	return error;
}

/*
 * SCSI direct functions
 */

#if SCSIDIRECT

static BOOL DoSCSICommand(UBYTE *data, ULONG datalen, ULONG minlen, UBYTE *command, UBYTE direction, globaldata *g)
{
	g->scsicmd.scsi_Data = (UWORD *)data;
	g->scsicmd.scsi_Length = datalen;
	g->scsicmd.scsi_Command = command;
	g->scsicmd.scsi_CmdLength = command[0] < 0x20 ? 6 : 10;	/* group 0: 6 bytes, groups 1 and 2: 10 */
	g->scsicmd.scsi_Flags = SCSIF_AUTOSENSE | direction; /* SCSIF_READ or SCSIF_WRITE */
	g->scsicmd.scsi_SenseData = g->sense;
	g->scsicmd.scsi_SenseLength = 18;
	g->scsicmd.scsi_SenseActual = 0;
	g->scsicmd.scsi_Status = 1;
	g->scsicmd.scsi_Actual = 0;

	g->request->iotd_Req.io_Length = sizeof(struct SCSICmd);
	g->request->iotd_Req.io_Data = (APTR)&g->scsicmd;
	g->request->iotd_Req.io_Command = HD_SCSICMD;
	BYTE err = DoIO((struct IORequest *)g->request);
	if (err != 0) {
		g->scsicmd.scsi_Status = 128 + err;
		return FALSE;
	}		
	if (g->scsicmd.scsi_Status || g->scsicmd.scsi_Actual == (ULONG)-1)	/* -1: as in RawReadWrite_TD */
		return FALSE;
	if (minlen > 0 && g->scsicmd.scsi_Actual < minlen) {
		g->scsicmd.scsi_Status = 0xff;
		return FALSE;
	}
	return TRUE;
}

static BOOL BoundsCheck(BOOL write, ULONG blocknr, ULONG blocks, globaldata *g)
{
	if(!(InPartition(blocknr) && InPartition(blocknr+blocks-1)))
	{
		ULONG args[5];
		args[0] = g->tdmode;
		args[1] = blocknr;
		args[2] = blocks;
		args[3] = g->firstblock;
		args[4] = g->lastblock;
		ErrorMsg(write ? AFS_ERROR_WRITE_OUTSIDE : AFS_ERROR_READ_OUTSIDE, args, g);
		return FALSE;
	}
	return TRUE;
}

static BOOL ErrorRequest(BOOL write, ULONG errnum, ULONG blocknr, ULONG blocks, ULONG tried, globaldata *g)
{
	ULONG args[5];
	UBYTE scsierr[1 + 18 * 3 + 1];

	if (g->dc.quiet)
		return FALSE;
	/* Nobody can be asked while the root of a volume that is to be mounted is looked for
	 * (ProbeRootBlock): what a card does not name is tried again at once. Each read is
	 * one block there, a larger one could get the rest from another disk
	 */
	if (!errnum && tried < 4 && g->ErrorMsg == NoErrorMsg && !g->currentvolume)
		return TRUE;
	/* At first nobody is asked: a card can give the blocks with one of the next commands.
	 * A device that names what is wrong has tried it itself: once more is enough.
	 * Not on a floppy: the look drops the track that is not written yet
	 */
	if (!g->trackdisk && tried < (errnum && errnum != TDERR_NotSpecified ? 1 : 4) &&
		g->currentvolume && g->ErrorMsg == _NormalErrorMsg && CheckCurrentVolumeBack(g))
		return !g->newvolumepending;
	scsierr[0] = 0;
	args[0] = g->tdmode;
	args[1] = errnum;
	args[2] = blocknr;
	args[3] = blocks;
	args[4] = (ULONG)scsierr;

	UpdateAndMotorOff(g);

	// Include Sense if Direct SCSI
	if (g->tdmode == ACCESS_DS) {
		UBYTE *p = scsierr;
		*p++ = '\n';
		for (int i = 0; i < g->scsicmd.scsi_SenseLength && i < 18; i++) {
			UBYTE v;
			if (i > 0)
				*p ++= '.';
			v = g->sense[i] >> 4;
			*p++ = v < 10 ? v + '0' : v + 'A' - 10;
			v = g->sense[i] & 15;
			*p++ = v < 10 ? v + '0' : v + 'A' - 10;
			*p = 0;
		}
	}
	
	while ((g->ErrorMsg)(write ? AFS_ERROR_WRITE_ERROR : AFS_ERROR_READ_ERROR, args, 2, g))
	{
		if (CheckCurrentVolumeBack(g))
			return !g->newvolumepending;	/* changed elsewhere: what we know of it is old */
	}
	if (!g->softprotect)
	{
		g->softprotect = 1;
		g->protectkey = ~0;
		g->lasterror = NULL;
	}
	if (g->currentvolume)
		g->currentvolume->numsofterrors++;
	/* perhaps only this error tells that another disk is in the drive; not in the look itself */
	if (g->currentvolume && g->ErrorMsg == _NormalErrorMsg)
		CheckCurrentVolumeBack(g);
	return FALSE;
}

static ULONG RawReadWrite_DS(BOOL write, UBYTE *buffer, ULONG blocks, ULONG blocknr, globaldata *g)
{
	UBYTE cmdbuf[10];
	ULONG transfer, maxtransfer;
	UBYTE *io_buffer;
	ULONG io_blocks, io_blocknr, tried = 0;

	if(blocknr == (ULONG)-1)   // blocknr of uninitialised anode
		return 1;

	blocknr += g->firstblock;
retry:
	if(write && g->softprotect)
		return ERROR_DISK_WRITE_PROTECTED;

	if (!BoundsCheck(write, blocknr, blocks, g))
		return ERROR_SEEK_ERROR;

	/* chop in maxtransfer chunks. maxtransfer is in NATIVE sectors
	 * (the transfer loop below works in native sectors): computing it
	 * in fs blocks made every transfer fail with ERROR_BAD_NUMBER when
	 * MaxTransfer < 8 fs blocks (e.g. 0x4000 with 4K blocks), and
	 * needlessly limited chunks to 1/2^blocklogshift of MaxTransfer.
	 */
	maxtransfer = min(g->maxtransfermax, g->dosenvec->de_MaxTransfer) >> BLOCKNATIVESHIFT;
	maxtransfer = min(65535, maxtransfer); // SCSI READ/WRITE(10) max transfer
	maxtransfer &= ~((1UL << g->blocklogshift) - 1);
	if (!maxtransfer) {
		return ERROR_BAD_NUMBER;
	}
	/* Convert to native blocks in work variables only, so that a retry
	 * restarts from the unmodified arguments (like RawReadWrite_TD does).
	 * Retrying with the loop variables would apply blocklogshift twice
	 * and resume from a half-advanced position.
	 */
	io_buffer = buffer;
	io_blocks = blocks << g->blocklogshift;
	io_blocknr = blocknr << g->blocklogshift;
	while (io_blocks > 0)
	{
		transfer = min(io_blocks, maxtransfer);
		*((UWORD *)&cmdbuf[0]) = write ? 0x2a00 : 0x2800;
		*((ULONG *)&cmdbuf[2]) = io_blocknr;
		*((ULONG *)&cmdbuf[6]) = transfer << 8;
		PROFILE_OFF();
		if (!DoSCSICommand(io_buffer, transfer << BLOCKNATIVESHIFT, 0, cmdbuf, write ? SCSIF_WRITE : SCSIF_READ, g))
		{
			PROFILE_ON();
			if (ErrorRequest(write, g->scsicmd.scsi_Status, io_blocknr, transfer, tried++, g))
				goto retry;
			return ERROR_NOT_A_DOS_DISK;
		}
		PROFILE_ON();
		io_buffer += transfer << BLOCKNATIVESHIFT;
		io_blocks -= transfer;
		io_blocknr += transfer;
	}

	return 0;
}

#endif /* SCSI Direct */

#if TD64

/*
 * Normal commands
 */
	
/* Geometry MUST be loaded!!
*/

static ULONG RawReadWrite_TD(BOOL write, UBYTE *buffer, ULONG blocks, ULONG blocknr, globaldata *g)
{
	struct IOExtTD *request;
	ULONG realblocknr, tried = 0, all = blocks;
	ULONG io_transfer, single = 0, done = 0;	/* so many sectors go one by one; bytes done of this block */

	DB(Trace(1, write ? "RawWrite" : "RawRead", "%ld blocks from %ld + %ld\n", blocks, blocknr, g->firstblock));

	/* Another disk is in the drive, or ours was changed elsewhere (CheckCurrentVolumeBack).
	 * What comes from it is not what this volume has there, and what goes by that would
	 * damage both
	 */
	if (g->newvolumepending && g->currentvolume)
		return ERROR_DEVICE_NOT_MOUNTED;

retry:
#if SCSIDIRECT
	/* "Retry" can have found that only this way works now: past 4 GB the
	 * commands below would reach another block */
	if (g->tdmode == ACCESS_DS)
		return RawReadWrite_DS(write, buffer, blocks, blocknr, g);
#endif

	if(blocknr == (ULONG)-1)   // blocknr of uninitialised anode
		return 1;

	if (write && g->softprotect)
		return ERROR_DISK_WRITE_PROTECTED;

	realblocknr = blocknr + g->firstblock;
	if (!BoundsCheck(write, realblocknr, blocks, g))
		return ERROR_SEEK_ERROR;

	while(blocks > 0)
	{
		io_transfer = min(blocks << BLOCKSHIFT, min(g->maxtransfermax, g->dosenvec->de_MaxTransfer));
		io_transfer &= ~BLOCKSIZEMASK;
		if (!io_transfer) {
			return ERROR_BAD_NUMBER;
		}
		if (single)	/* a card that fails with several sectors can give each of them alone */
			io_transfer = 1 << BLOCKNATIVESHIFT;
		request = g->request;
		request->iotd_Req.io_Command = write ? CMD_WRITE : CMD_READ;
		request->iotd_Req.io_Length  = io_transfer;
		request->iotd_Req.io_Data    = buffer + done;       // bufmemtype ??
		request->iotd_Req.io_Offset  = (realblocknr << BLOCKSHIFT) + done;
		request->iotd_Req.io_Actual  = 0;	/* not every device sets it */
		if (g->tdmode >= ACCESS_TD64) {
			// upper 32 bit of offset
			request->iotd_Req.io_Actual = realblocknr >> (32 - BLOCKSHIFT);
			request->iotd_Req.io_Command = g->tdmode == ACCESS_NSD ? (write ? NSCMD_TD_WRITE64 : NSCMD_TD_READ64) : (write ? TD_WRITE64 : TD_READ64);
		}
		PROFILE_OFF();
		/* the card drivers of Emu68 tell a transfer that failed only with -1 there */
		if (DoIO((struct IORequest*)request) != 0 || request->iotd_Req.io_Actual == (ULONG)-1)
		{
			PROFILE_ON();
			if (g->trackdisk)
			{	/* it writes a track later: what failed can be the one with the blocks in front */
				buffer -= (all - blocks) << BLOCKSHIFT;
				blocknr -= all - blocks;
				blocks = all;
			}
			else if (!single)
				single = io_transfer >> BLOCKNATIVESHIFT;
			if (ErrorRequest(write, request->iotd_Req.io_Error, realblocknr, (io_transfer + BLOCKSIZEMASK) >> BLOCKSHIFT, tried++, g))
				goto retry;
			return ERROR_NOT_A_DOS_DISK;
		}
		PROFILE_ON();
		if (single)
			single--;
		tried = single != 0;	/* the sectors left of that command had their first try in it */
		done += io_transfer;
		if (done < BLOCKSIZE)
			continue;
		/* "Retry" goes on behind this, but not on a floppy */
		buffer += done;
		done >>= BLOCKSHIFT;
		blocks -= done;
		blocknr += done;
		realblocknr += done;
		done = 0;
	}

	return 0;
}

#endif /* TD64 */

ULONG RawRead(UBYTE *buffer, ULONG blocks, ULONG blocknr, globaldata *g)
{
#if TRACKDISK || TD64 || NSD
	return RawReadWrite_TD(FALSE, buffer, blocks, blocknr, g);
#else
	return RawReadWrite_DS(FALSE, buffer, blocks, blocknr, g);
#endif
}

ULONG RawWrite(UBYTE *buffer, ULONG blocks, ULONG blocknr, globaldata *g)
{
#if TRACKDISK || TD64 || NSD
	return RawReadWrite_TD(TRUE, buffer, blocks, blocknr, g);
#else
	return RawReadWrite_DS(TRUE, buffer, blocks, blocknr, g);
#endif
}

#if ACCESS_DETECT

#if DETECTDEBUG
static CONST UBYTE ACCESS_DEBUG1[] = "%s:%ld\nfirstblock=%ld\nlastblock=%ld\nblockshift=%ld/%ld\nblocksize=%ld/%ld\ninside4G=%ld";
static CONST UBYTE ACCESS_DEBUG2[] = "Test %ld = %ld";
static CONST UBYTE ACCESS_DEBUG3[] = "SCSI Read Capacity = %ld, Lastblock = %ld";
static CONST UBYTE ACCESS_DEBUG_TD64_1[] = "TD64 empty access check: %ld";
#endif

static void fillbuffer(UBYTE *buffer, UBYTE data, globaldata *g)
{
	memset (buffer, data + 1, BLOCKSIZE);
}
/* Check if at least one byte has changed */
static BOOL testbuffer(UBYTE *buffer, UBYTE data, globaldata *g)
{
	ULONG cnt;
	
	for (cnt = 0; cnt < BLOCKSIZE; cnt++) {
		if (buffer[cnt] != data + 1)
			return TRUE;
	}
	return FALSE;
}

#if SCSIDIRECT

struct SCSIInquiry
{
	UBYTE sci_Status;
	UBYTE sci_Modification;
	UBYTE sci_Version;
	UBYTE sci_Format;
	UBYTE sci_AdditionalBytes;
	UBYTE sci_reserved2[2];
	UBYTE sci_Flags;
	UBYTE sci_Provider[8];
	UBYTE sci_Product[16];
	UBYTE sci_ProdVersion[4];
	UBYTE sci_Date[8];
	UBYTE sci_Comment[12];
};

struct SCSICapacity
{
	ULONG scc_Block;
	ULONG scc_BlockLength;
};

struct RigidDiskPage
{
	UBYTE rgp_PageCode;
	UBYTE rgp_PageLength;
	UBYTE rgp_NumberOfCylinders[3];
	UBYTE rgp_NumberOfHeads;
	UBYTE rgp_StartPrecomp[3];
	UBYTE rgp_StartReducedWrite[3];
	UWORD rgp_StepRate;
	UBYTE rgp_LandingZone[3];
	UBYTE rgp_RPL;
	UBYTE rgp_RotationalOffset;
	UBYTE rgp_reserved;
	UWORD rgp_RotationRate;
};

struct SCSIPageHeader
{
	UBYTE   spch_ModeDataLength;
	UBYTE   spch_MediumType;
	UBYTE   spch_DeviceSpecific;
	UBYTE   spch_BlockDescriptorLength;
};

struct SCSIBlockDescriptor
{
	ULONG scbd_NumberOfBlocks;
	ULONG scbd_BlockLength;
};

/* Simulate TD_GETGEOMETRY using SCSI commands */
BOOL get_scsi_geometry(globaldata *g)
{
	UBYTE buffer[256];
	UBYTE cmdbuf[10] = { 0 };
	struct SCSIInquiry *inq;
	struct DriveGeometry *geom = g->geom;
	ULONG *env = (ULONG *)g->dosenvec;

	memset(geom, 0, sizeof(struct DriveGeometry));

	geom->dg_BufMemType = env[DE_MEMBUFTYPE];
	
	// TUR
	if (!DoSCSICommand(buffer, 0, 0, cmdbuf, SCSIF_READ, g))
		return FALSE;

	// INQUIRY
	cmdbuf[0] = 0x12;
	cmdbuf[4] = sizeof(struct SCSIInquiry);
	if (!DoSCSICommand(buffer, cmdbuf[4], 2, cmdbuf, SCSIF_READ, g))
		return FALSE;
	inq = (struct SCSIInquiry*)buffer;
	// check whether this device is connected
	if ((inq->sci_Status >> 5) == 0) {
		UBYTE cl = inq->sci_Status & 31;
		// test the device class
		if (cl != 0 && cl != 4 && cl != 5 && cl != 7)
			return FALSE;
		geom->dg_DeviceType = cl;
	}
	geom->dg_Flags = (inq->sci_Modification & 0x80) ? 1 : 0; // removable?

	// MODE SENSE
	cmdbuf[0] = 0x1a;
	cmdbuf[2] = 0x3f; // current values, all pages
	cmdbuf[4] = 254;
	if (DoSCSICommand(buffer, cmdbuf[4], sizeof(struct SCSIPageHeader) + sizeof(struct SCSIBlockDescriptor), cmdbuf, SCSIF_READ, g)) {
		struct SCSIPageHeader *ph = (struct SCSIPageHeader*)buffer;
		if (ph->spch_BlockDescriptorLength >= sizeof(struct SCSIBlockDescriptor) && ph->spch_ModeDataLength >= sizeof(struct SCSIPageHeader) - 1) {
			struct SCSIBlockDescriptor *bd = (struct SCSIBlockDescriptor*)(ph + 1);
			ULONG blocks = bd->scbd_NumberOfBlocks & 0x00ffffff;
			if (blocks != 0x00ffffff)
				geom->dg_TotalSectors = blocks;
			geom->dg_SectorSize = bd->scbd_BlockLength & 0x00ffffff;
		}
	}

	// READ_CAPACITY
	memset(cmdbuf, 0, sizeof(cmdbuf));
	cmdbuf[0] = 0x25;
	if (DoSCSICommand(buffer, 8, sizeof(struct SCSICapacity), cmdbuf, SCSIF_READ, g)) {
		struct SCSICapacity *scc = (struct SCSICapacity*)buffer;
		geom->dg_SectorSize = scc->scc_BlockLength ? scc->scc_BlockLength : 512;
		if (scc->scc_Block + 1 != 0)
			geom->dg_TotalSectors = scc->scc_Block + 1;
	}
	
	if (!geom->dg_TotalSectors || !geom->dg_SectorSize)
		return FALSE;

	// MODE SENSE
	cmdbuf[0] = 0x1a;
	cmdbuf[1] = 0x08; // DBD
	cmdbuf[2] = 0x04; // rigid drive geometry
	cmdbuf[4] = 254;
	memset(buffer, 0, sizeof(struct SCSIPageHeader) + sizeof(struct RigidDiskPage));
	if (DoSCSICommand(buffer, cmdbuf[4], sizeof(struct SCSIPageHeader) + 2 + 4, cmdbuf, SCSIF_READ, g)) {
		struct SCSIPageHeader *ph = (struct SCSIPageHeader*)buffer;
		struct RigidDiskPage *rdp = (struct RigidDiskPage*)(buffer + sizeof(struct SCSIPageHeader));
		if (ph->spch_ModeDataLength >= sizeof(struct SCSIPageHeader) + 2 + 4 - 1 && ph->spch_BlockDescriptorLength == 0 && (rdp->rgp_PageCode & 0x3f) == 4 && rdp->rgp_PageLength >= 5 - 1) {
			ULONG cylhead = *((ULONG*)(&rdp->rgp_NumberOfCylinders[0]));
			geom->dg_Heads = cylhead & 255;
			geom->dg_Cylinders = cylhead >> 8;
		}
	}

	if (!geom->dg_Cylinders) {
		// try to guessimate some reasonable numbers
		UWORD c;
		ULONG cylsecs;
		for (c = 16; c > 0; c--) {
			geom->dg_Heads = c;
			cylsecs = geom->dg_TotalSectors / c;
			if ((geom->dg_TotalSectors % c) == 0)
				break;
		}
		for (c = 256; c > 0; c--) {
			geom->dg_Cylinders = c;
			if ((cylsecs % c) == 0)
				break;
		}
	}

	// compute now the remaining data
	geom->dg_TrackSectors =  geom->dg_TotalSectors / (geom->dg_Cylinders && geom->dg_Heads ? geom->dg_Cylinders * geom->dg_Heads : 1);
	geom->dg_CylSectors = geom->dg_TotalSectors / (geom->dg_Cylinders ? geom->dg_Cylinders : 1);
	
	return TRUE;
}

static BOOL testread_ds2(UBYTE *buffer, globaldata *g)
{
	UBYTE cmdbuf[10];
	UBYTE cnt;

#if DETECTDEBUG
	DebugPutStr("testread_ds\n");
#endif

	for (cnt = 0; cnt < 2; cnt++) {
		ULONG capacity;

		fillbuffer(buffer, 0xfe, g);

		*((UWORD *)&cmdbuf[0]) = 0;
		*((ULONG *)&cmdbuf[2]) = 0;
		*((ULONG *)&cmdbuf[6]) = 0;
		if (!DoSCSICommand(buffer, 0, 0, cmdbuf, SCSIF_READ, g)) {
#if DETECTDEBUG
			DebugPutStr("DoSCSICommand TUR failed\n");
#endif
			return FALSE;
		}

		/* Read Capacity */
		*((UWORD *)&cmdbuf[0]) = 0x2500;
		if (!DoSCSICommand(buffer, sizeof(struct SCSICapacity), sizeof(struct SCSICapacity), cmdbuf, SCSIF_READ, g)) {
#if DETECTDEBUG
			DebugPutStr("DoSCSICommand Read Capacity failed\n");
#endif
			return FALSE;
		}
		capacity = *((ULONG*)buffer);

#if DETECTDEBUG
		ULONG args[2];
		args[0] = capacity;
		args[1] = g->lastblocknative + (1 << g->blocklogshift);
		g->ErrorMsg = _NormalErrorMsg;
		(g->ErrorMsg)(ACCESS_DEBUG3, args, 1, g);
#endif

		if (g->lastblocknative > capacity) {
#if DETECTDEBUG
			DebugPutStr("DoSCSICommand capacity smaller than last block\n");
#endif
			return FALSE;
		}
		fillbuffer(buffer, cnt, g);
		/* Read(10) */
		*((UWORD *)&cmdbuf[0]) = 0x2800;
		*((ULONG *)&cmdbuf[2]) = g->lastblock << g->blocklogshift;
		*((ULONG *)&cmdbuf[6]) = 1 << (8 + g->blocklogshift);
		if (!DoSCSICommand(buffer, BLOCKSIZE, BLOCKSIZE, cmdbuf, SCSIF_READ, g)) {
#if DETECTDEBUG
			DebugPutStr("DoSCSICommand Read(10) failed\n");
#endif
			return FALSE;
		}
		if (testbuffer(buffer, cnt, g)) {
#if DETECTDEBUG
			DebugPutStr("ok\n");
#endif
			return TRUE;
		}
	}
#if DETECTDEBUG
	DebugPutStr("testbuffer fail\n");
#endif
	return FALSE;
}
#endif

static BOOL testread_ds(UBYTE *buffer, globaldata *g)
{
	BOOL ok;
	
	ok = testread_ds2(buffer, g);
#if DETECTDEBUG
	ULONG args[2];
	args[0] = g->tdmode;
	args[1] = ok;
	g->ErrorMsg = _NormalErrorMsg;
	(g->ErrorMsg)(ACCESS_DEBUG2, args, 1, g);
#endif
	return ok;
}

static BOOL testread_td2(UBYTE *buffer, globaldata *g)
{
	struct IOExtTD *io = g->request;
	UBYTE cnt;

#if NSD
	if (g->tdmode == ACCESS_NSD) {
    	struct NSDeviceQueryResult nsdqr;
    	UWORD *cmdcheck;
		nsdqr.SizeAvailable  = 0;
		nsdqr.DevQueryFormat = 0;
		io->iotd_Req.io_Command = NSCMD_DEVICEQUERY;
		io->iotd_Req.io_Length  = sizeof(nsdqr);
		io->iotd_Req.io_Data    = (APTR)&nsdqr;
		if (DoIO((struct IORequest*)io) != 0)
			return FALSE;
		if (!((io->iotd_Req.io_Actual >= 16) && (io->iotd_Req.io_Actual <= sizeof(nsdqr)) && (nsdqr.SizeAvailable == io->iotd_Req.io_Actual)))
    		return FALSE;
		if(nsdqr.DeviceType != NSDEVTYPE_TRACKDISK)
			return FALSE;
		for(cmdcheck = nsdqr.SupportedCommands; *cmdcheck; cmdcheck++) {
			if(*cmdcheck == NSCMD_TD_READ64)
				break;
		}
		if (*cmdcheck == 0)
			return FALSE;
	}
#endif

#if TD64
	if (g->tdmode == ACCESS_TD64) {
		BYTE err;
		io->iotd_Req.io_Command = TD_READ64;
		io->iotd_Req.io_Length = 0;
		io->iotd_Req.io_Data = 0;
		io->iotd_Req.io_Offset = 0;
		io->iotd_Req.io_Actual = 0;
		err = DoIO((struct IORequest*)io);
		if (err != 0 && err != IOERR_BADLENGTH && err != IOERR_BADADDRESS) {
#if DETECTDEBUG
			ULONG args[1];
			args[0] = (LONG)err;
			g->ErrorMsg = _NormalErrorMsg;
			(g->ErrorMsg)(ACCESS_DEBUG_TD64_1, args, 1, g);
#endif
			return FALSE;
		}
	}
#endif

	for (cnt = 0; cnt < 2; cnt++) {
		ULONG lastblock = g->lastblock << g->blocklogshift;
		fillbuffer(buffer, cnt, g);
		io->iotd_Req.io_Command = CMD_READ;
		io->iotd_Req.io_Length  = BLOCKSIZE;
		io->iotd_Req.io_Data    = buffer;
		io->iotd_Req.io_Offset  = lastblock << BLOCKNATIVESHIFT;
		io->iotd_Req.io_Actual  = 0;
		if (g->tdmode >= ACCESS_TD64) {
			io->iotd_Req.io_Actual  = lastblock >> (32 - BLOCKNATIVESHIFT);
			io->iotd_Req.io_Command = g->tdmode == ACCESS_NSD ? NSCMD_TD_READ64 : TD_READ64;
		}
		if (DoIO((struct IORequest*)io) != 0)
			return FALSE;
		if (io->iotd_Req.io_Actual != BLOCKSIZE)
			return FALSE;
		if (testbuffer(buffer, cnt, g))
			return TRUE;
	}
	return FALSE;
}

static BOOL testread_td(UBYTE *buffer, globaldata *g)
{
	BOOL ok;

#if DETECTDEBUG
	DebugPutHex("testread_td mode=", g->tdmode);
#endif
	ok = testread_td2(buffer, g);

#if DETECTDEBUG
	ULONG args[3];
	args[0] = g->tdmode;
	args[1] = ok;
	g->ErrorMsg = _NormalErrorMsg;
	(g->ErrorMsg)(ACCESS_DEBUG2, args, 1, g);
#endif

#if DETECTDEBUG
	DebugPutHex("testread_td ret=", ok);
#endif
	return ok;
}
	
BOOL detectaccessmode(UBYTE *buffer, globaldata *g)
{
	UBYTE name[256];
	BOOL inside4G = g->lastblocknative < (0x80000000ul >> (BLOCKNATIVESHIFT - 1));
	ULONG *env = (ULONG *)g->dosenvec;
	BOOL disableNSD = (env[DE_INTERLEAVE] & DEF_DISABLENSD) != 0;
	BOOL forceDS = (env[DE_INTERLEAVE] & DEF_SCSIDIRECT) != 0;

	BCPLtoCString(name, sizeof(name), (UBYTE *)BADDR(g->startup->fssm_Device));

#if DETECTDEBUG
	ULONG args[10];
	args[0] = (ULONG)name;
	args[1] = g->startup->fssm_Unit;
	args[2] = g->firstblocknative;
	args[3] = g->lastblocknative;
	args[4] = BLOCKNATIVESHIFT;
	args[5] = BLOCKSHIFT;
	args[6] = BLOCKNATIVESIZE;
	args[7] = BLOCKSIZE;
	args[8] = inside4G;
	g->ErrorMsg = _NormalErrorMsg;
	(g->ErrorMsg)(ACCESS_DEBUG1, args, 1, g);

	DebugPutHex("firstblock", g->firstblocknative);
	DebugPutHex("lastblock", g->lastblocknative);
	DebugPutHex("inside4G", inside4G);
	DebugPutHex("maxtransfer", g->maxtransfermax);
#endif

#if SCSIDIRECT
	/* if dostype = PDSx, test Direct SCSI first and always use it if test succeeded */
	if ((g->dosenvec->de_DosType & 0xffffff00) == 0x50445300 || forceDS) {
		g->tdmode = ACCESS_DS;
		if (forceDS)
			return TRUE;
		if (testread_ds(buffer, g))
			return TRUE;
	}
#endif

	if (g->lastblock < 262144) {
		/* Don't bother with tests if small enough (<128M) */
		g->tdmode = ACCESS_STD;
		return TRUE;
	}

	if (inside4G) {
		/* inside first 4G? Try standard CMD_READ first. */
		g->tdmode = ACCESS_STD;
		if (testread_td(buffer, g))
			return TRUE;
#if SCSIDIRECT
		g->tdmode = ACCESS_DS;
		/* It failed, we may have 1G limit A590 pre-7.0 ROM or CDTV SCSI, try DS */
		if (testread_ds(buffer, g))
			return TRUE;
#endif
	}
	/* outside of first 4G, must use TD64, NSD or DS */
#if NSD
	if (!disableNSD) {
		g->tdmode = ACCESS_NSD;
		if (testread_td(buffer, g))
			return TRUE;
	}
#endif
#if TD64
	g->tdmode = ACCESS_TD64;
	if (testread_td(buffer, g))
		return TRUE;
#endif
#if SCSIDIRECT
	g->tdmode = ACCESS_DS;
	if (testread_ds(buffer, g))
		return TRUE;
#endif

#if DETECTDEBUG
	args[0] = -1;
	args[1] = 0;
	g->ErrorMsg = _NormalErrorMsg;
	(g->ErrorMsg)(ACCESS_DEBUG2, args, 1, g);
#endif

	if (inside4G) {
		ULONG args[3];
		/* Both failed. Panic! */
		args[0] = g->lastblocknative;
		args[1] = (ULONG)name;
		args[2] = g->startup->fssm_Unit;
		g->ErrorMsg = _NormalErrorMsg;
		(g->ErrorMsg)(AFS_ERROR_32BIT_ACCESS_ERROR, args, 1, g);
	}

	g->tdmode = ACCESS_STD;
	return FALSE;
}
#endif

/*************************************************************************/

/* The drive stores what it still holds in its cache. Until then it may store
 * the writes in any order.
 */
void FlushDrive(globaldata *g)
{
	g->request->iotd_Req.io_Command = CMD_UPDATE;
	DoIO((struct IORequest *)g->request);
}

void UpdateAndMotorOff(globaldata *g)
{
	struct IOExtTD *request = g->request;

	FlushDrive(g);

	request->iotd_Req.io_Command = TD_MOTOR;
	request->iotd_Req.io_Length  = 0;
	DoIO((struct IORequest*)request);
}
