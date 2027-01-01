/* $Id: standardscan.c 49096 2014-07-01 18:48:17Z twilen $
 * $Log: standardscan.c $
 * Revision 2.10  1999/09/11  16:45:50  Michiel
 * Versie 1.5 with Unformat and Repair nodos
 *
 * Revision 2.9  1999/09/10  22:14:49  Michiel
 * Bugfixes etc (1.4)
 *
 * Revision 2.8  1999/08/01  10:48:21  Michiel
 * less verbose
 *
 * Revision 2.7  1999/05/28  05:07:33  Michiel
 * Fixed bug occuring on empty directory blocks
 * Added rbl.always fix; improved rbl.disksize fix
 * Reduced cachesize
 *
 * Revision 2.6  1999/05/17  10:32:39  Michiel
 * long filename support, verbose fixes
 *
 * Revision 2.5  1999/05/17  09:27:11  Michiel
 * fixed logfile bug
 * made verbose less verbose
 *
 * Revision 2.4  1999/05/07  16:49:00  Michiel
 * bugfixes etc
 *
 * Revision 2.3  1999/05/04  17:59:09  Michiel
 * check mode, logfile, search rootblock implemented
 * bugfixes
 *
 * Revision 2.1  1999/04/30  12:17:58  Michiel
 * Accepts OK disks, bitmapfix and hardlink fix works
 *
 * Revision 1.2  1999/04/22  15:23:50  Michiel
 * compiled
 *
 * Revision 1.1  1999/04/19  22:16:53  Michiel
 * Initial revision
 *
 */

#include <exec/types.h>
#include <exec/ports.h>
#include <devices/trackdisk.h>
#include <libraries/asl.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdarg.h>
#include <proto/asl.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include "pfs3.h"
#include "doctor.h"

long __stack = 30*1024;
extern void __stkinit(void);
void (*const __stkinit_ref)(void) = __stkinit;	/* without it libnix ignores __stack */

/**************************************
 * Globals
 **************************************/

/* a file whose blocks are not what its size asks for (CutFile) */
struct longfile
{
	struct longfile *next;
	uint32 anodenr;			/* its head anode */
	uint32 blocks;			/* it can have at most */
	uint32 need;			/* that its size says */
	bool waits;				/* for the end of the pass, once */
	bool keeps;				/* all it has, in this pass (LinksWait) */
	bool gone;				/* not even its first anode is its own, or it cannot be written */
};

/* an older copy of a block of a directory */
struct dircopy
{
	struct dircopy *next;		/* the newest first */
	uint32 blocknr, datestamp;
	uint32 anodenr;			/* of the directory */
};

/* a directory that lost a block or entries (RestoreDirs) */
struct lostdir
{
	struct lostdir *next;
	uint32 anodenr, parent;		/* its anode and that of the directory it is in */
	bool waits;				/* for the end of the pass, once */
	bool older;				/* got a copy: its entries can be older than their files */
};

/* an object that two entries name (NewerWaits) */
struct twice
{
	struct twice *next;
	uint32 anodenr, datestamp;	/* the date of the newest block with an entry that came too late */
	int pass;				/* in which that one waited */
};

/* a hard link that is not in the chain of its object (ChainLinks) */
struct stray
{
	struct stray *next;
	uint32 link, object;
};

struct
{
	/* state flags */
	uint32 flags;			/* internal flags */
	uint32 opties;			/* options */
	int pass, lastpass;
	BOOL verbose;
	BOOL unformat;
	BOOL info;

	enum {syntax, resbitmap, mainbitmap, anodebitmap, finished} stage;

	struct twice *twice;
	struct twice *blocks;		/* the same for data blocks that two files have (OthersBlock) */
	struct stray *strays;
	struct longfile *longfiles;	/* those that wait come first */
	struct lostdir *lostdirs;
	bitmapblock_t *committed;	/* the reserved bitmap as REPAIR found it (WasFree) */
	uint32 nbits;			/* its size, 0 without one */
	uint32 *newest;			/* dates of the blocks that index blocks name (NewestChild) */
	c_bitmapblock_t bitmap;		/* the block of the main bitmap read last (DataWasFree) */
	uint32 bitmapnr;
	bool bitmapsays;		/* it is as it was then (DataOfToday) */
	bool links;				/* some wait (LinksWait) */
	uint32 treedir;			/* the directory with the object of the last link that had one in this pass */
	bitmap_t *owned;		/* the anodes that somebody had in the pass before (SettleLinks) */
	uint32 empty;			/* the anode at which the search for an empty one goes on */
	bitmap_t *behind;		/* the anodes that others go on with (Behind), for RestoreDirs */
	bool newroot;			/* the root directory lost all it had, and got an empty block */
	uint32 deleting;		/* the anode of a file whose blocks were being freed when the power went, 0 without one */
	bool shorter;			/* only those at its end: the file stays (Behind) */
	canode_t cut;			/* its last piece as it was: REPAIR frees the end of it (SharedBlock) */
	char recovered[24];		/* the name of the directory for what lost its name (Recover) */
	int recoveries;			/* passes at the end of which something got a name there */
	bool settled;			/* a pass ended with nothing more to come back */
} ss;

volume_t volume;
char bericht[256];
rootblock_t *rbl= NULL;
c_extensionblock_t rext = { 0 };
bool redosyntax;
bool aborting = 0;
jmp_buf giveup;

/* indexed directories of the last directory check (PFS\3) */
static struct
{
	bool done;
	uint32 multi, indexed, toolarge, errors;
} ixstats;

/* state of a directory of more blocks */
#define IXS_INDEXED 0
#define IXS_NONE 1
#define IXS_TOOLARGE 2
#define IXS_ERROR 3

static const char *optnames[] = {
	"HARDDISK", "SPLITTED_ANODES", "DIR_EXTENSION", "DELDIR", "SIZEFIELD", "EXTENSION",
	"DATESTAMP", "SUPERINDEX", "SUPERDELDIR", "EXTROVING", "LONGFN", "LARGEFILE",
	"STORED_GEOM", "INDEXING"
};

/**************************************
 * Protos
 **************************************/

static error_t mainStandardScan(uint32 flags);
static error_t exitStandardScan(error_t error);
static error_t ss_CheckDirTree(void);
static error_t vol_CheckBlockNr(ULONG *blocknr);
static error_t GetRootBlock(void);
static error_t CheckRootBlock(void);
static void RenewIndex(uint16 bloktype, uint32 bloknr, uint32 seqnr);
static rootblock_t *ReadRootCluster(uint32 *nbits);
static error_t GetRext(void);
static error_t RepairBootBlock(void);
static error_t RepairDeldir(void);
static bool dd_CheckBlock(uint32 bloknr, int seqnr);
static error_t RepairDirTree(void);
static error_t RepairDir(struct direntry *de, c_dirblock_t *parent);
static error_t CheckIndex(uint32 mainanodenr);
static void RelinkIndex(uint32 mainanodenr);
static void CountIndex(uint32 blocks, int state);
static void ShowDiskOptions(void);
static void ShowVolumeInfo(void);
static void ShowIndexStats(void);
static error_t RepairDirBlock(uint32 bloknr, uint32 anodenr, uint32 parent);
static error_t RepairDirEntry(struct direntry *de, c_dirblock_t *dirblk);
static error_t RepairFile(struct direntry *de, c_dirblock_t *parent);
static error_t RepairHardLink(struct direntry *de, c_dirblock_t *dirblok);
static error_t RepairSoftLink(struct direntry *de, c_dirblock_t *dirblok);
static error_t RepairRollover(struct direntry *de, c_dirblock_t *dirblok);
static error_t RemoveDirEntry(struct direntry *de, c_dirblock_t *dirblk);
static error_t DeleteAnode(uint32 anodechain, uint32 node);
static error_t GetExtraFields(struct extrafields *extrafields, struct direntry *de);
static error_t SetExtraFields(struct extrafields *extrafields, struct direntry *from, c_dirblock_t *dirblk);
static error_t RepairLinkChain(struct direntry *de, c_dirblock_t *dirblk);
static error_t CheckAnode(canode_t *anode, uint32 nr, bool fix);
static uint32 MaxAnodeChain(void);
static uint32 ChainLoopEnd(uint32 head);
static bool OnlyIdLost(uint16 id, uint32 datestamp);
static error_t RepairAnodeTree(void);
static error_t RepairBitmapTree(void);
static error_t InitReservedBitmap(void);
static error_t InitAnodeBitmap(void);
static error_t InitMainBitmap(void);
static error_t RepairReservedBitmap(bool all);
static error_t RepairMainBitmap(void);
static error_t RepairAnodeBitmap(void);
enum nameless { LOST_NOTHING, LOST_BLOCK, LOST_DATA, LOST_DIR };	/* LOST_BLOCK: of a directory, not its first */
static enum nameless Nameless(canode_t *node);
static bool SharedBlock(canode_t *node);
static bool AnodeBlockMissing(uint32 seqnr);
static error_t MainBlockUsed(uint32 bloknr);
static bool Main32Used(uint32 bloknr);
static error_t AnodeUsed(uint32 bloknr);
static error_t bg_ItemUsed(bitmap_t *bm, uint32 nr);
static bool FilesAnode(canode_t *node);
static bool OfFile(canode_t *node);
static BOOL IsAnodeUsed(uint32 nr);
static uint32 SoundChain(uint32 anodenr, uint32 own, c_dirblock_t *blk, canode_t *last, uint32 *stop);
static bool CutFile(struct direntry *de, struct extrafields *extra, c_dirblock_t *parent);
static void CutLongFiles(void);
static bool RestoreDirs(bool orphans);
static bool SettleLinks(void);
static bitmap_t *Behind(int *most);
static uint32 NewDirBlock(uint32 dir, uint32 parent, struct direntry *de);
static void ChainLinks(void);
static bool DirEntryFits(struct direntry *de, c_dirblock_t *blk, int room);
static bool DirFound(uint32 dir, uint32 parent);
static bool CutChain(struct direntry *de, c_dirblock_t *parent, canode_t *last, uint32 blocks);
static bool SetBlocks(struct direntry *de, struct extrafields *extra, c_dirblock_t *parent, uint32 blocks);
static uint32 vol_SearchFileSystem(void);
static bitmap_t *bg_InitBitmap(uint32 start, uint32 stop, uint32 step);
static void bg_KillBitmap(bitmap_t **bm);
static BOOL bg_IsItemUsed(bitmap_t *bm, uint32 nr);
int SearchInDir(uint32 diranodenr, uint32 target);
static struct direntry *FindInDir(uint32 diranodenr, uint32 target, c_dirblock_t *dirblk, bitmap_t *all);
static void AddExtraFields(struct direntry *direntry, struct extrafields *extra);
static void RequestMountFile(void);
static error_t BuildRootBlock_hub(void);

/**************************************
 * Break function  					L1
 **************************************/

/* Takes the place of the C library's __chkabort, which ends the program at
 * once: the volume would stay inhibited and the cached repairs unwritten.
 * CTRL-C ends the scan at the next safe place, and is too late once
 * something was fixed.
 */
#ifdef __SASC
__regargs
#else
__stdargs		/* as stdio.h declares it */
#endif
void __chkabort(void)
{
	if ((SetSignal(0L, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) && !stats.errorsfixed)
		aborting = true;
}

/* blocks a file of this size takes */
static ULONG FileBlocks(ULONG low, ULONG high)
{
	ULONG oldlow = low;

	low += volume.blocksize - 1;
	if (low < oldlow)
		high++;
	return (low >> volume.blockshift) | (high << (32 - volume.blockshift));
}

static BOOL FileSizeCheck(ULONG low, ULONG high, ULONG numblocks)
{
	return FileBlocks(low, high) == numblocks;
}

/**************************************
 * StandardScan						L1
 **************************************/

// public interface
error_t StandardScan(uint32 opties)
{
	uint32 flags;
	error_t error;

	aborting = 0;
	memset(&ss, 0, sizeof(ss));
	opties = opties;

	flags = opties;
	if (opties & (SSF_CHECK|SSF_FIX))
		flags |= SSF_GEN_BMMASK;

	/* init stats */
	memset(&stats, 0, sizeof(stats));
	if ((error = setjmp(giveup)))
	{
		/* CloseVolume frees what the scan had; its lists and pointers are
		 * half changed here */
		volume.showmsg("ABORTED\n");
		return error;
	}
	memset(&ixstats, 0, sizeof(ixstats));
	return mainStandardScan(flags);
}

/* Do the bootblock and the RDB both name one other filesystem? It was formatted over this volume
 * then, and has files of today: what is left of PFS behind it is not repaired.
 */
static bool OtherVolume(void)
{
	bootblock_t *bootbl = pfscalloc(1, volume.blocksize);
	ULONG type = c_GetBlock((uint8 *)bootbl, BOOTBLOCK + volume.firstblock, volume.blocksize) ? 0 : bootbl->disktype >> 8;

	pfsfree(bootbl);
	return type && type != ID_PFS_DISK >> 8 && type == volume.dosenvec->de_DosType >> 8;
}

// core standardscan
static error_t mainStandardScan(uint32 flags)
{
	rootblock_t *lrb;
	error_t error;

	volume.showmsg("Initializing\n");
	ss.flags = flags;
	ss.stage = syntax;
	ss.pass = stats.pass = 1;
	ss.lastpass = MAX_PASS;
	ss.verbose = (flags & SSF_VERBOSE) != 0;
	ss.unformat = (flags & SSF_UNFORMAT) != 0;
	ss.info = (flags & SSF_INFO) != 0;

	InitFullScan();

	if (mode != check && mode != info && OtherVolume())
	{
		adderror("Bootblock has wrong ID");
		return exitStandardScan(e_rbl_not_found);
	}

	/* unformat .. */
	if (ss.unformat)
	{
		mode = repair; 		// !! niet really correct !! fix this
		volume.showmsg("Unformatting...\n");
		rbl = pfscalloc(1, MAXRESBLOCKSIZE);
		if ((error = BuildRootBlock_hub()) || aborting)
			return exitStandardScan(error);
	}

	/* read rootblock */
	volume.status(0, "rootblock", 100);
	if ((error = GetRootBlock()) || aborting)
		return exitStandardScan(error);

	volume.progress(0, 40);
	if ((error = RepairBootBlock()) || aborting)
		return exitStandardScan(error);

	/* after the rootblock and bootblock the boundaries of the partition are known
	 */

	if (mode == repair && (lrb = ReadRootCluster(&ss.nbits)))
		ss.committed = (bitmapblock_t *)(lrb + 1);

	/* read rootblockextension */
	volume.progress(0, 30);
	rext.data = pfscalloc(1, SIZEOF_RESBLOCK);
	rext.mode = check;
	if ((error = GetRext()) || aborting)
		return exitStandardScan(error);

	GetPFS2Revision(bericht);
	volume.showmsg("Disk formatted with ");
	volume.showmsg("%s", bericht);
	volume.showmsg("\n");
	ShowVolumeInfo();

	if (ss.info) {
		exitStandardScan(e_none);
		return e_none;
	}

	/* stage 1 */
	volume.progress(0, 30);
	while (ss.stage != finished && ss.pass < ss.lastpass)
	{
		stats.pass = ss.pass;
		sprintf(bericht, "Starting pass %ld\n", (long)ss.pass);
		volume.showmsg("%s", bericht);
		volume.updatestats();
		if ((mode == check  || mode == info) && stats.numerrors > 0)
			break;
		error = ss_CheckDirTree();
		if ((error != e_none) || aborting)
			return exitStandardScan(error);
		if (mode == check || mode == info)
			break;
		ss.pass++;
		/* what was fixed is checked once more */
		if (ss.stage == finished && stats.passfixed && ss.pass < ss.lastpass)
			ss.stage = syntax;
	}

	ShowIndexStats();

	if (ss.stage != finished)
		/* one pass is all CHECK does */
		return exitStandardScan(mode == repair ? e_max_pass_exceeded : e_none);

	volume.status(0, "finishing up", 2);
	volume.progress(0, 1);
	/* the handler of another machine that still has this volume in memory tells
	 * by another rootblock that it changed
	 */
	if (stats.errorsfixed)
	{
		rbl->datestamp++;
		c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
	}
	exitStandardScan(e_none);
	volume.progress(0, 1);
	return e_none;
}

static error_t exitStandardScan(error_t error)
{
	UpdateCache();

	if (rbl)
	{
		pfsfree(rbl);
		rbl = NULL;
	}
	
	if (rext.mode == check)
		pfsfree (rext.data);
	rext.data = NULL;

	KillReservedBitmap();
	KillAnodeBitmap();
	KillMainBitmap();
	ExitFullScan();

	if ((error != e_none) || aborting)
		volume.showmsg("ABORTED\n");
	else if (ss.unformat)
	{
		volume.askuser(
			"Disk has been unformatted. Unformatting can\n"
			"cause problems later. Therefor we recommend\n"
			"to format this partition after backing up  \n"
			"all data\n", "OK", NULL); 
	}
	return error;
}


/* main loop: check the partition defined by the rootblock and
 * rext (rootblock extension)
 */
static error_t ss_CheckDirTree(void)
{
	error_t error;
	int newpassneeded = 0;

	clearstats();
	redosyntax = false;
	ss.links = false;
	ss.treedir = 0;
	switch (ss.stage)
	{
		case syntax:
		case resbitmap:

			/* initialize reserved bitmap generation */
			if (ss.flags & SSF_GEN_RESBITMAP)
				if ((error = InitReservedBitmap()))
					return error;

			if (rext.mode == check)
				if ((error = ResBlockUsed(rext.blocknr)))
					return error;

			/* anode blok tree */
			/* if anodeindexblok faulty --> create (using DiskScan) */
			if ((error = RepairAnodeTree()) || aborting)
				return error;

			/* bitmap */
			/* check syntax bitmap tree
			 * if block faulty --> create, kill bitmap, ss_makebm = false
			 * and continue */
			if ((error = RepairBitmapTree()) || aborting)
				return error;

		case mainbitmap:

			if (ss.flags & SSF_GEN_MAINBITMAP)
				InitMainBitmap();

		case anodebitmap:

			if (ss.flags & SSF_GEN_ANODEBITMAP)
				InitAnodeBitmap();

		default:

			break;
	}

	/* directory tree */
	if ((error = RepairDirTree()) || aborting)
		return error;
	CutLongFiles();

	/* deldir, behind them: a block of it can be an older copy, with anodes that files and
	 * directories have got since. They keep them, the deleted files go
	 */
	if ((error = RepairDeldir()) || aborting)
		return error;
	RestoreDirs(false);
	ChainLinks();

	/* on hardlink conflict */
	if (redosyntax)
	{
		ss.stage = syntax;
		return e_none;
	}

	switch (ss.stage)
	{
		case syntax:
		case resbitmap:

			/* need another pass if blocks were created
			 * (should not be necessary!!)
			 */
			if (!IsMinListEmpty(&volume.buildblocks))
				newpassneeded = 1;

			/* allocating created blocks & reparing reserved bitmap can only
			 * be done after the reserved bitmap has been generated.
			 * ss.flags is set to false if generation was aborted.
			 */
			if (IsBitmapValid(volume.resbitmap))
			{
				if ((error = AllocBuildBlocks()))
					return error;

				if ((error = RepairReservedBitmap(mode != repair || !ss.nbits)) || aborting)
					return error;
			}
			else
			{
				if (ss.stage < resbitmap)
				{
					ss.stage = resbitmap;
					break;
				}
				else
					return e_res_bitmap_fail;			/* fatal error */
			}

			if (newpassneeded)
				break;
			
		case mainbitmap:
		case anodebitmap:

			/* bitmap generatie has been aborted (disabled during scan)
			 * generate main and anodebitmap
			 */
			if (!IsBitmapValid(volume.mainbitmap))
			{
				if (ss.stage < mainbitmap)
				{
					ss.stage = mainbitmap;
					break;
				}
				else
					return e_main_bitmap_fail;		/* fatal error */
			}

			if (!IsBitmapValid(volume.anodebitmap))
			{
				if (ss.stage < anodebitmap)
				{
					ss.stage = anodebitmap;
					break;
				}
				else
					return e_anode_bitmap_fail;
			}

			if ((error = RepairAnodeBitmap()) || aborting)
				return error;

			/* entries came back: until all have, the bitmap on the disk tells
			 * what was deleted (DataWasFree). When something waits for them the
			 * copies are looked at also without an anode that nobody has
			 */
			if (redosyntax || (ss.links && RestoreDirs(true)) || SettleLinks())
			{
				ss.stage = syntax;
				return e_none;
			}

			/* what came back can have taken all passes: a new block of the bitmap needs a pass to
			 * get its place, one to be filled and one that finds nothing. One to spare
			 */
			if (!ss.settled)
				ss.lastpass = max(ss.lastpass, ss.pass + 5);
			ss.settled = true;

			if (mode == repair && ((error = RepairReservedBitmap(true)) || aborting))
				return error;

			if ((error = RepairMainBitmap()) || aborting)
				return error;

			ss.stage = finished;
			break;

		default:
			// case doubledel:

			ss.stage = mainbitmap;
	}

	/* Need another pass if blocks build (created) during
     * scan. Calling allocbuildblocks here is pointless;
     * the reserved bitmap is not valid because of invalid blocks,
     * possibly during non reserved bitmap phase!
	 */
	if (!IsMinListEmpty(&volume.buildblocks))
		ss.stage = resbitmap;

	return e_none;
}


/**************************************
 * Volume functions
 **************************************/

/* functions for in cache struct
 * gets block from reserved area and checks partition
 * borders etc.
 * status/errors: 
 * read/write errors
 * e_none
 * block_outside_reserved
 * block_outside_partition
 */

/* check if a block is in partition range */
static error_t vol_CheckBlockNr(ULONG *blocknr)
{
	if (*blocknr > volume.lastreserved) {

		adderror("block outside reserved area");
		return e_block_outside_reserved;
	}

	*blocknr += volume.firstblock;
	if (*blocknr > volume.lastblock || *blocknr < volume.firstblock) {

		adderror("block outside partition");
		return e_block_outside_partition;
	}

	return e_none;
}
	

error_t vol_GetBlock(cachedblock_t *blok, ULONG bloknr)
{
	error_t error;
	ULONG realbloknr;

	realbloknr = bloknr;
	if ((error = vol_CheckBlockNr(&realbloknr)))
		return error;

	if ((error = c_GetBlock((uint8 *)blok->data, realbloknr, SIZEOF_RESBLOCK)))
	{
		return error;
	}
	else
	{
		blok->mode = check;
		blok->blocknr = bloknr;
		return e_none;
	}
}

error_t vol_WriteBlock(cachedblock_t *blok)
{
	int status;
	uint32 bloknr;

	if (blok->mode != build)
	{
		bloknr = blok->blocknr;
		if ((status = vol_CheckBlockNr(&bloknr)))
			return status;

		return c_WriteBlock((uint8 *)blok->data, bloknr, SIZEOF_RESBLOCK);
	}

	return e_none;
}

/* REPAIR takes a block that cannot be read, or that has a number outside the
 * reserved area, for one with a wrong id: a copy of it is searched. What was read
 * of it is cleared, the id can be right.
 */
static bool LostBlock(error_t error, cachedblock_t *blok)
{
	if (mode != repair || ss.stage != syntax || (error != e_block_outside_reserved && error != e_read_error))
		return false;
	memset(blok->data, 0, SIZEOF_RESBLOCK);
	return true;
}

/* What can be read of a block with a bad sector: the sectors in front of it, the
 * rest is zero. Those behind it are not taken, after a power cut in the middle of a
 * write they are of an older block. Returns the number of bytes.
 */
static uint32 ReadFront(void *data, uint32 bloknr)
{
	uint32 n;

	bloknr += volume.firstblock;
	for (n = 0; n < SIZEOF_RESBLOCK; n += volume.blocksize, bloknr++)
		if (c_GetBlock((uint8 *)data + n, bloknr, volume.blocksize))
		{
			n += c_GetFront((uint8 *)data + n, bloknr);
			break;
		}
	memset((uint8 *)data + n, 0, SIZEOF_RESBLOCK - n);
	return n;
}


/**************************************
 * GetRootBlock
 **************************************/

// public functions

static error_t BuildRootBlock_hub(void)
{
	error_t error;

	if (volume.askuser(
		"Press ok to rebuild rootblock or cancel to exit\n"
		"WARNING: make sure correct accessmode (direct-scsi/td64/nsd)\n"
		"is selected", "ok", "cancel"))
	{
		if (!(error = BuildRootBlock(rbl, ss.unformat)) && !aborting)
		{
			/* on a disk that does not take a bad sector back nothing is repaired */
			if (!c_ClearBlock(ROOTBLOCK + volume.firstblock, volume.blocksize))
				return e_write_error;
			fixederror("new rootblock build");
			c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
		}
	}
	else
		error = e_aborted;

	return error;
}

/* Is the reserved bitmap behind the rootblock? rbl has room for MAXRESBLOCKSIZE,
 * a block larger than the rootblock holds it already
 */
static bool BitmapBehind(void)
{
	if (volume.blocksize == sizeof(*rbl) &&
		c_GetBlock((uint8 *)(rbl + 1), ROOTBLOCK + 1 + volume.firstblock, volume.blocksize))
		return false;
	return ((bitmapblock_t *)(rbl + 1))->id == BMBLKID;
}

/* Format always sets a PFS disktype and these option bits. The search for a
 * misplaced rootblock needs both and the rootblock built after it would lose
 * the volume, so at its own place a rootblock with one gets the other back.
 * Without the disktype the reserved bitmap behind it must tell it from a
 * foreign block.
 */
static void RepairRootType(void)
{
	ULONG modemask = MODE_HARDDISK + MODE_SPLITTED_ANODES + MODE_DIR_EXTENSION;
	ULONG type = rbl->disktype, options = rbl->options;
	bool pfs = type == ID_PFS_DISK || type == ID_PFS2_DISK || type == ID_PFS3_DISK;

	if (!pfs && ((options & modemask) != modemask || !BitmapBehind()))
		return;

	options |= modemask;
	/* each of the two tells of the other; CheckIndex finds out whether the indexes are right */
	if (type == ID_PFS3_DISK || (options & MODE_INDEXING))
	{
		type = ID_PFS3_DISK;
		options |= MODE_INDEXING;
	}
	else if (!pfs)	/* as format.c */
		type = (rbl->reserved_blksize > 1024 || volume.blocklogshift || (options & MODE_LARGEFILE)) ? ID_PFS2_DISK : ID_PFS_DISK;
	if (type == rbl->disktype && options == rbl->options)
		return;

	pfs = type == rbl->disktype;
	rbl->disktype = type;
	rbl->options = options;
	if (mode == check || mode == info)
		adderror(pfs ? "Rootblock options incomplete" : "Rootblock disktype missing");
	else
	{
		fixederror(pfs ? "Rootblock options completed" : "Rootblock disktype restored");
		c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
	}
}

/* read from disk and check
 * Returns error (0 = ERROR_NONE = ok).
 */
static error_t GetRootBlock(void)
{
	error_t error = e_none;
	uint32 bloknr;
	int okuser, shift, rdbshift = volume.blocklogshift;
	bool wrongsize = false;

	enterblock(ROOTBLOCK);
	volume.showmsg("Checking rootblock %lu\n", (ROOTBLOCK + volume.firstblock) << volume.blocklogshift);
	if (rbl)
		pfsfree(rbl);

	rbl = pfscalloc(1, MAXRESBLOCKSIZE);

	// read rootblock 
	if ((error = c_GetBlock ((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize)))
	{
		adderror("rootblock could not be loaded");
		/* a bad sector, and it was here: no search for a misplaced one. In a larger block
		 * it can be behind the rootblock, in the reserved bitmap: that is made anew
		 */
		c_GetFront((uint8 *)rbl, ROOTBLOCK + volume.firstblock);
		if (mode != repair || !IsRootBlock(rbl))
			return mode == repair && BitmapBehind() ? BuildRootBlock_hub() : error;
		if (!c_ClearBlock(ROOTBLOCK + volume.firstblock, volume.blocksize))
			return e_write_error;
		fixederror(NULL);
	}
	RepairRootType();

	/* Not there: the blocks can have another size than the RDB or the mountlist
	 * says. The handler finds 512 byte ones itself. To mount a volume with
	 * larger ones the partition has to be put right; read with the size of the
	 * RDB REPAIR would lose every file.
	 */
	for (shift = 0; !IsRootBlock(rbl) && (volume.dosenvec->de_SizeBlock << 2 << shift) <= MAXRESBLOCKSIZE; shift++)
	{
		if (shift == rdbshift)
			continue;
		SetBlocksize(shift);
		if ((error = InitCache(CACHELINESIZE(volume.blocksize), 0, volume.blocksize)))
			return error;
		if (c_GetBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize) || (shift && !SizeFits(rbl, rbl->disksize, shift)))
			rbl->disktype = 0;
	}
	if (volume.blocklogshift != rdbshift)
	{
		if (IsRootBlock(rbl))
		{
			sprintf(bericht, "Rootblock %lu found using %lu block size (block size was %lu)",
				(ROOTBLOCK + volume.firstblock) << volume.blocklogshift, volume.blocksize, volume.blocksize >> volume.blocklogshift << rdbshift);
			if ((wrongsize = volume.blocklogshift != 0))
				adderror(bericht);
			else
				volume.showmsg("%s\n", bericht);
		}
		else
		{
			SetBlocksize(rdbshift);
			if ((error = InitCache(CACHELINESIZE(volume.blocksize), 0, volume.blocksize)))
				return error;
		}
	}

	// check rootblock type
	if (!IsRootBlock(rbl))
	{
		adderror("not an AFS, PFS-II or PFS-III disk");
		if (ss.info) {
			return e_rbl_not_found;
		}
		okuser = volume.askuser("Rootblock not found.\n"
			"Select ok to search for misplaced rootblock.", "ok", "cancel");

		if (okuser && (bloknr = vol_SearchFileSystem()))
		{
			volume.showmsg("\nRootblock found. Repartitioning .. \n");
			if ((error = Repartition(bloknr)))
				return error;

			volume.askuser(
				"Partition is misplaced. Probable cause of this problem\n"
				"is the use of the 'Get Drive Definition' option in\n"
				"HDToolbox after the disk was formatted\n\n"
				"Now a mountfile will be needed to mount the partition.\n"
				"Press CONTINUE to select location to store the\n"
				"mountlist", "CONTINUE", NULL);

			RequestMountFile();
			volume.askuser("Now starting to check/repair\n"
				"relocated partition", "CONTINUE", NULL);

			return GetRootBlock();
		}
		else
		{
			okuser = volume.askuser("Rootblock not found.\n"
			"Select ok to build a new one.\n"
			"WARNING: Make sure this is a PFS partition.\n"
			"Non-PFS disks will be destroyed by this operation\n",
			"ok", "cancel");

			if (okuser)
				return BuildRootBlock_hub();
			else
			{
				aborting = 1;
				return e_aborted;
			}
		}
	}
	
	error = CheckRootBlock();
	if (wrongsize && !error)
		error = e_repartition;

	/* INFO shows what is wrong and goes on, but not without a reserved
	 * block size it can use
	 */
	if (ss.info) {
		return error == e_options_error ? error : e_none;
	}

	switch (error)
	{
		case e_none:
			break;

		case e_repartition:
			volume.askuser(
				"The partition information stored in the RDB does\n"
				"not match the partition information used when the\n"
				"disk was formatted. Probable cause of this problem\n"
				"is the use of the 'Get Drive Definition' option in\n"
				"HDToolbox after the disk was formatted\n\n"
				"Now a mountfile will be needed to mount the partition.\n"
				"Press CONTINUE to select location to store the\n"
				"mountlist", "CONTINUE", NULL);

			RequestMountFile();
			volume.askuser("Now starting to check/repair\n"
				"redefined partition", "CONTINUE", NULL);

			return GetRootBlock();

		default:
			return error;
	}

	exitblock();
	return e_none;
}

static bool MakeMountFile(char *fname)
{
	FILE *mf;

	if ((mf = fopen(fname, "w")))
	{
		fprintf(mf, "/****************************************/\n");
		fprintf(mf, "/* PFSDoctor generated mountlist        */\n");
		fprintf(mf, "/****************************************/\n");
		fprintf(mf, "REPAIRED:\n");
		fprintf(mf, "\tDevice         = %s\n", volume.execdevice);
		fprintf(mf, "\tUnit           = %d\n", volume.execunit);
		fprintf(mf, "\tBuffers        = 300\n");
		fprintf(mf, "\tBufMemType     = %lu\n", volume.dosenvec->de_BufMemType);
		fprintf(mf, "\tFlags          = %lu\n", volume.fssm->fssm_Flags);
		fprintf(mf, "\tDosType        = 0x%lx\n", volume.dosenvec->de_DosType);
		fprintf(mf, "\tGlobVec        = -1\n");
		fprintf(mf, "\tInterleave     = %ld\n", volume.dosenvec->de_Interleave);
		fprintf(mf, "\tReserved       = 2\n");
		fprintf(mf, "\tSectorSize     = %lu\n", volume.dosenvec->de_SizeBlock * 4);
		fprintf(mf, "\tSectorsPerBlock = %lu\n", 1UL << volume.blocklogshift);
		fprintf(mf, "\tLowCyl         = %lu\n", volume.firstblocknative);
		fprintf(mf, "\tHighCyl        = %lu\n", volume.lastblocknative);
		fprintf(mf, "\tMount          = 1\n");
		fprintf(mf, "\tSurfaces       = 1\n");
		fprintf(mf, "\tBlocksPerTrack = 1\n");
		fprintf(mf, "\tPriority       = 10\n");
		fprintf(mf, "\tStackSize      = 600\n");
		fprintf(mf, "\tMaxTransfer    = %lu\n", volume.dosenvec->de_MaxTransfer);
		fprintf(mf, "\tMask           = 0x%lx\n", volume.dosenvec->de_Mask);
		fclose(mf);
		return true;
	}
	return false;
}

/* opened here only: everything else has to run from a bare boot disk. Without
 * the initializer the C library opens it at the start all the same.
 */
struct Library *AslBase = NULL;

/* ask where to write the mountlist until it is written or the user cancels; with
 * NONINTERACTIVE nobody may be there to answer the requester
 */
static void RequestMountFile(void)
{
	struct FileRequester *freq = NULL;
	char mfname[PATHSIZE] = "";
	bool ok = false;

	if (!noninteractive && (AslBase = OpenLibrary("asl.library", 37)))
		freq = AllocAslRequestTags(ASL_FileRequest, ASLFR_SleepWindow, TRUE,
			ASLFR_TitleText, (IPTR)"Select mountfile", ASLFR_InitialFile, (IPTR)"mountme",
			ASLFR_InitialDrawer, (IPTR)"df0:", ASLFR_DoSaveMode, TRUE, TAG_DONE);

	while (!ok && freq && AslRequestTags(freq, TAG_DONE))
	{
		strncpy(mfname, freq->fr_Drawer, sizeof(mfname) - 1);
		ok = AddPart(mfname, freq->fr_File, sizeof(mfname)) && MakeMountFile(mfname);
	}

	volume.showmsg(ok ? "Mountlist written\n" : "no mountlist written\n");
	if (freq)
		FreeAslRequest(freq);
	if (AslBase)
		CloseLibrary(AslBase);
}

static uint32 vol_SearchFileSystem(void)
{
	return SearchFileSystem(
			(volume.firstblock > 1024) ? volume.firstblock - 1024 : 0,
			volume.firstblock + 1024);
}

bool IsRootBlock(rootblock_t *r)
{
	ULONG modemask;

	// check rootblock type
	if (r->disktype != ID_PFS_DISK && r->disktype != ID_PFS2_DISK && r->disktype != ID_PFS3_DISK) {
		if (ss.verbose)
			volume.showmsg("Unexpected rootblock id 0x%08lx\n", r->disktype);
		return false;
	}

	// check options
	// require non-null options to accept rootblock as such,
	// otherwise it could be a bootblock 
	modemask = MODE_HARDDISK + MODE_SPLITTED_ANODES + MODE_DIR_EXTENSION;
	if ((r->options & modemask) != modemask) {
		if (ss.verbose)
			volume.showmsg("Unexpected rootblock options 0x%08lx\n", r->options);
		return false;
	}

	return true;
}


/* format keeps a twentieth of the data blocks free, CheckRootBlock of all: a
 * disksize that fits this with blocks of 1 << blocklogshift sectors is not
 * damaged but for some blocks, and they have this size. None behind sector 2^32 counts
 */
bool SizeFits(rootblock_t *r, uint32 disksize, int blocklogshift)
{
	uint32 blocks = min(disksize, 0xFFFFFFFFUL - volume.firstblocknative) >> blocklogshift, most = (blocks - r->lastreserved) / 20;

	return r->lastreserved < blocks && ((r->alwaysfree <= most && r->alwaysfree + 1 >= most) || r->alwaysfree == blocks / 20);
}

/* check loaded rootblock
 */
static error_t CheckRootBlock(void)
{
	int error = 0;
	bool dirty = false;
	ULONG modemask, resblocksize, len;

	modemask = MODE_HARDDISK + MODE_SPLITTED_ANODES + MODE_DIR_EXTENSION
			 + MODE_DELDIR + MODE_SIZEFIELD + MODE_EXTENSION + MODE_DATESTAMP
			 + MODE_SUPERINDEX + MODE_SUPERDELDIR + MODE_EXTROVING + MODE_LONGFN
			 + MODE_LARGEFILE + MODE_STORED_GEOM + MODE_INDEXING;

	ShowDiskOptions();

	if (rbl->options & ~modemask)
	{
		adderror("Unknown options enabled. Ask for an upgrade.");
		return e_options_error;
	}

	/* The size must match, else the partition was changed in the RDB, the
	 * mountlist is for another disk, or the field is damaged. A size that fits
	 * is right when the disk reaches the end of the volume: the partition is
	 * redefined, before anything here uses its size. With that REPAIR would
	 * remove the files behind the end of the partition, or take a small anode
	 * index for a superindex and lose them all. When that of the partition fits
	 * the field is damaged: a volume cut to it would lose the files behind that.
	 * Both fit with only some blocks between them, then the larger one is safe.
	 */
	if ((rbl->options & MODE_SIZEFIELD) && rbl->disksize != volume.fulldisksizenative)
	{
		bool fits = SizeFits(rbl, rbl->disksize, volume.blocklogshift);
		bool damaged = SizeFits(rbl, volume.disksize, 0) &&
			(!fits || rbl->disksize < volume.fulldisksizenative);

		adderror("Wrong disksize");
		volume.showmsg("Rootblock size: %lu, driver reported size: %lu\n", rbl->disksize, volume.fulldisksizenative);
		/* the end of its reserved area may belong to the next partition now */
		if (fits && volume.firstblock && rbl->lastreserved > volume.lastblock - volume.firstblock)
			return e_options_error;

		/* less than 10% is a mistake in the RDB in any case */
		if (!damaged && (fits || abs((int32)rbl->disksize - (int32)volume.fulldisksizenative) < volume.fulldisksizenative / 10) &&
			!Repartition(volume.firstblock + ROOTBLOCK))
			error = e_repartition;
		else if (mode != check)
		{
			if (fits)
				volume.oldsize = rbl->disksize >> volume.blocklogshift;
			rbl->disksize = volume.fulldisksizenative;
			dirty = true;
			fixederror("set disksize");
		}
	}

	/* indexed directories exist on PFS\3 only, and PFS\3 always has them */
	if ((rbl->disktype == ID_PFS3_DISK) != !!(rbl->options & MODE_INDEXING))
	{
		adderror("Indexed directories (MODE_INDEXING) and disk type PFS\\3 do not match");
		return e_options_error;
	}

	// check the fields
	if (!rbl->diskname[0] || rbl->diskname[0] >= DNSIZE)
	{
		if (mode == check || mode == info)
			adderror("Volume has no name");
		else
		{
			fixederror("Volume had no name");
			rbl->diskname[0] = strlen("doctor");
			strcpy((char *)&rbl->diskname[1], "doctor");
			dirty = true;
		}
	}

	len = min(rbl->diskname[0], DNSIZE - 1);
	strncpy (volume.diskname, (char *)&rbl->diskname[1], len);
	volume.diskname[len] = 0;
	volume.showmsg("Checking disk ");
	volume.showmsg("%s", volume.diskname);
	volume.showmsg("\n");
	volume.showmsg("Reserved blocksize: %lu\n", rbl->reserved_blksize);
	volume.showmsg("Reserved block cluster: %lu\n", rbl->rblkcluster);

	if (rbl->disktype != ID_PFS_DISK) {
		if (volume.disksize > MAXDISKSIZE4K) {
			adderror("Too large (>1.6TB) partition size");
			return e_options_error;
		}
	} else {
		if (volume.disksize > MAXDISKSIZE1K) {
			adderror("Too large (>104GB) partition size");
			return e_options_error;
		}
	}

	/* format gives a volume over MAXSMALLDISK a superindex, the small
	 * index cannot address it: read as one, REPAIR overwrites index blocks
	 */
	if (volume.disksize > MAXSMALLDISK && !(rbl->options & MODE_SUPERINDEX))
	{
		rbl->options |= MODE_SUPERINDEX;
		if (mode == check || mode == info)
			adderror("Superindex mode is off");
		else
		{
			fixederror("Superindex mode was off");
			dirty = true;
		}
	}
	/* A smaller one has none: read as one, REPAIR builds it anew and files go. With a superindex
	 * a volume of that size has no number where the small index begins.
	 */
	else if (volume.disksize <= MAXSMALLDISK && rbl->disktype == ID_PFS_DISK && (rbl->options & MODE_SUPERINDEX) && rbl->idx.small.indexblocks[0])
	{
		fixederror("Superindex mode on a small volume");
		rbl->options &= ~MODE_SUPERINDEX;
		dirty = true;
	}

	resblocksize = FormatResblocksize();
	if (rbl->reserved_blksize != resblocksize)
	{
		if (rbl->reserved_blksize == 1024 || rbl->reserved_blksize == 2048 || rbl->reserved_blksize == 4096) {
			adderror("Reserved blocksize is valid but does not match partition size. Driver size limit problem?");
			return e_options_error;
		}
		sprintf(bericht, "Wrong reserved blocksize of %ld", (long)rbl->reserved_blksize);
		fixederror(bericht);
		rbl->reserved_blksize = resblocksize;
		dirty = true;
	}

	volume.rescluster = resblocksize / volume.blocksize;

	volume.showmsg("First reserved block: %lu\n", rbl->firstreserved);
	volume.showmsg("Last reserved block: %lu\n", rbl->lastreserved);
	uint32 blocks = (rbl->lastreserved - rbl->firstreserved + 1) / volume.rescluster;
	volume.showmsg("Reserved blocks: %lu\n", blocks);
	volume.showmsg("Free reserved blocks: %lu\n", rbl->reserved_free);
	volume.showmsg("Free blocks: %lu\n", rbl->blocksfree);
	volume.showmsg("Always free blocks: %lu\n", rbl->alwaysfree);
	volume.showmsg("Total blocks: %lu\n", rbl->disksize);

	/* Not an error: the partition is not a whole number of logical blocks, or
	 * ends behind sector 2^32, so its end is unusable. volume.disksize counts
	 * the blocks between the aligned partition limits.
	 */
	if ((rbl->options & MODE_SIZEFIELD) && rbl->disksize != (volume.disksize << volume.blocklogshift))
		volume.showmsg("Not the whole partition is usable: %lu blocks of %lu bytes, the driver reported %lu sectors\n", volume.disksize, volume.blocksize, rbl->disksize);

	if ((rbl->alwaysfree < volume.disksize/40 ||
		rbl->alwaysfree > volume.disksize/15) && !SizeFits(rbl, volume.disksize, 0))
	{
		fixederror("Allocation block buffer out of range");
		rbl->alwaysfree = volume.disksize/20;
		dirty = true;
	}

	if (dirty && c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize))
		return e_write_error;

	return error;
}


/**************************************
 * GetRootBlockExtension
 **************************************/

/* block of the reserved area free in a reserved bitmap of nbits bits */
static bool ResBitFree(bitmapblock_t *bm, uint32 nbits, uint32 blocknr)
{
	uint32 pos = (blocknr - rbl->firstreserved) / volume.rescluster;

	return pos >= nbits || (bm->bitmap[pos / 32] & (0x80000000 >> (pos % 32)));
}

/* is the extension that was written with this rootblock in this block? */
static bool IsRextOf(rootblock_t *lrb, cachedblock_t *blk, uint32 blocknr)
{
	volume.progress(1, 1);
	return !volume.getblock(blk, blocknr) && blk->data->id == EXTENSIONID && blk->data->extensionblock.datestamp == lrb->datestamp;
}

/* The rootblock names no extension of its date, but one is in use: the number is damaged */
static bool WrongRext(rootblock_t *lrb, uint32 nbits)
{
	cachedblock_t blk;
	uint32 i = rbl->lastreserved + 1;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	if (!IsRextOf(lrb, &blk, lrb->extension))
		for (i = rbl->firstreserved; i <= rbl->lastreserved && (ResBitFree((bitmapblock_t *)(lrb + 1), nbits, i) || !IsRextOf(lrb, &blk, i)); i += volume.rescluster)
			;
	pfsfree(blk.data);
	return i <= rbl->lastreserved;
}

/* the rootblock cluster as on disk: the rootblock and behind it the reserved
 * bitmap of *nbits bits, 0 when the cluster cannot be read, holds no bitmap or
 * one of another commit (every commit moves the extension to a free block: free
 * in the bitmap, it tells that the power went in the middle of the root write).
 * NULL for a cluster too small to hold a bitmap or larger than format makes one,
 * else free it with pfsfree.
 */
static rootblock_t *ReadRootCluster(uint32 *nbits)
{
	rootblock_t *lrb;
	uint32 i, bytes = volume.blocksize * rbl->rblkcluster;
	uint8 *t;

	*nbits = 0;
	if (bytes <= sizeof(*lrb) + sizeof(bitmapblock_t) || bytes > 264 * 1024)
		return NULL;
	lrb = pfscalloc(1, bytes);
	t = (uint8 *)lrb;
	for (i = 0; i < rbl->rblkcluster; i++, t += volume.blocksize)
		if (c_GetBlock(t, ROOTBLOCK + volume.firstblock + i, volume.blocksize))
			break;
	if (i == rbl->rblkcluster && ((bitmapblock_t *)(lrb + 1))->id == BMBLKID)
		*nbits = (bytes - sizeof(*lrb) - sizeof(bitmapblock_t)) * 8;
	if (lrb->extension >= rbl->firstreserved && lrb->extension <= rbl->lastreserved &&
		ResBitFree((bitmapblock_t *)(lrb + 1), *nbits, lrb->extension) && !WrongRext(lrb, *nbits))
		*nbits = 0;
	return lrb;
}

/* Was this block of the reserved area free when the volume was written last? Then what is in it
 * is an older copy. False when that is not known.
 */
bool WasFree(uint32 blocknr)
{
	return ss.nbits && ResBitFree(ss.committed, ss.nbits, blocknr);
}

/* UNFORMAT: the last reserved block of the volume before the last format, that made an area up to [last]. The
 * old one can have had another size, and the scan for its end can go on into a file that is a volume itself.
 * It ended in front of the lowest data of a file. The anodes tell that, down to the last block in use since that
 * format. Their data is behind them: the area was, and what an older volume left there is behind its last block.
 */
uint32 LastReservedBefore(uint32 last)
{
	c_anodeblock_t blk;
	struct anode *node;
	uint32 i, j, nbits, group = 32 * volume.rescluster, scan = SearchLastReserved(&volume), low = max(last, scan) + 1;
	rootblock_t *lrb = ReadRootCluster(&nbits);
	bool wasfree = false;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (i = low - volume.rescluster; lrb && i > ROOTBLOCK; i -= volume.rescluster)
	{
		volume.progress(1, 1);
		/* behind the new area its bitmap is 0, as for blocks in use, and then it ends */
		if (ResBitFree((bitmapblock_t *)(lrb + 1), nbits, i))
			wasfree = (i - ROOTBLOCK) / volume.rescluster < nbits;
		else if (wasfree)
			break;
		if (!volume.getblock((cachedblock_t *)&blk, i) && blk.data->id == ABLKID && IsReservedId(blk.data))
			/* one with a single block can be of a directory, but not behind the end of the scan */
			for (node = blk.data->nodes, j = 0; j < ANODES_PER_BLOCK; j++, node++)
				if (node->blocknr > i && node->blocknr < low && node->clustersize > (node->blocknr <= scan))
					low = node->blocknr;
	}
	/* so files of one block can be in front of that: behind [last] the area ends with the last block that looks like it */
	low -= (low - ROOTBLOCK) % group;
	while (low - 1 > last && (volume.getblock((cachedblock_t *)&blk, low - volume.rescluster) || !IsReservedId(blk.data)))
		low -= volume.rescluster;
	pfsfree(blk.data);
	if (lrb)
		pfsfree(lrb);
	return low - 1 + (group - (low - ROOTBLOCK) % group) % group;
}

/* Was it in use then? False when that is not known, too. */
static bool OfToday(uint32 blocknr)
{
	return ss.nbits && !WasFree(blocknr);
}

/* The same for a block of the data area, from the main bitmap, as long as REPAIR has not written
 * it (RepairMainBitmap). An older copy of a block of it, or a new one, does not tell.
 */
static bool DataWasFree(uint32 blocknr)
{
	uint32 nr = blocknr - rbl->lastreserved - 1, seqnr = nr / 32 / INDEX_PER_BLOCK;

	if (!ss.nbits || blocknr <= rbl->lastreserved)
		return false;
	if (!ss.bitmap.data || ss.bitmapnr != seqnr)
	{
		if (!ss.bitmap.data)
			ss.bitmap.data = pfscalloc(1, SIZEOF_RESBLOCK);
		ss.bitmapnr = seqnr;
		ss.bitmapsays = !GetResBlock((cachedblock_t *)&ss.bitmap, BMBLKID, seqnr, false) &&
			ss.bitmap.mode == check && !WasFree(ss.bitmap.blocknr);
		if (!ss.bitmapsays)
			memset(ss.bitmap.data, 0, SIZEOF_RESBLOCK);
	}
	return (ss.bitmap.data->bitmap[nr / 32 % INDEX_PER_BLOCK] & (0x80000000UL >> nr % 32)) != 0;
}

/* Was it in use then? False when that is not known, too. */
static bool DataOfToday(uint32 blocknr)
{
	return !DataWasFree(blocknr) && ss.bitmapsays;
}

/* The newest of the n blocks of type id from number base on in the places that were free
 * when the volume was written last, or in the others: their places go into newest, 0 for one
 * that is not there, and behind them their dates. All these types share the header with
 * datestamp and seqnr.
 */
static void NewestOf(bool wasfree, uint16 id, uint32 n, uint32 base, uint32 *newest)
{
	cachedblock_t blk;
	uint32 i, seqnr, ds;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (i = rbl->firstreserved; i <= rbl->lastreserved; i += volume.rescluster)
	{
		volume.progress(1, 1);
		if (WasFree(i) != wasfree || volume.getblock(&blk, i) || blk.data->id != id)
			continue;
		seqnr = blk.data->indexblock.seqnr - base;
		ds = blk.data->indexblock.datestamp;
		if (seqnr < n && ds <= rbl->datestamp && ds >= newest[n + seqnr])
		{
			newest[seqnr] = i;
			newest[n + seqnr] = ds;
		}
	}
	pfsfree(blk.data);
}

/* The newest of these n blocks, for the slots of a block of that date. A block of an update
 * that never committed was free, or is newer than the rootblock, so those that were in use
 * count, by their dates alone when that is not known. But where a write got lost is what was
 * there before. Such a block is older than the one with the slots, that names another place:
 * it would name this one if it was right. A newer copy in a free place counts then, as it
 * does when none in use is left.
 */
static uint32 *FindNewest(uint16 id, uint32 *slots, uint32 n, uint32 base, uint32 date)
{
	uint32 *newest = pfscalloc(4 * n, sizeof(uint32)), *copy = newest + 2 * n, i;
	cachedblock_t blk;
	bool searched = false;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	NewestOf(false, id, n, base, newest);
	for (i = 0; i < n; i++)
	{
		if (!slots[i] || newest[i] == slots[i] || newest[n + i] >= date)
			continue;
		/* what can be read in front of a bad sector is of today (KeepAnodes) */
		if (slots[i] <= rbl->lastreserved && volume.getblock(&blk, slots[i]))
		{
			newest[i] = slots[i];
			continue;
		}
		if (!searched)
			NewestOf(true, id, n, base, copy);
		searched = true;
		/* the date is still that of the one in use: a right block that the slot names stays */
		if (copy[n + i] > newest[n + i])
			newest[i] = copy[i];
	}
	pfsfree(blk.data);
	return newest;
}

/* point the n slots of a backup block, for the blocks of type id from number
 * base on, to the newest ones, when they are newer than the block the backup
 * names. That one is replaced anyway when it was free and is newer than the backup: it
 * is of an update that never committed. When it is not, it was committed with the backup,
 * and a place in use can hold older data than that. But what the last commit left is in
 * use: a free one with its date was given up before the end of it (the cache was full), or
 * is from before the volume was formatted. Without a name in what (an index block) nothing
 * is reported, and nothing done when it is not known what was in use. A block that stays
 * can be an older copy too, and so can the newest: the drive lost a write of many blocks,
 * with that of today.
 */
static void NewestBlocks(cachedblock_t *backup, uint16 id, uint32 *slots, uint32 n, uint32 base, const char *what)
{
	cachedblock_t blk;
	uint32 i, *newest, date = what ? rext.data->datestamp : backup->data->indexblock.datestamp;
	int changed = 0;

	if (!what && !ss.nbits)
		return;
	/* An extension is written once in a commit: a free one with the date of the rootblock never
	 * committed, so an older block in use is not a lost write
	 */
	newest = FindNewest(id, slots, n, base, what && date == rbl->datestamp && WasFree(backup->blocknr) ? 1 : date);
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (i = 0; i < n; i++)
	{
		if (newest[i] && newest[i] != slots[i] && !(slots[i] && !volume.getblock(&blk, slots[i]) &&
			blk.data->id == id && blk.data->indexblock.seqnr == base + i &&
			blk.data->indexblock.datestamp >= newest[n + i] &&
			(!WasFree(slots[i]) || blk.data->indexblock.datestamp <= min(rbl->datestamp - 1, date))))
		{
			if (what)
			{
				sprintf(bericht, "%s %ld replaced with newer block %lu", what, (long)i, (unsigned long)newest[i]);
				fixederror(bericht);
			}
			slots[i] = newest[i];
			changed = 1;
		}
		if (slots[i])
			RenewIndex(id, slots[i], base + i);
	}
	if (changed)
	{
		/* on the disk before anything names it: when REPAIR is cut off in between,
		 * the next one finds nothing wrong with a block that names the old ones */
		volume.writeblock(backup);
		UpdateCache();
	}
	pfsfree(newest);
	pfsfree(blk.data);
}

/* An older copy of a superblock or an index block names older blocks: all written
 * since would go with them. Its slots get the newest.
 */
static void RenewIndex(uint16 bloktype, uint32 bloknr, uint32 seqnr)
{
	c_indexblock_t iblk = { 0 };

	if (bloktype != SBLKID && bloktype != IBLKID)
		return;
	iblk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	if (!volume.getblock((cachedblock_t *)&iblk, bloknr) && iblk.data->id == bloktype && iblk.data->seqnr == seqnr)
		NewestBlocks((cachedblock_t *)&iblk, bloktype == SBLKID ? IBLKID : ABLKID,
			(uint32 *)iblk.data->index, LONGS_PER_BMB, seqnr * LONGS_PER_BMB, NULL);
	pfsfree(iblk.data);
}

/* The date of the newest block of type [id] in use that index block [seqnr] should name, 0 when that is not
 * known. The reserved area is read once for all of them. Anode numbers have 16 bits for the block, and an
 * index block names 253 at least.
 */
#define MAXINDEXNR 260
static uint32 NewestChild(uint16 id, uint32 seqnr)
{
	cachedblock_t blk;
	uint32 i, nr;

	if (!ss.nbits || (id != ABLKID && id != IBLKID) || seqnr >= MAXINDEXNR)
		return 0;
	if (!ss.newest)
	{
		ss.newest = pfscalloc(2 * MAXINDEXNR, sizeof(uint32));
		blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
		for (i = rbl->firstreserved; i <= rbl->lastreserved; i += volume.rescluster)
		{
			volume.progress(1, 1);
			if (WasFree(i) || volume.getblock(&blk, i) || (blk.data->id != ABLKID && blk.data->id != IBLKID))
				continue;
			nr = blk.data->indexblock.seqnr / LONGS_PER_BMB;
			if (nr >= MAXINDEXNR || blk.data->indexblock.datestamp > rbl->datestamp)
				continue;
			nr += blk.data->id == IBLKID ? MAXINDEXNR : 0;
			ss.newest[nr] = max(ss.newest[nr], blk.data->indexblock.datestamp);
		}
		pfsfree(blk.data);
	}
	return ss.newest[seqnr + (id == IBLKID ? MAXINDEXNR : 0)];
}

/* The same for an index block in its place, or the extension. A slot that names a block
 * outside the reserved area, or one that was free when the volume was written last, shows
 * that the index block, or a part of it, is something else, or an older copy because a write
 * got lost: with the older blocks all changed since would go. So does a block in use that is newer than the
 * index block that should name it: that is written with the blocks it names. A slot keeps a right block that
 * is not older than the one found, also one that lost only its id. That goes by the date, not
 * by what was in use: the write that got lost can be that of the reserved bitmap. It keeps
 * one that cannot be read when there is no other. Without a block it is emptied: a search for
 * each slot would read the whole reserved area again, and a block that is needed is searched
 * then (GetResBlock). The bitmap is made anew, older blocks of it are as good.
 */
static void RenewSlots(cachedblock_t *index, uint16 id, uint32 *slots, uint32 n, uint32 base)
{
	cachedblock_t blk;
	uint32 i, nr, *newest;
	bool changed = false;

	if (mode != repair || ss.pass > 1 || index->mode != check)
		return;
	for (i = 0; i < n && !(slots[i] > rbl->lastreserved || (slots[i] && id != BMBLKID && WasFree(slots[i]))); i++);
	if (i == n && NewestChild(id, base / n) <= index->data->indexblock.datestamp)
		return;

	newest = FindNewest(id, slots, n, base, index->data->indexblock.datestamp);
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (i = 0; i < n; i++)
	{
		if ((nr = slots[i]) == newest[i])
			continue;
		if (nr && nr <= rbl->lastreserved && (volume.getblock(&blk, nr) ? !newest[i] :
			blk.data->indexblock.seqnr == base + i &&
			(blk.data->id == id || OnlyIdLost(blk.data->id, blk.data->indexblock.datestamp)) &&
			(!ss.nbits || blk.data->indexblock.datestamp >= newest[n + i])))
			continue;
		fixederror(newest[i] ? "Replaced block %lu with backup %lu" : "No replacement found - removing block", nr, newest[i]);
		slots[i] = newest[i];
		changed = true;
	}
	if (changed)
		volume.writeblock(index);
	pfsfree(newest);
	pfsfree(blk.data);
}

/* slots of the rootblock: the newest blocks that were in use. One without such a block stays,
 * but not when that is not known: it names one of the older volume then (FormattedOver) */
static void SlotsInUse(uint16 id, uint32 *slots, uint32 n)
{
	uint32 i, *newest = FindNewest(id, slots, n, 0, 0);

	for (i = 0; i < n; i++)
		if (newest[i] || !ss.nbits)
			slots[i] = newest[i];
	pfsfree(newest);
}

/* the index blocks of a new rootblock, of the reserved area up to rbl->lastreserved */
static void RootSlots(void)
{
	SlotsInUse(BMIBLKID, (uint32 *)rbl->idx.large.bitmapindex, (rbl->options & MODE_SUPERINDEX ? MAXBITMAPINDEX : MAXSMALLBITMAPINDEX) + 1);
	if (!(rbl->options & MODE_SUPERINDEX))
		SlotsInUse(IBLKID, (uint32 *)rbl->idx.small.indexblocks, MAXSMALLINDEXNR + 1);
}

/* Is date [a] before [b]? Both are day, minute and tick. One before 1995 is not a date: the
 * Amiga had no clock then, and starts with 1978.
 */
static bool IsBefore(UWORD *a, UWORD *b)
{
	int i;

	for (i = 0; i < 2 && a[i] == b[i]; i++);
	return a[0] >= 6209 && a[i] < b[i];
}

/* LastRext when it is not known what was in use, for a volume that was formatted over an older
 * one. That one is overwritten from the start of the reserved area on. A format gives its own time
 * to the root directory and to .DELDIR, and they never get an earlier one. So an extension is of
 * the older volume when both are from before the earlier one of the first extension there is.
 * 0 when these have lower datestamps, or there are none: the newest blocks are right. That goes for
 * a volume that uses its reserved area again too, where they are its own. 0 also when the clock was
 * set back, all since can look older then: an extension written before that time is of this volume,
 * as only one of the two dates is earlier, or its datestamp is the next one, right behind the last.
 */
static uint32 FormattedOver(void)
{
	cachedblock_t blk;
	extensionblock_t *ext;
	UWORD first[3];
	bool older, back = false;
	uint32 i, last = 0, place = 0, later = 0, stop = 0, end = rbl->lastreserved;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	ext = &blk.data->extensionblock;
	for (i = rbl->firstreserved; i <= end; i += volume.rescluster)
	{
		volume.progress(1, 1);
		if (volume.getblock(&blk, i) || ext->id != EXTENSIONID)
			continue;
		if (!place)
			memcpy(first, IsBefore(&ext->dd_creationday, ext->root_date) ? &ext->dd_creationday : ext->root_date, sizeof(first));
		older = IsBefore(ext->root_date, first) && IsBefore(&ext->dd_creationday, first);
		if (IsBefore(ext->volume_date, first) && (!older || (!stop && ext->datestamp == last + 1)))
			back = true;
		if (older)
		{
			later = max(later, ext->datestamp);
			if (!stop)
				stop = i;
		}
		else if (ext->datestamp >= last)
		{
			place = i;
			last = ext->datestamp;
			stop = 0;
		}
	}
	pfsfree(blk.data);
	if (back || !later || later < last)
		return 0;

	/* behind its last extension the index blocks are those of the older volume */
	rbl->datestamp = last;
	if (stop)
		rbl->lastreserved = stop - 1;
	RootSlots();
	rbl->lastreserved = end;
	return place;
}

/* The extension of the last commit for a new rootblock, which gets its date too, and the
 * index blocks that were in use: the newest ones there are can be of an update that never
 * committed, or of an older volume, a format starts the dates at 1 again. Of all that was
 * in use then none is newer than the extension. A single newer one has a damaged date, with
 * two the extension is lost: a commit writes that many at least. 0 when it is not known.
 */
static uint32 LastRext(void)
{
	cachedblock_t blk;
	uint32 i, ds, bloknr = 0, ext = 0, newest = 0, second = 0;

	if (!ss.nbits)
		return ss.unformat ? 0 : FormattedOver();
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (i = rbl->firstreserved; i <= rbl->lastreserved; i += volume.rescluster)
	{
		volume.progress(1, 1);
		if (WasFree(i) || volume.getblock(&blk, i) || !IsReservedId(blk.data))
			continue;
		ds = blk.data->indexblock.datestamp;
		if (blk.data->id == EXTENSIONID && (ds = blk.data->extensionblock.datestamp) >= ext)
		{
			ext = ds;
			bloknr = i;
		}
		if (ds >= newest)
		{
			second = newest;
			newest = ds;
		}
		else
			second = max(second, ds);
	}
	pfsfree(blk.data);
	if (ext < second)
		bloknr = 0;
	if (!(ds = max(ext, second)))
		return 0;

	rbl->datestamp = ds;
	RootSlots();
	return bloknr;
}

/* check rootblock extension. Do 'easy fix'. Returns
 * false if failure
 */
static error_t GetRext(void)
{
	error_t error;
	uint32 bloknr, oldbloknr;
	bool last;

	bloknr = rbl->extension;
	enterblock(bloknr);
	volume.showmsg("Checking rext\n");

	if (bloknr && (error = volume.getblock((cachedblock_t *)&rext, bloknr)) && !LostBlock(error, (cachedblock_t *)&rext))
		return error;

	if (!bloknr || rext.data->id != EXTENSIONID)
	{
		adderror("Extension block has wrong id");
		if (mode == repair)
		{
			volume.status(1, "Searching rext", 256);
			oldbloknr = bloknr;
			last = !oldbloknr && (bloknr = LastRext());
			if (last || (bloknr = SearchBlock(EXTENSIONID, 0, oldbloknr, 0, 0, 0)))
			{
				sprintf(bericht, "Replaced block %lu with backup %lu", oldbloknr, bloknr);
				fixederror(bericht);
				rbl->extension = bloknr;
				if ((error = GetRext()))
					return error;
				/* a rebuilt rootblock does not know the deldir its extension keeps */
				if (!oldbloknr && rext.data->deldirsize)
					rbl->options |= MODE_DELDIR | MODE_SUPERDELDIR;
				if (last)
					return e_none;	/* it names the blocks of the last commit */
				/* an older copy holds an older epoch: no index written so
				 * far is valid */
				if (rbl->options & MODE_INDEXING)
				{
					rext.data->index_epoch = rbl->datestamp + 1;
					volume.writeblock((cachedblock_t *)&rext);
				}
				if (rbl->options & MODE_SUPERINDEX)
					NewestBlocks((cachedblock_t *)&rext, SBLKID, rext.data->superindex, MAXSUPER + 1, 0, "Superindex");
				if (rbl->options & MODE_SUPERDELDIR)
					NewestBlocks((cachedblock_t *)&rext, DELDIRID, rext.data->deldir,
						min(rext.data->deldirsize, MAXDELDIRSEQNR + 1), 0, "Deldir block");
				return e_none;
			}
			else
			{
				volume.showmsg("No replacement block found\n");
				pfsfree (rext.data);
				if ((error = BuildRext(&rext)))
					adderror("Building new rootblockextension failed");
				else
					fixederror("New rootblockextension created");
				return error;
			}
		}
		else
		{
			return e_fatal_error;
		}
	}

	// ResBlockUsed(bloknr); in initreservedbitmap 

	/* check if enabled */
	if (!(rbl->options & MODE_EXTENSION))
	{
		rbl->options |= MODE_EXTENSION;
		volume.writeblock((cachedblock_t *)&rext);
		if (mode == check || mode == info)
			adderror("MODE_EXTENSION is disabled");
		else
			fixederror("MODE_EXTENSION was disabled");
	}

	/* fnsize */
	if (rbl->options & MODE_LONGFN)
	{
		if (rext.data->fnsize < 30 || rext.data->fnsize > 108)
		{
			sprintf(bericht, "Illegal filename size of %ld", (long)rext.data->fnsize);
			if (mode == check || mode == info)
				adderror(bericht);
			else
			{
				if (rext.data->fnsize < 30)
				{
					fixederror("Reset filename size to 30");
					rext.data->fnsize = 30;
				}
				else
				{
					fixederror("Reset filename size to 100");
					rext.data->fnsize = 100;
				}
				volume.writeblock((cachedblock_t *)&rext);
			}
		}
	}

	/* tbd fields */
	if (rext.data->tobedone.operation_id ||
		rext.data->tobedone.argument1 ||
		rext.data->tobedone.argument2 ||
		rext.data->tobedone.argument3)
	{
		if (mode == check || mode == info)
			adderror("Rootblock extension TBD not empty");
		else
		{
			ss.deleting = rext.data->tobedone.argument1;
			/* so many blocks at the end of a file (FreeBlocksAC); a delete starts with ULONG_MAX */
			ss.shorter = rext.data->tobedone.operation_id == 1 && rext.data->tobedone.argument2 < volume.disksize;
			rext.data->tobedone.operation_id =
			rext.data->tobedone.argument1 =
			rext.data->tobedone.argument2 =
			rext.data->tobedone.argument3 = 0;
			volume.writeblock((cachedblock_t *)&rext);
			fixederror("Rootblock extension TBD not empty");
		}
	}
	
	volume.showmsg("Max file name length: %lu\n", rext.data->fnsize);
	if (rbl->options & MODE_LARGEFILE)
	{
		volume.showmsg("Large file size support active\n");
	}

	exitblock();
	return e_none;
}


/* check loaded rootblock extension
 */
bool GetPFS2Revision(char *vstring)
{
	char buf[8];
	uint16 ver = rext.data->pfs2version >> 16;
	uint16 rev = rext.data->pfs2version & 0xffff;

	if (!rext.data)
		return false;

	if (ver < 16)
		strcpy(buf, "AFS");
	else
		if (ver == 16)
			if (rev < 22)
				strcpy(buf, "AFS");
			else
				strcpy(buf, "PFS-II");
		else if (ver >= 18)
			strcpy(buf, "PFS-III");
		else
			strcpy(buf, "PFS-II");

	sprintf(vstring, "%s %ld.%ld", buf, (long)ver, (long)rev);

	return true;
}

/* disk type and option flags of the rootblock */
static void ShowDiskOptions(void)
{
	char type[16];
	int i, n = 0;
	UBYTE c;

	for (i = 24; i >= 0; i -= 8)
	{
		c = rbl->disktype >> i;
		if (c < 0x20)
		{
			type[n++] = '\\';
			if (c >= 10)
				type[n++] = '0' + c / 10;
			c = '0' + c % 10;
		}
		type[n++] = c;
	}
	type[n] = 0;
	volume.showmsg("Disk type: %s\n", type);
	volume.showmsg("Option mask: %08lx", rbl->options);
	for (i = 0; i < sizeof(optnames) / sizeof(optnames[0]); i++)
		if (rbl->options & (1UL << i))
			volume.showmsg(" %s", optnames[i]);
	volume.showmsg("\n");
}

/* settings of the rootblock extension */
static void ShowVolumeInfo(void)
{
	if (rbl->options & MODE_SUPERDELDIR)
		volume.showmsg("Deldir size: %lu\n", (ULONG)rext.data->deldirsize);
	volume.showmsg("Indexing: %s\n", rbl->options & MODE_INDEXING ? "on" : "off");
}

/* indexed directories found by the last directory check */
static void ShowIndexStats(void)
{
	uint32 waiting;

	if (!ixstats.done || !(rbl->options & MODE_INDEXING))
		return;
	if (!ixstats.multi)
	{
		volume.showmsg("Directories: %lu, all in one block, none needs an index\n",
			(ULONG)stats.numdirs);
		return;
	}
	volume.showmsg(ixstats.indexed == ixstats.multi ? "Directories: %lu, %lu of more blocks, all %lu indexed\n" :
		"Directories: %lu, %lu of more blocks, %lu indexed\n", (ULONG)stats.numdirs, ixstats.multi, ixstats.indexed);
	waiting = ixstats.multi - ixstats.indexed - ixstats.toolarge - ixstats.errors;
	if (waiting)
		volume.showmsg("Without an index: %lu, the handler indexes them after a lookup in them\n", waiting);
	if (ixstats.toolarge)
		volume.showmsg("Too large for an index: %lu\n", ixstats.toolarge);
	if (ixstats.errors)
		volume.showmsg("Index errors: %lu, REPAIR drops these indexes\n", ixstats.errors);
}



/**************************************
 * RepairBootBlock
 **************************************/

/* read and check bootblock (not store)
 */
static error_t RepairBootBlock(void)
{
	error_t error;
	bootblock_t *bootbl;

	enterblock(BOOTBLOCK);

	/* one block only: nobody uses the second, and the rootblock follows */
	bootbl = pfscalloc(1, volume.blocksize);
	if ((error = c_GetBlock((uint8 *)bootbl, BOOTBLOCK + volume.firstblock, volume.blocksize)))
	{
		adderror("Bootblock could not be loaded");
		/* REPAIR writes it anew: only the type counts */
		if (mode != repair || !c_ClearBlock(BOOTBLOCK + volume.firstblock, volume.blocksize))
		{
			pfsfree (bootbl);
			return error;
		}
	}

	// check bootblock type: the handler writes PFS\1, also when the rootblock says PFS\2 or PFS\3.
	// The one of AmiKit writes PFS\3 for indexed directories: no error either
	if (bootbl->disktype != ID_PFS_DISK && (bootbl->disktype != ID_PFS3_DISK || rbl->disktype != ID_PFS3_DISK))
	{
		if (mode == check || mode == info)
			adderror("Bootblock has wrong ID");
		else
		{
			bootbl->disktype = ID_PFS_DISK;
			fixederror("Bootblock had wrong ID");
			c_WriteBlock((uint8 *)bootbl, BOOTBLOCK + volume.firstblock, volume.blocksize);
		}
	}

	pfsfree(bootbl);
	exitblock();
	return e_none;
}


/**************************************
 * RepairDeldir
 **************************************/

/* Check plus fix deldir
 */
static error_t RepairDeldir(void)
{
	int i;
	bool remove;
	uint32 ddsize;
	error_t error;
	bool rextdirty = false, rootdirty = false;

	volume.showmsg("Checking deldir\n");

	/* check deldir version */
	if (rbl->options & MODE_DELDIR)
	{
		if (rbl->options & MODE_SUPERDELDIR)
		{
			ddsize = min(rext.data->deldirsize, MAXDELDIRSEQNR + 1);
			volume.status(0, "Deldir", ddsize);

			for (i=0; i<32; i++)
			{
				if (rext.data->deldir[i])
				{
					enterblock(rext.data->deldir[i]);
					if (ss.verbose)
					{
						sprintf(bericht, "DELDIR %ld\n", (long)i);
						volume.showmsg("%s", bericht);
					}

					remove = false;
					if (i < ddsize)
					{
						remove = true;
						if (dd_CheckBlock(rext.data->deldir[i], i))
						{
							if ((error = ResBlockUsed(rext.data->deldir[i])))
								remove = true;
							else
								remove = false;
						}
					}

					if (remove && mode == repair)
					{
						sprintf(bericht, "Deldir block %ld removed\n", (long)i);
						fixederror(bericht);
						rext.data->deldir[i] = 0;
						ddsize = min(ddsize, i);
						rextdirty = true;
					}
					exitblock();
				}
				else
				{
					ddsize = min(ddsize, i);
				}
			}

			if (ddsize != rext.data->deldirsize)
			{
				if (mode == check || mode == info)
					adderror("Deldir size incorrect");
				else
				{
					fixederror("Deldir size incorrect");
					rext.data->deldirsize = ddsize;
					rextdirty = true;
				}
			}

			/* the handler stops using the deldir while roving is outside it */
			if (rext.data->deldirroving && rext.data->deldirroving >= ddsize * DELENTRIES_PER_BLOCK)
			{
				if (mode == check || mode == info)
					adderror("Deldir roving pointer outside the deldir");
				else
				{
					fixederror("Deldir roving pointer outside the deldir");
					rext.data->deldirroving = 0;
					rextdirty = true;
				}
			}

			/* slots behind the deldir are empty, as SetDeldir leaves them */
			for (i=ddsize; i<32; i++)
			{
				if (rext.data->deldir[i])
				{
					sprintf(bericht, "Deldir block %ld outside the deldir", (long)i);
					if (mode == check || mode == info)
						adderror(bericht);
					else
					{
						fixederror(bericht);
						rext.data->deldir[i] = 0;
						rextdirty = true;
					}
				}
			}

			if (rbl->deldir)
			{
				if (mode == check || mode == info)
					adderror("Reference to old deldir");
				else
				{
					rbl->deldir = 0;
					rootdirty = true;
					fixederror("Reference to old deldir removed");
				}
			}
		}
		else		/* old mode */
		{
			if (!rbl->deldir)
			{
				if (mode == check || mode == info)
					adderror("Deldir enabled, but missing");
				else
				{
					fixederror("Deldir enabled, but missing");
					rbl->options &= ~MODE_DELDIR;
					rootdirty = true;
				}
			}
			else
			{
				remove = false;
				if (dd_CheckBlock(rbl->deldir, 0))
				{
					if ((error = ResBlockUsed(rbl->deldir)))
						remove = true;
				}
				else
					remove = true;

				if (remove && mode == repair)
				{
					fixederror("Deldir block removed\n");
					rbl->deldir = 0;
					rbl->options &= ~MODE_DELDIR;
					rootdirty = true;
				}
			}

		}
	}
	else	/* deldir disabled */
	{
		if (rext.data->deldirsize)
		{
			if (mode == check || mode == info)
				adderror("Deldir size incorrect");
			else
			{
				fixederror("Deldir size incorrect");
				rext.data->deldirsize = 0;
				rextdirty = true;
			}
		}

		if (mode == repair)
		{
			for (i=0; i<32; i++)
			{
				if (rext.data->deldir[i])
				{
					fixederror("Deldir block removed");
					rext.data->deldir[i] = 0;
					rextdirty = true;
				}
			}
		}

		if (rbl->deldir)
		{
			if (mode == check || mode == info)
				adderror("Illegal deldir reference");
			else
			{
				fixederror("Deldir block removed");
				rbl->deldir = 0;
				rootdirty = true;
			}
		}
	}

	if (rootdirty)
		c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
	if (rextdirty)
		volume.writeblock((cachedblock_t *)&rext);

	return e_none;
}


static bool dd_CheckBlock(uint32 bloknr, int seqnr)
{
	error_t error;
	c_deldirblock_t ddblk;
	int i, ddnr;
	int32 blocks;
	uint32 guard;
	canode_t delnode;
	struct deldirentry *dde;
	ULONG size, high;

	volume.progress(0, 1);
	
	/* get block */
	ddblk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	if ((error = volume.getblock((cachedblock_t *)&ddblk, bloknr)))
	{
		adderror("Couldn't read deldirblock");
		pfsfree (ddblk.data);
		return false;
	}

	/* check id */
	if (ddblk.data->id != DELDIRID)
	{
		adderror("Deldirblock error");
		pfsfree (ddblk.data);
		return false;
	}

	if (ddblk.data->seqnr != seqnr)
	{
		adderror("Deldirblock error");
		pfsfree (ddblk.data);
		return false;
	}

	// check entries
	for (i=0; i<31; i++)
	{
		blocks = 0;
		dde = &ddblk.data->entries[i];
		if (!dde->anodenr)
			continue;

		/* syntax fix */
		if (ss.stage == syntax)
		{
			/* what was deleted has no blocks in use, but for a delete that was cut off. With one
			 * that nobody has now, an older block of the deldir names the anode of something of
			 * today that lost its name: as a deleted file its blocks would be given away. With another
			 * anode for it the block is that one's by now, and the entry is right (SharedBlock). An anode
			 * with a block of the reserved area is that of a directory
			 */
			guard = MaxAnodeChain();
			for (ddnr = dde->anodenr; ddnr; ddnr = delnode.next)
			{
				if (!guard-- || !GetAnode (&delnode, ddnr, false) || IsAnodeUsed(ddnr) ||
					(delnode.clustersize && delnode.blocknr <= rbl->lastreserved) ||
					(dde->anodenr != ss.deleting && Nameless(&delnode) && DataOfToday(delnode.blocknr) && !SharedBlock(&delnode)))
				{
					if (mode == check || mode == info)
						adderror("Delfile anode error");
					else
					{
						fixederror("Delfile anode error");
						dde->anodenr = 0;
						volume.writeblock((cachedblock_t *)&ddblk);
					}
					break;
				}

				blocks += (uint32)(delnode.clustersize);
			}
			
			size = GetDDFileSize(dde, &high);
			if (dde->anodenr && !FileSizeCheck(size, high, blocks))
			{
				sprintf(bericht, "Delfile anode %lx error", dde->anodenr);
				if (mode == check || mode == info)
					adderror(bericht);
				else
				{
					fixederror(bericht);
					dde->anodenr = 0;
					volume.writeblock((cachedblock_t *)&ddblk);
				}
			}
		}

		if (!dde->anodenr)
			continue;

		guard = MaxAnodeChain();
		for (ddnr = dde->anodenr; ddnr; ddnr = delnode.next)
		{
			/* a failed read leaves delnode holding the previous anode,
			 * so the same ddnr would be marked used over and over
			 */
			if (!guard-- || !GetAnode(&delnode, ddnr, false))
				break;

			/* mark anodes as used */
			if (ss.stage <= anodebitmap)
				AnodeUsed(ddnr);

			/* for dde only the anodes need to be checked */
			// if (ss.stage == doubledel && isAnodeDouble(ddnr))
			//	dde->anodenr = 0;
		}
	}

	pfsfree(ddblk.data);
	return true;
}


/**************************************
 * Directory tree checker			L2
 **************************************/

struct dirstack
{
	struct dirstack *parent;
	char 	name[FNSIZE];
	uint32	anodenr;
	char	*objecttype;
};

#define pushdirstack(item) \
	(item)->parent = currentobject; \
	currentobject = (item)

#define popdirstack() \
	currentobject = currentobject->parent

struct dirstack *currentobject = NULL;
char objectname[1024] = { 0 };
char dirtype[] = "DIR ";
char filetype[] = "FILE ";
char hardlinktype[] = "HARDLINK ";
char softlinktype[] = "SOFTLINK ";
char rollovertype[] = "ROLLOVER ";
char unknowntype[] = "OBJECT ";

static void GetObjectName(void)
{
	struct dirstack *n, *ds;
	char *b = objectname;

	objectname[0] = 0;
	if (!currentobject)
		return;
	ds = NULL;
	while (ds != currentobject)
	{
		for (n = currentobject; n->parent != ds; n=n->parent);
		if (b + strlen(n->name) + 2 > objectname + sizeof(objectname))
			return;
		if (n->parent && n->parent->parent)
			b = stpcpy(b, "/");
		b = stpcpy(b, n->name);
		ds = n;
	}
}

static void fixedfileerror(char *errortxt,...)
{
	char txt[256];
	va_list parms;
	
	va_start (parms, errortxt);
	vsprintf(txt, errortxt, parms);
	
	if (currentobject)
	{
		GetObjectName();
		volume.showmsg("%s", currentobject->objecttype);
		volume.showmsg("%s", objectname);
		volume.showmsg("\n");
	}
	if (mode == check || mode == info)
		adderror(txt);
	else
		fixederror(txt);

	va_end(parms);
}

static void addfileerror(char *errortxt,...)
{
	char txt[256];
	va_list parms;

	va_start (parms, errortxt);
	vsprintf(txt, errortxt, parms);
	
	if (currentobject)
	{
		GetObjectName();
		volume.showmsg("%s", currentobject->objecttype);
		volume.showmsg("%s", objectname);
		volume.showmsg("\n");
	}
	adderror(txt);

	va_end(parms);
}

/* count a directory of more blocks for the summary, VERBOSE names it */
static void CountIndex(uint32 blocks, int state)
{
	static const char *states[] = { "indexed", "no index yet", "too large for an index", "index error" };

	ixstats.multi++;
	if (state == IXS_INDEXED)
		ixstats.indexed++;
	else if (state == IXS_TOOLARGE)
		ixstats.toolarge++;
	else if (state == IXS_ERROR)
		ixstats.errors++;
	if (ss.verbose)
	{
		GetObjectName();
		volume.showmsg("%s: %lu blocks, %s\n", objectname, (ULONG)blocks, states[state]);
	}
}

/* Check directory tree. Track bitmap if needed.
 * Returns fatal error (0 = e_none. continue and errors fixed)
 */
static error_t RepairDirTree(void)
{
	struct dirstack stackbottom = {
		NULL, "/", ANODE_ROOTDIR, dirtype };
	canode_t node = { 1 };
	error_t error;

	volume.status(0, "root", 256);
	volume.showmsg("Starting directory check\n");
	memset(&ixstats, 0, sizeof(ixstats));
	pushdirstack(&stackbottom);
	error = RepairDir(NULL, NULL);
	popdirstack();

	/* no block of the root is left, and no older copy fitted: an empty one, in another place. What was
	 * in the root gets its name in the end (Recover).
	 */
	if (error == e_remove && mode == repair && !ss.newroot && (node.blocknr = NewDirBlock(ANODE_ROOTDIR, 0, NULL)) &&
		SaveAnode(&node, ANODE_ROOTDIR))
	{
		ss.newroot = redosyntax = true;
		ss.lastpass++;
		error = e_none;
	}
	ixstats.done = !error && !aborting;
	return error;
}


/* The directory an entry of directory [parent] lost: the only directory
 * block of the reserved area with that parent that is the first block of its
 * anode, an anode that no entry of [parent] names, no object checked before
 * has and no directory on the way down to here is. 0 if there is none, or
 * more than one: nothing tells them apart.
 */
static uint32 LostDir(uint32 parent)
{
	c_dirblock_t blk;
	canode_t node;
	struct dirstack *ds;
	uint32 bloknr, nr, found = 0;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);

	/* reserved blocks start at the rootblock, so not at multiples of rescluster */
	for (bloknr = ROOTBLOCK; bloknr <= rbl->lastreserved && !aborting; bloknr += volume.rescluster)
	{
		if (volume.getblock((cachedblock_t *)&blk, bloknr) || blk.data->id != DBLKID || blk.data->parent != parent)
			continue;

		/* an older copy of a block is not the block of its anode any more */
		nr = blk.data->anodenr;
		if (!GetAnode(&node, nr, false) || node.blocknr != bloknr || IsAnodeUsed(nr) || SearchInDir(parent, nr))
			continue;

		for (ds = currentobject; ds && ds->anodenr != nr; ds = ds->parent);
		if (ds)
			continue;

		if (found)
		{
			found = 0;
			break;
		}
		found = nr;
	}

	pfsfree (blk.data);
	return aborting ? 0 : found;
}

/* The claim of the second of two objects to this anode, or data block (ClaimWaits) */
static struct twice *FindTwice(struct twice *t, uint32 anodenr)
{
	for (; t && t->anodenr != anodenr; t = t->next);
	return t;
}

/* Do two entries claim this anode since this pass? The next one decides by their dates */
static bool Contested(uint32 anodenr)
{
	struct twice *t = FindTwice(ss.twice, anodenr);

	return t && t->pass == ss.pass;
}

/* Does the first block of directory [nr] name a parent that has an entry for it, and so on up
 * to the root? With [today] not when one of them has a block that was free at the last commit.
 */
static bool InTree(uint32 nr, bool today)
{
	canode_t node;
	c_dirblock_t blk;
	uint32 steps = 1000;
	bool in = true;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (; in && nr; nr = nr == ANODE_ROOTDIR ? 0 : blk.data->parent)
		in = steps-- && GetAnode(&node, nr, false) && !(today && WasFree(node.blocknr)) &&
			!volume.getblock((cachedblock_t *)&blk, node.blocknr) && blk.data->id == DBLKID && blk.data->anodenr == nr &&
			(nr == ANODE_ROOTDIR || SearchInDir(blk.data->parent, nr));
	pfsfree(blk.data);
	return in;
}

/* Is directory [anodenr] that of another entry than this one in [parent]?
 * Of one before: its first block is in use then. Of one that may come yet:
 * the block names another parent, that has an entry for it, and so has each
 * directory up to the root (an old parent may be deleted itself). An older version
 * of a directory, that an older copy of its anode names, tells nothing. Nor does the
 * parent when two entries had it: the older one goes for its date (IsOlder).
 */
static bool DirSeen(uint32 anodenr, uint32 parent)
{
	canode_t node;
	c_dirblock_t blk;
	bool seen;

	if (ss.stage != syntax || !GetAnode(&node, anodenr, false))
		return false;
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	seen = !volume.getblock((cachedblock_t *)&blk, node.blocknr) && blk.data->id == DBLKID && blk.data->anodenr == anodenr;
	if (seen && !bg_IsItemUsed(volume.resbitmap, node.blocknr))
		seen = blk.data->parent != parent && !FindTwice(ss.twice, anodenr) && InTree(anodenr, true);
	pfsfree(blk.data);
	return seen;
}

static struct lostdir *FindLostDir(uint32 anodenr, uint32 parent)
{
	struct lostdir *d;

	for (d = ss.lostdirs; d && (d->anodenr != anodenr || d->parent != parent); d = d->next);
	return d;
}

static struct lostdir *NewLostDir(uint32 anodenr, uint32 parent)
{
	struct lostdir *d = pfscalloc(1, sizeof(*d));

	d->next = ss.lostdirs;
	d->anodenr = anodenr;
	d->parent = parent;
	return ss.lostdirs = d;
}

/* Hash of a dstring name as the handler's NameHash: bytes uppercased the way
 * intltoupper does it, h = h * 33 + c
 */
static uint32 NameHash(UBYTE *dstr)
{
	uint32 h = 0;
	UBYTE len = *dstr++, c;

	while (len--)
	{
		c = *dstr++;
		if ((c >= 0x61 && c <= 0x7a) || (c >= 0xe0 && c <= 0xf6) || (c >= 0xf8 && c <= 0xfe))
			c -= 0x20;
		h = (h << 5) + h + c;
	}
	return h;
}

static int CmpAnode(const void *a, const void *b)
{
	uint32 x = *(const uint32 *)a, y = *(const uint32 *)b;

	return x < y ? -1 : x > y;
}

/* Reads the block of anode nr: is it one of directory dir? The chain of a directory that waits for an older copy
 * of a block names others too, or block 0: nothing of those is taken for its own, or written
 */
static bool OfDir(uint32 nr, uint32 dir, canode_t *node, c_dirblock_t *blk)
{
	return GetAnode(node, nr, false) && node->blocknr <= rbl->lastreserved && !volume.getblock((cachedblock_t *)blk, node->blocknr) &&
		blk->data->id == DBLKID && blk->data->anodenr == dir;
}

/* The index or root block with tag at anode nr of the directory, read into
 * blk; false if it is not one
 */
static bool LoadDirNode(uint32 nr, UWORD tag, uint32 mainanodenr, uint32 max, uint32 epoch,
	c_dirblock_t *blk)
{
	canode_t node;
	struct ixnode *n = (struct ixnode *)blk->data->entries;
	uint32 i;

	if (!nr || !OfDir(nr, mainanodenr, &node, blk))
		return false;
	if (blk->data->not_used != tag || n->zero ||
		n->count > max || blk->data->datestamp < epoch)
		return false;
	/* the key of the first item is not used: it takes every lower hash */
	for (i = 2; i < n->count; i++)
		if (n->item[i].key <= n->item[i - 1].key)
			return false;
	return true;
}

/* Check an indexed directory (PFS\3): the first block has tag 0 and names
 * the index, an index block or a root block over index blocks, with items
 * sorted by key. Each item names a leaf (tag IXT_LEAF) whose entries are
 * sorted by hash within the range of the item. The chain holds every block
 * the index names, and every block of it but the first is one of them. A
 * directory without an index has blocks with tag 0, and leaves and index or
 * root blocks that an unfinished reindex left. An index or root block written
 * before indexing was last switched on (index_epoch) is not valid.
 * Repair drops the index: the first block names none, and the index, root
 * and leaf blocks become blocks with tag 0, which the handler scans as
 * before. RelinkIndex ran before it and put back what the chain had lost.
 */
static error_t CheckIndex(uint32 mainanodenr)
{
	canode_t node;
	c_dirblock_t head, blk, root, idx;
	struct direntry *de;
	struct ixnode *ixr, *ixi, one;
	uint32 anodenr, ptr, guard, max, nleaves = 0, nparts, j, i, key, prev, lo, hi, *leaves = NULL,
		*parts = NULL, nblocks = 0, nfound = 0;
	bool valid = true, first, inrange, lohas;
	/* without the extension that holds the epoch no index is valid */
	uint32 epoch = rext.data ? rext.data->index_epoch : rbl->datestamp + 1;
	error_t error = e_none;

	root.data = idx.data = NULL;
	head.data = pfscalloc(1, SIZEOF_RESBLOCK);
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	max = (SIZEOF_RESBLOCK - offsetof(dirblock_t, entries) - sizeof(struct ixnode)) / sizeof(struct ixitem);
	if (!head.data || !blk.data)
		goto done;
	head.mode = blk.mode = root.mode = idx.mode = check;

	if (!OfDir(mainanodenr, mainanodenr, &node, &head))
		goto done;
	ptr = IX_INDEX(head.data);
	if (head.data->not_used)
		valid = false;
	/* one from before the last switch on, or one that got entries or was freed while indexing
	 * was off: the handler does not use it, the directory waits for its reindex */
	if (mode != repair && ptr && (!OfDir(ptr, mainanodenr, &node, &blk) ||
		!IX_ISMETA(blk.data) || blk.data->datestamp < epoch))
		ptr = 0;

	/* the root block, or the single index block it stands for */
	nparts = 0;
	if (valid && ptr)
	{
		/* the buffers of an index, only for a directory that names one */
		root.data = pfscalloc(1, SIZEOF_RESBLOCK);
		idx.data = pfscalloc(1, SIZEOF_RESBLOCK);
		parts = pfscalloc(max + 1, sizeof(uint32));
		if (!root.data || !idx.data || !parts)
			goto done;
		if (LoadDirNode(ptr, IXT_ROOT, mainanodenr, max, epoch, &root))
		{
			ixr = (struct ixnode *)root.data->entries;
			if (!ixr->count)
				valid = false;
		}
		else
		{
			one.count = 1;
			ixr = &one;
		}
		/* each index block names at most max leaves */
		if (valid && !(leaves = pfscalloc(ixr->count * max + 1, sizeof(uint32))))
			goto done;
		for (j = 0; valid && j < ixr->count; j++)
		{
			parts[nparts++] = ixr == &one ? ptr : ixr->item[j].anodenr;
			if (!LoadDirNode(parts[nparts - 1], IXT_INDEX, mainanodenr, max, epoch, &idx))
			{
				valid = false;
				break;
			}
			ixi = (struct ixnode *)idx.data->entries;
			if ((ixr->count > 1 && !ixi->count) ||
				(ixr != &one && j && ixi->count && ixi->item[0].key < ixr->item[j].key) ||
				(ixr != &one && j && ixi->count > 1 && ixi->item[1].key <= ixr->item[j].key))
			{
				valid = false;
				break;
			}
			for (i = 0; valid && i < ixi->count; i++)
			{
				/* the range of the item: from its key, the first item of an
				 * index block from its root item, the very first one from 0 */
				lohas = i || (ixr != &one && j);
				lo = i ? ixi->item[i].key : (ixr != &one ? ixr->item[j].key : 0);
				hi = i + 1 < ixi->count ? ixi->item[i + 1].key :
					(ixr != &one && j + 1 < ixr->count ? ixr->item[j + 1].key : 0);
				inrange = i + 1 < ixi->count || (ixr != &one && j + 1 < ixr->count);
				if (!OfDir(ixi->item[i].anodenr, mainanodenr, &node, &blk) || blk.data->not_used != IXT_LEAF)
				{
					valid = false;
					break;
				}
				leaves[nleaves++] = ixi->item[i].anodenr;
				first = true;
				prev = 0;
				for (de = FIRSTENTRY(&blk); valid && DirEntryFits(de, &blk, 0) && de->next; de = NEXTENTRY(de))
				{
					if (offsetof(struct direntry, startofname) + de->nlength > de->next)
					{
						valid = false;
						break;
					}
					key = NameHash(&de->nlength);
					if ((!first && key < prev) || (lohas && key < lo) || (inrange && key >= hi))
						valid = false;
					prev = key;
					first = false;
				}
				if (!DirEntryFits(de, &blk, 0))
					valid = false;
			}
		}
	}
	if (nleaves > 1)
		qsort(leaves, nleaves, sizeof(uint32), CmpAnode);
	for (i = 1; i < nleaves; i++)
		if (leaves[i] == leaves[i - 1])
			valid = false;

	/* the other blocks */
	guard = MaxAnodeChain();
	GetAnode(&node, mainanodenr, false);
	for (anodenr = node.next; anodenr && guard--; anodenr = node.next)
	{
		if (!OfDir(anodenr, mainanodenr, &node, &blk))
			goto done;
		nblocks++;
		if (!ptr)
		{
			/* without an index: tag 0, or a leaf or meta block that an
			 * unfinished reindex left; one can have got entries while indexing was off */
			if (blk.data->not_used && blk.data->not_used < IXT_LEAF)
				valid = false;
			continue;
		}
		if (IX_ISMETA(blk.data))
		{
			for (j = 0; j < nparts && parts[j] != anodenr; j++)
				;
			if (anodenr != ptr && j == nparts)
				valid = false;
			nfound++;
			continue;
		}
		/* an empty block with tag 0 that the handler could not free yet */
		if (!blk.data->not_used && !blk.data->entries[0])
			continue;
		if (blk.data->not_used != IXT_LEAF ||
			!nleaves || !bsearch(&anodenr, leaves, nleaves, sizeof(uint32), CmpAnode))
			valid = false;
		nfound++;
	}
	/* the chain misses a block that the index names */
	if (valid && ptr && nfound != nleaves + nparts + (ixr != &one))
		valid = false;

	if (valid && ptr)
	{
		CountIndex(nblocks + 1, IXS_INDEXED);
		goto done;
	}
	/* no valid index: an error in check, else the handler indexes it unless too long */
	if (nblocks)
		CountIndex(nblocks + 1, !valid && mode != repair ? IXS_ERROR :
			nblocks > IX_MAXCHAIN(max) ? IXS_TOOLARGE : IXS_NONE);
	if (valid)
		goto done;
	if (mode != repair)
	{
		addfileerror("Directory index does not agree with the directory blocks");
		goto done;
	}
	fixedfileerror("Directory index dropped, the directory is scanned");
	head.data->not_used = 0;
	IX_INDEX(head.data) = 0;
	volume.writeblock((cachedblock_t *)&head);
	/* the index, root and leaf blocks become blocks with tag 0 */
	guard = MaxAnodeChain();
	GetAnode(&node, mainanodenr, false);
	for (anodenr = node.next; anodenr && guard--; anodenr = node.next)
	{
		if (!OfDir(anodenr, mainanodenr, &node, &blk))
			break;
		if (blk.data->not_used)
		{
			blk.data->not_used = 0;
			volume.writeblock((cachedblock_t *)&blk);
		}
	}

done:
	pfsfree(head.data);
	pfsfree(blk.data);
	pfsfree(root.data);
	pfsfree(idx.data);
	pfsfree(leaves);
	pfsfree(parts);
	return error;
}

/* Links the blocks that the index of the directory names, but its chain of
 * anodes does not reach, behind the first one, in the order of the index.
 * Not behind the last: a damaged chain can go on in that of another object.
 * What cannot be read is left to CheckIndex.
 */
static void RelinkIndex(uint32 mainanodenr)
{
	canode_t head, node;
	c_dirblock_t blk;
	struct ixnode *n;
	uint32 ptr, epoch, max, guard, i, j, nindex, count = 0, *nrs = NULL, *sorted = NULL, *hit;
	uint8 *met = NULL;
	bool linked = false;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	blk.mode = check;
	n = (struct ixnode *)blk.data->entries;
	epoch = rext.data ? rext.data->index_epoch : rbl->datestamp + 1;
	max = (SIZEOF_RESBLOCK - offsetof(dirblock_t, entries) - sizeof(struct ixnode)) / sizeof(struct ixitem);
	if (!OfDir(mainanodenr, mainanodenr, &head, &blk) || blk.data->not_used || !(ptr = IX_INDEX(blk.data)))
		goto done;

	/* the root block, the index blocks, then their leaves */
	nindex = LoadDirNode(ptr, IXT_ROOT, mainanodenr, max, epoch, &blk) ? n->count : 0;
	nrs = pfscalloc(1 + (nindex ? nindex : 1) * (max + 1), sizeof(uint32));
	nrs[count++] = ptr;
	for (i = 0; i < nindex; i++)
		nrs[count++] = n->item[i].anodenr;
	for (j = nindex ? 1 : 0, nindex = count; j < nindex; j++)
		if (LoadDirNode(nrs[j], IXT_INDEX, mainanodenr, max, epoch, &blk))
			for (i = 0; i < n->count; i++)
				nrs[count++] = n->item[i].anodenr;

	sorted = pfscalloc(count, sizeof(uint32));
	met = pfscalloc(count, 1);
	memcpy(sorted, nrs, count * sizeof(uint32));
	qsort(sorted, count, sizeof(uint32), CmpAnode);
	node.next = head.next;
	for (guard = MaxAnodeChain(); node.next && guard && GetAnode(&node, node.next, false); guard--)
		if ((hit = bsearch(&node.nr, sorted, count, sizeof(uint32), CmpAnode)))
			met[hit - sorted] = 1;
	for (i = count; i--; )
	{
		hit = bsearch(&nrs[i], sorted, count, sizeof(uint32), CmpAnode);
		if (met[hit - sorted] || !GetAnode(&node, nrs[i], true) || !OfDir(nrs[i], mainanodenr, &node, &blk) ||
			node.clustersize != 1 || (blk.data->not_used != IXT_LEAF && !IX_ISMETA(blk.data)))
			continue;
		met[hit - sorted] = 1;
		node.next = head.next;
		SaveAnode(&node, node.nr);
		head.next = node.nr;
		linked = true;
	}
	if (linked)
	{
		SaveAnode(&head, mainanodenr);
		fixedfileerror("Directory blocks of the index put back into the chain");
	}

done:
	pfsfree(blk.data);
	pfsfree(nrs);
	pfsfree(sorted);
	pfsfree(met);
}

/* Does a directory that lost a block wait for an older copy of it, until the end of the pass
 * (RestoreDirs)? Only once.
 */
static bool DirWaits(uint32 anodenr, uint32 parent)
{
	struct lostdir *d;

	if (ss.stage != syntax)
		return false;
	if (!(d = FindLostDir(anodenr, parent)))
	{
		d = NewLostDir(anodenr, parent);
		d->waits = true;
	}
	return d->waits;
}

/* A hard link is there without its object, or an object without a link of it, or a file has other
 * blocks than its size says. As long as blocks of directories come back the other one can be there, or
 * the entry of today with the right size: REPAIR leaves them as they are.
 */
static bool LinksWait(void)
{
	return mode == repair && !ss.owned && (ss.links = true);
}

/* There was no copy left to take. When links wait one more pass decides about them, with what this one
 * knows of all objects (TakesObject).
 */
static bool SettleLinks(void)
{
	if (!ss.links)
		return false;
	ss.owned = volume.anodebitmap;
	volume.anodebitmap = NULL;
	ss.lastpass++;
	return redosyntax = true;
}

/* as the handler compares names (intltoupper) */
static uint8 Upper(uint8 c)
{
	return (c >= 'a' && c <= 'z') || (c >= 0xe0 && c < 0xff && c != 0xf7) ? c - 0x20 : c;
}

static bool SameName(struct direntry *a, struct direntry *b)
{
	int i;

	if (a->nlength != b->nlength)
		return false;
	for (i = 0; i < a->nlength && Upper((&a->startofname)[i]) == Upper((&b->startofname)[i]); i++);
	return i == a->nlength;
}

/* Read this block when it is one of directory [dir] that this pass found */
static bool FoundBlock(c_dirblock_t *blk, uint32 blocknr, uint32 dir)
{
	return bg_IsItemUsed(volume.resbitmap, blocknr) && !volume.getblock((cachedblock_t *)blk, blocknr) &&
		blk->data->id == DBLKID && blk->data->anodenr == dir;
}

/* The entry of directory [dir] with the name of this one, in a block that this pass found; read to
 * [blk]. NULL without one.
 */
static struct direntry *NamedEntry(uint32 dir, struct direntry *like, c_dirblock_t *blk)
{
	canode_t node;
	struct direntry *de;

	for (node.next = dir; node.next && GetAnode(&node, node.next, false); )
		if (FoundBlock(blk, node.blocknr, dir))
			for (de = FIRSTENTRY(blk); de->next; de = NEXTENTRY(de))
				if (SameName(de, like))
					return de;
	return NULL;
}

static bool NameTaken(uint32 dir, struct direntry *like)
{
	c_dirblock_t blk;
	bool taken;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	taken = NamedEntry(dir, like, &blk) != NULL;
	pfsfree(blk.data);
	return taken;
}

/* Is it an entry with its name inside of it? CHECK leaves a damaged one as it is */
static bool HasName(struct direntry *de, c_dirblock_t *blk)
{
	return DirEntryFits(de, blk, 1) && de->next && de->next > offsetof(struct direntry, startofname) + de->nlength;
}

/* An older block of a directory, left by a lost write or brought back by RestoreDirs, can name an
 * object as another one is named today. Nobody could open the second of two entries with one name:
 * the one in the older block goes. A block newer than the rootblock is from before a format, the
 * oldest. A table of hashes tells which names are worth a search.
 */
static void DropTwins(uint32 dir)
{
	canode_t node, front;
	c_dirblock_t blk, other;
	struct direntry *de, *twin;
	uint8 *seen;
	uint32 hash;
	int i;

	if (!GetAnode(&node, dir, false) || !node.next)
		return;
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	other.data = pfscalloc(1, SIZEOF_RESBLOCK);
	seen = pfscalloc(1, 0x8000);
	for (node.next = dir; node.next && GetAnode(&node, node.next, false); )
	{
		if (!FoundBlock(&blk, node.blocknr, dir))
			continue;
		for (de = FIRSTENTRY(&blk); HasName(de, &blk); )
		{
			for (hash = i = 0; i < de->nlength; i++)
				hash = hash * 31 + Upper((&de->startofname)[i]);
			hash &= 0x3ffff;
			twin = NULL;
			if (seen[hash >> 3] & 1 << (hash & 7))
				for (front.next = dir; !twin && front.next != node.nr && GetAnode(&front, front.next, false); )
				{
					/* two anodes can name one block: the second goes in the next pass (RepairDir) */
					if (front.blocknr == node.blocknr || !FoundBlock(&other, front.blocknr, dir))
						continue;
					for (twin = FIRSTENTRY(&other); HasName(twin, &other) && !SameName(twin, de); twin = NEXTENTRY(twin));
					if (!HasName(twin, &other))
						twin = NULL;
				}
			seen[hash >> 3] |= 1 << (hash & 7);
			if (twin)
			{
				fixedfileerror("Removing corrupt directory entry");
				if (mode == repair)
				{
					redosyntax = true;
					ss.lastpass++;
					if (rbl->datestamp - blk.data->datestamp >= rbl->datestamp - other.data->datestamp)
					{
						RemoveDirEntry(de, &blk);
						continue;
					}
					RemoveDirEntry(twin, &other);
				}
			}
			de = NEXTENTRY(de);
		}
	}
	pfsfree(seen);
	pfsfree(other.data);
	pfsfree(blk.data);
}

/* Two objects claim [nr], and the one with the newer date is right. This one, of [date], came second:
 * it waits for the next pass, that knows the dates. Only once, but when a block came back in between
 * the older one can be first in that: the newer one waits again, now with its own date.
 */
static bool ClaimWaits(struct twice **list, uint32 nr, uint32 date)
{
	struct twice *t = FindTwice(*list, nr);

	if (mode != repair || ss.stage != syntax || date > rbl->datestamp || (t && t->pass != ss.pass && date <= t->datestamp))
		return false;
	if (!t || t->pass != ss.pass)
		ss.lastpass += !*list || (*list)->pass != ss.pass;
	if (!t)
	{
		t = pfscalloc(1, sizeof(*t));
		t->next = *list;
		t->anodenr = nr;
		*list = t;
	}
	t->pass = ss.pass;
	t->datestamp = max(t->datestamp, date);
	return redosyntax = true;
}

/* An entry in [blk] is sound, but another one that came before has its object [anodenr]. When a drive
 * loses a write to a directory, an older block of the same directory can be in this place: what its
 * entries name others have by now. The entry in the newer block is the right one, the older one goes
 * in the next pass (IsOlder).
 */
static bool NewerWaits(uint32 anodenr, c_dirblock_t *blk)
{
	return ClaimWaits(&ss.twice, anodenr, blk->data->datestamp);
}

/* How new is what a file with its entry in [blk] says with this anode? As the older of the two blocks:
 * the handler writes both when the file gets a block. The one with the anode is written again for
 * others, too, also when the file is deleted and only an old block of the directory has its entry.
 * A block newer than the rootblock is from before a format: nothing is older.
 */
static uint32 ClaimDate(uint32 anodenr, c_dirblock_t *blk)
{
	uint32 a = AnodeDate(anodenr), d = blk->data->datestamp;

	return max(a, d) > rbl->datestamp ? 0 : min(a, d);
}

/* Has another file a data block of this anode, and is that newer (ClaimDate)? This one is from before
 * the other file got the block: from an older copy, or the drive lost a write.
 */
static bool OthersBlock(canode_t *node, c_dirblock_t *blk)
{
	struct twice *t;

	for (t = ss.blocks; t && (t->anodenr - node->blocknr >= node->clustersize || t->datestamp <= ClaimDate(node->nr, blk)); t = t->next);
	return t != NULL;
}

/* Does a newer entry have the object of this one in [blk]? A block newer than the rootblock is from
 * before a format.
 */
static bool IsOlder(struct direntry *de, c_dirblock_t *blk)
{
	struct twice *t = FindTwice(ss.twice, de->anode);

	return t && (blk->data->datestamp < t->datestamp || blk->data->datestamp > rbl->datestamp);
}

/* Did this pass find directory [dir] in one that got an older copy? */
static bool FoundInOlder(uint32 dir)
{
	struct lostdir *d;

	for (d = ss.lostdirs; d && !(d->older && DirFound(dir, d->anodenr)); d = d->next);
	return d != NULL;
}

static error_t RepairDir(struct direntry *de, c_dirblock_t *parent)
{
	uint32 mainanodenr, anodenr, parentanodenr, guard, loopend;
	canode_t dirnode;
	struct dirstack *ds;
	error_t error = e_none;

	stats.numdirs++;
	if (de)
	{
		volume.status(0, currentobject->name, 0);
		if (ss.verbose)
		{
			volume.showmsg("DIR ");
			volume.showmsg("%s", currentobject->name);
			volume.showmsg("\n");
		}
	}

	parentanodenr = parent ? parent->data->anodenr : 0;
	mainanodenr = de ? de->anode : ANODE_ROOTDIR;

	/* an entry naming no directory, one above it or one another entry has gets
	 * the directory it lost, when the blocks tell which that is; else the
	 * entry goes, that directory stays
	 */
	if (de)
	{
		for (ds = currentobject->parent; ds && ds->anodenr != mainanodenr; ds = ds->parent);
		/* An entry of [parent] before this one has the directory. With another name this one may
		 * have lost its own (LostDir). Or an older copy brought back the entry it had before it
		 * was moved to here.
		 */
		if (!ds && mode == repair && ss.stage == syntax && (DirFound(mainanodenr, parentanodenr) ?
			NameTaken(parentanodenr, de) || !LostDir(parentanodenr) : FoundInOlder(mainanodenr)) &&
			NewerWaits(mainanodenr, parent))
			return e_none;
		if (ds || !mainanodenr || DirSeen(mainanodenr, parentanodenr) ||
			/* or it has the anode of a file, and a directory here lost its entry */
			(mode == repair && ss.stage == syntax && GetAnode(&dirnode, mainanodenr, false) && FilesAnode(&dirnode) &&
				LostDir(parentanodenr)))
		{
			if (!(mainanodenr = LostDir(parentanodenr)))
			{
				/* half a search decides nothing: the entry stays as it is */
				if (aborting)
					return e_none;
				fixedfileerror(ds ? "Directory entry loops back to a directory above it" :
					"Directory entry names the directory of another entry");
				return e_remove;
			}
			de->anode = currentobject->anodenr = mainanodenr;
			volume.writeblock((cachedblock_t *)parent);
			fixedfileerror("Directory entry set to its lost directory");
		}

		/* only of an entry that stays: the links get its directory */
		RepairLinkChain(de, parent);
	}

	/* a chain that loops back is cut behind its last new anode, before
	 * any block is checked twice
	 */
	if ((loopend = ChainLoopEnd(mainanodenr)))
	{
		if (mode == repair && GetAnode(&dirnode, loopend, true))
		{
			fixedfileerror("Directory anode chain loops, cut");
			dirnode.next = 0;
			SaveAnode(&dirnode, loopend);
			/* the walk goes on into what RelinkIndex links behind it */
			loopend = 0;
		}
		else
			addfileerror("Directory anode chain loops");
	}

	/* before the blocks are checked and marked used */
	if (mode == repair && rbl->disktype == ID_PFS3_DISK)
		RelinkIndex(mainanodenr);

	guard = MaxAnodeChain();
	for (anodenr = mainanodenr; anodenr; anodenr = anodenr == loopend ? 0 : dirnode.next)
	{
		if (!guard--)
		{
			addfileerror("Directory anode chain does not end");
			return e_remove;
		}

		/* get anode; what the chain names next can be none: it ends there, the blocks before it stay */
		if (!GetAnode(&dirnode, anodenr, true))
		{
			if (mode != repair || DeleteAnode(mainanodenr, anodenr) != e_none)
				return e_remove;
			fixedfileerror("Removing corrupt directory block");
			return e_none;
		}

		/* an anode from an older copy of its block (RepairAnodeBlock) names an older block of
		 * the directory: with that a file moved since would lose its entry of today. Or it
		 * names one that had its turn: all in there would be taken for doubles, and go
		 */
		enterblock(dirnode.blocknr);
		if ((ss.stage == syntax && bg_IsItemUsed(volume.resbitmap, dirnode.blocknr)) ||
			(WasFree(dirnode.blocknr) && DirWaits(mainanodenr, parentanodenr)))
			error = e_remove;
		else
			error = RepairDirBlock(dirnode.blocknr, mainanodenr, parentanodenr);
		exitblock();

		/* the anode is this directory's only when its block is */
		if ((error == e_none || error == e_empty) && dirnode.clustersize != 1)
		{
			fixedfileerror("Directory anode has illegal clustersize");
			dirnode.clustersize = 1;
			SaveAnode(&dirnode, anodenr);
		}
		switch (error)
		{
			case e_empty:
				
				// BUG: an empty leading dirblock cannot be freed like
				// that, the anodes have to moved!
				//
				// if (!dirnode.next)
				// {
					ResBlockUsed(dirnode.blocknr);
					AnodeUsed(anodenr);
					error = e_none;
					break;
				// }
				//
				// fixedfileerror("Empty directory block");
				
			case e_remove:

				/* only the block goes, the directory with it only when it
				 * was its last block
				 */
				if (mode == repair && !DirWaits(mainanodenr, parentanodenr))
				{
					fixedfileerror("Removing corrupt directory block");
					if (DeleteAnode(mainanodenr, anodenr) != e_none)
						return e_remove;
					/* the head anode now holds the next block */
					if (anodenr == mainanodenr)
						dirnode.next = anodenr;
				}
				else
				{
					addfileerror("Corrupt directory block");
					/* one behind it can be a file's by now, when the chain is from an older copy;
					 * the first one, when the entry is. The entry of the file is right then,
					 * whatever their dates say
					 */
					if (anodenr == mainanodenr && ((mode == repair && OfFile(&dirnode)) ||
						(AnodeUsed(anodenr) && mode == repair && (FilesAnode(&dirnode) || !NewerWaits(anodenr, parent)))))
					{
						/* the other one keeps it: no copy of this directory goes there */
						FindLostDir(mainanodenr, parentanodenr)->waits = false;
						return e_remove;
					}
				}

				error = e_none;
				break;

			case e_none:

				ResBlockUsed(dirnode.blocknr);
				AnodeUsed(anodenr);
				break;

			default:

				KillReservedBitmap();
		}

		if ((error != e_none) || aborting)
			return error;
	}

	/* CHECK leaves a chain that loops as it is */
	if (ss.stage == syntax && (mode == repair || !loopend))
		DropTwins(mainanodenr);
	if (rbl->disktype == ID_PFS3_DISK)
		return CheckIndex(mainanodenr);
	return e_none;
}

/* Is there a usable entry at 'de'? The entry chain is walked by adding
 * de->next, a byte straight off the disk, so every step has to be checked
 * against the end of the block: a corrupt chain used to walk off the end
 * of the block buffer and get parsed, repaired and written from there.
 * A zero 'next' is the end-of-chain marker and always 'fits'. With room 1
 * the 'next' byte of the entry after it has to be inside the block too, as
 * the handler demands; a search takes room 0, since the repair may still
 * move the entry up.
 */
static bool DirEntryFits(struct direntry *de, c_dirblock_t *blk, int room)
{
	uint8 *base = (uint8 *)blk->data;
	uint8 *end  = base + SIZEOF_RESBLOCK;
	uint8 *p    = (uint8 *)de;

	if (p < base + offsetof(dirblock_t, entries) || p >= end)
		return false;
	if (!de->next)
		return true;
	return (p + offsetof(struct direntry, startofname) <= end) &&
		   (p + de->next + room <= end);
}

/* Two for each sound entry from 'de' on up to the first that cannot be one,
 * and one more when the chain ends there as it should.
 */
static int CountEntries(struct direntry *de, c_dirblock_t *blk)
{
	static const BYTE types[] = { ST_FILE, ST_USERDIR, ST_LINKFILE, ST_LINKDIR, ST_SOFTLINK, ST_ROLLOVERFILE };
	int n, name;

	for (n = 0; DirEntryFits(de, blk, 1); n += 2, de = NEXTENTRY(de))
	{
		if (!de->next)
			return n + 1;
		name = offsetof(struct direntry, startofname) + de->nlength;
		if ((de->next & 1) || !de->nlength || name >= de->next || name + *FILENOTE(de) >= de->next ||
			!memchr(types, de->type, sizeof(types)))
			break;
	}
	return n;
}

/* Is 'len' what the entry needs? 'min' is the size up to the filenote; behind
 * it are the extra fields and last the word that has one bit for each of them.
 */
static bool EntryLengthFits(struct direntry *de, uint32 len, uint32 min)
{
	uint16 flags;

	if (!(rbl->options & MODE_DIR_EXTENSION))
		return len == min;
	min += 2;
	if (len < min)
		return false;
	for (flags = *(uint16 *)((uint8 *)de + len - 2); flags; flags &= flags - 1)
		min += 2;
	return len == min;
}

/* A damaged length makes garbage of all entries behind it, and the repair
 * would remove them. The length follows from the rest of the entry: it is
 * taken when it leads to more entries than the one on the disk. A name or
 * filenote longer than allowed is damaged itself and tells no length.
 * Returns true when the length changed; writing the block is left to the caller.
 */
static bool RepairEntryLength(struct direntry *de, c_dirblock_t *dirblk)
{
	uint8 *end = (uint8 *)dirblk->data + SIZEOF_RESBLOCK;
	uint32 min, len;
	uint8 old, best;
	int n, most = -1;

	if ((uint8 *)(de + 1) > end || !(old = best = de->next) || de->nlength >= FNSIZE ||
		FILENOTE(de) >= end || *FILENOTE(de) > CMSIZE)
		return false;
	min = (sizeof(struct direntry) + de->nlength + *FILENOTE(de)) & 0xfffe;

	if (!(old & 1) && old >= sizeof(struct direntry) && DirEntryFits(de, dirblk, 1))
	{
		if (EntryLengthFits(de, old, min))
			return false;
		most = CountEntries(NEXTENTRY(de), dirblk);
		/* an entry may be longer than it needs: only more entries count against that */
		if (old >= min)
			most |= 1;
	}

	/* longest first: the zero bytes of an extra field look like a shorter entry at the end */
	for (len = MAX_ENTRYSIZE; len >= min; len -= 2)
	{
		de->next = len;
		if (DirEntryFits(de, dirblk, 1) && EntryLengthFits(de, len, min) && (n = CountEntries(NEXTENTRY(de), dirblk)) > most)
		{
			most = n;
			best = len;
		}
	}

	de->next = best;
	return best != old;
}

/* The byte that makes the name of an entry one that no program can open: the length of an
 * empty one, a zero or a character that separates names. NULL without one.
 */
static uint8 *BadName(struct direntry *de)
{
	uint8 *c = &de->nlength, *end = c + de->nlength;

	if (!de->nlength)
		return c;
	while (c++ < end)
		if (!*c || *c == '/' || *c == ':')
			return c;
	return NULL;
}

/* A bad sector, a hole or old data took an entry from [gone] on, with a part of its name. The
 * newest older copy of the block that has the entry gives the rest, or only the name when the
 * entry has another length since; what no name can have after that becomes '_'. False when
 * nothing is left to go by: its anode or the size of a file went too.
 */
static bool RepairName(struct direntry *de, c_dirblock_t *dirblk, uint8 *gone)
{
	uint8 *sector = (uint8 *)de + 512 - ((uint8 *)de - (uint8 *)dirblk->data) % 512;
	struct direntry *old;
	c_dirblock_t blk;
	canode_t node;
	uint32 nr, date = 0;
	int left, front, rest;

	/* what is lost starts with a sector, but not one before a length that is there */
	if (sector < gone && (sector > &de->nlength || !de->nlength))
		gone = sector;
	left = gone - (uint8 *)de;
	if (left < (de->type == ST_USERDIR ? offsetof(struct direntry, fsize) : offsetof(struct direntry, creationday)) ||
		offsetof(struct direntry, startofname) + de->nlength >= de->next || CheckAnode(&node, de->anode, true))
		return false;

	/* of the name, with its length in front */
	front = gone > &de->nlength ? min(gone - &de->nlength, de->nlength + 1) : 0;
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (nr = ROOTBLOCK; nr <= rbl->lastreserved && !aborting; nr += volume.rescluster)
	{
		if (volume.getblock((cachedblock_t *)&blk, nr) || blk.data->id != DBLKID || blk.data->anodenr != dirblk->data->anodenr ||
			blk.data->datestamp < date || blk.data->datestamp >= dirblk->data->datestamp || !(CountEntries(FIRSTENTRY(&blk), &blk) & 1))
			continue;
		for (old = FIRSTENTRY(&blk); old->next; old = NEXTENTRY(old))
			if (old->type == de->type && old->anode == de->anode &&
				(front ? !memcmp(&old->nlength, &de->nlength, front) : old->next == de->next))
			{
				rest = (old->next == de->next ? de->next : offsetof(struct direntry, startofname) + de->nlength) - left;
				if (rest > 0)
					memcpy(gone, (uint8 *)old + left, rest);
				date = blk.data->datestamp;
			}
	}
	pfsfree(blk.data);

	/* half a search decides nothing */
	if (!aborting)
		while ((gone = BadName(de)))
			*gone = gone == &de->nlength ? 1 : '_';
	return true;
}

/* Of a directory block with a bad sector the entries in front of it stay, and one that runs
 * into it when enough of it is left (RepairName). False when what can be read does not tell
 * that the block is this directory's, or when the disk does not take it back.
 */
static bool KeepEntries(uint32 bloknr, uint32 anodenr)
{
	c_dirblock_t blk = { bloknr, check };
	struct direntry *de;
	uint32 bytes;
	uint8 *bad;
	bool keep, lost;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	bytes = ReadFront(blk.data, bloknr);
	bad = (uint8 *)blk.data + bytes;
	keep = blk.data->id == DBLKID && blk.data->anodenr == anodenr &&
		c_ClearBlock(volume.firstblock + bloknr + bytes / volume.blocksize, SIZEOF_RESBLOCK - bytes);
	if (keep)
	{
		de = FIRSTENTRY(&blk);
		/* an odd length is evened as in RepairDirEntry: no odd address for a 68000 */
		while (RepairEntryLength(de, &blk), (uint8 *)de < bad && (de->next &= ~1) && (uint8 *)NEXTENTRY(de) <= bad)
			de = NEXTENTRY(de);

		/* one runs into the bad sector; when the last one ends there, more may have followed */
		lost = (uint8 *)de == bad || de->next;
		if ((uint8 *)de < bad && !RepairName(de, &blk, bad))
			de->next = 0;
		volume.writeblock((cachedblock_t *)&blk);
		if (lost)
		{
			redosyntax = true;	/* a link to a lost entry may have been checked already */
			fixedfileerror("Directory entry chain runs past the end of block %lu, cut", bloknr);
		}
		else
			fixederror(NULL);
	}
	pfsfree (blk.data);
	return keep;
}

static error_t RepairDirBlock(uint32 bloknr, uint32 anodenr, uint32 parent)
{
	c_dirblock_t dirblk;
	struct direntry *entry;
	error_t error;

	/* get block */
	dirblk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	if ((error = volume.getblock((cachedblock_t *)&dirblk, bloknr)))
	{
		pfsfree (dirblk.data);
		return error == e_read_error && mode == repair && KeepEntries(bloknr, anodenr) ?
			RepairDirBlock(bloknr, anodenr, parent) : e_remove;
	}

	/* The block has three marks of this directory: its id, the anode and the
	 * parent. Two of them vouch for a wrong third. An anode number is wrong
	 * only when no directory can ever have had it (an anode block has no such
	 * slot): else it may be a block of another directory, or of a deleted one,
	 * and its entries would take the files from where they are now.
	 */
	if (dirblk.data->parent == parent)
	{
		if (dirblk.data->anodenr == anodenr && dirblk.data->id != DBLKID &&
			OnlyIdLost(dirblk.data->id, dirblk.data->datestamp))
		{
			dirblk.data->id = DBLKID;
			volume.writeblock((cachedblock_t *)&dirblk);
			fixedfileerror("Directory block id restored");
		}
		else if (dirblk.data->id == DBLKID && dirblk.data->anodenr != anodenr &&
			(dirblk.data->anodenr & 0xffff) >= ANODES_PER_BLOCK)
		{
			dirblk.data->anodenr = anodenr;
			volume.writeblock((cachedblock_t *)&dirblk);
			fixedfileerror("Wrong anode of directory block %lu", bloknr);
		}
	}

	/* check dirblock */
	if (dirblk.data->id != DBLKID || dirblk.data->anodenr != anodenr)
	{
		pfsfree (dirblk.data);
		return e_remove;
	}
	/* the block is this directory's: only its parent field is wrong */
	if (dirblk.data->parent != parent)
	{
		dirblk.data->parent = parent;
		volume.writeblock((cachedblock_t *)&dirblk);
		fixedfileerror("Wrong parent of directory block %lu", bloknr);
	}
	
	entry = (struct direntry *)dirblk.data->entries;

	while (!aborting)
	{
		if (ss.stage == syntax && RepairEntryLength(entry, &dirblk))
		{
			volume.writeblock((cachedblock_t *)&dirblk);
			fixedfileerror("Wrong directory entry length");
		}
		if (!DirEntryFits(entry, &dirblk, 1) || !entry->next)
			break;
		if ((error = RepairDirEntry(entry, &dirblk)))
		{
			if (mode == repair)
			{
				redosyntax = true;
				fixedfileerror("Removing corrupt directory entry");
				RemoveDirEntry(entry, &dirblk);
			}
			else
			{
				addfileerror("Corrupt directory entry");
				entry = NEXTENTRY(entry);
			}
		}
		else
			entry = NEXTENTRY(entry);
	}

	/* a fix on the way out takes the CTRL-C back: no bitmap without the entries skipped here */
	if (aborting)
		redosyntax = true;

	/* the handler refuses the whole block over it: end the chain here, losing this entry */
	if (!DirEntryFits(entry, &dirblk, 1))
	{
		entry->next = 0;
		volume.writeblock((cachedblock_t *)&dirblk);
		fixedfileerror("Directory entry chain runs past the end of block %lu, cut", bloknr);
		if (mode == repair)
			redosyntax = true;	/* a link to the lost entry may have been checked already */
	}

	/* has to be done after main check, because an empty block can
     * arise
	 */
	error = e_none;
	if (mode == repair)
	{
		entry = (struct direntry *)dirblk.data->entries;
		if (!entry->next)
			error = e_empty;
	}

	pfsfree (dirblk.data);
	return error;
}

/* Does nobody have what an entry of an older copy names, now that all other objects are known? The
 * anode of something deleted is empty, or .DELDIR has it: when that lost a block, the blocks of the
 * file are free all the same. The anode of a hard link names its directory, [dir]; those that went
 * when they were settled stay away. A soft link has one block for ever: more are of another object.
 * Nor is it the head of anything when another anode goes on with it (Behind): the number is that of
 * the end of a file now, and this would take it. Only a directory has a block of the reserved area: an
 * anode of the other kind is another object's by now, unless the anode is from an older copy itself.
 */
static bool IsFree(struct direntry *de, uint32 dir)
{
	canode_t node;
	uint32 nr, bl, loopend;

	if (IsAnodeUsed(de->anode) || CheckAnode(&node, de->anode, false) ||
		(de->type == ST_SOFTLINK && (node.clustersize != 1 || node.next)))
		return false;
	if (de->type == ST_LINKFILE || de->type == ST_LINKDIR)
		return !ss.owned && node.blocknr == dir;
	if ((de->type == ST_USERDIR) != (node.blocknr <= rbl->lastreserved) && !WasFree(AnodeBlock(de->anode)))
		return false;
	loopend = ChainLoopEnd(de->anode);
	if (!loopend && bg_IsItemUsed(ss.behind, (de->anode >> 16) * ANODES_PER_BLOCK + (uint16)de->anode))
		return false;
	for (nr = de->anode; nr && GetAnode(&node, nr, false); nr = nr == loopend ? 0 : node.next)
	{
		if (IsAnodeUsed(nr))
			return false;
		for (bl = 0; bl < node.clustersize && node.blocknr + bl < volume.disksize; bl++)
			if (bg_IsItemUsed(volume.mainbitmap, node.blocknr + bl) || DataWasFree(node.blocknr + bl))
				return false;
	}
	return true;
}

/* The block that the anode of directory [dir] in directory [parent] names, 0 without one */
static uint32 DirBlock(uint32 dir, uint32 parent)
{
	canode_t node;
	c_dirblock_t blk;
	bool is;

	/* the anode can be a file's by now, then its block is no reserved one */
	if (!GetAnode(&node, dir, false) || node.blocknr > rbl->lastreserved)
		return 0;
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	is = !volume.getblock((cachedblock_t *)&blk, node.blocknr) && blk.data->id == DBLKID &&
		blk.data->anodenr == dir && blk.data->parent == parent;
	pfsfree(blk.data);
	return is ? node.blocknr : 0;
}

/* Did this pass find a directory [dir] in directory [parent]? */
static bool DirFound(uint32 dir, uint32 parent)
{
	canode_t node;

	return GetAnode(&node, dir, false) && bg_IsItemUsed(volume.resbitmap, node.blocknr) && DirBlock(dir, parent);
}

/* Of how many entries of an older copy does nobody have the object? None when its chain is broken. */
static int CountFree(c_dirblock_t *blk)
{
	struct direntry *de = FIRSTENTRY(blk);
	int n = 0;

	if (CountEntries(de, blk) & 1)
		for (; de->next; de = NEXTENTRY(de))
			n += IsFree(de, blk->data->anodenr);
	return n;
}

/* Is it mostly in use by others, with [n] free entries? Then it is from before a format. What its
 * directory [own] has today does not count: that is marked in [has], of the directory [*dir].
 */
static bool MostlyUsed(c_dirblock_t *blk, int n, uint32 own, bitmap_t **has, uint32 *dir)
{
	struct direntry *de;
	c_dirblock_t today;
	int used = 0;

	if (own && own != *dir)
	{
		bg_KillBitmap(has);
		*has = bg_InitBitmap(0, volume.anodebitmap->stop, 1);
		*dir = own;
		today.data = pfscalloc(1, SIZEOF_RESBLOCK);
		FindInDir(own, 0, &today, *has);
		pfsfree(today.data);
	}
	for (de = FIRSTENTRY(blk); de->next; de = NEXTENTRY(de))
		used += IsAnodeUsed(de->anode) && !(own && bg_IsItemUsed(*has, (de->anode >> 16) * ANODES_PER_BLOCK + (uint16)de->anode));
	return 4 * n < used;
}

/* The blocks of directories that this pass did not find: those of today, whose directory lost an anode,
 * and the older copies that have something nobody has. The newest first, those from before a format last
 */
static struct dircopy *FindCopies(void)
{
	struct dircopy *list = NULL, *c, **p;
	c_dirblock_t blk;
	uint32 nr, dir, date, hasdir = 0;
	bitmap_t *has = NULL;
	int n;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (nr = ROOTBLOCK; nr <= rbl->lastreserved && !aborting; nr += volume.rescluster)
	{
		if (bg_IsItemUsed(volume.resbitmap, nr) || volume.getblock((cachedblock_t *)&blk, nr) ||
			blk.data->id != DBLKID || (date = blk.data->datestamp) > rbl->datestamp || (!(n = CountFree(&blk)) && !OfToday(nr)))
			continue;
		dir = blk.data->anodenr;
		if (OfToday(nr) || !MostlyUsed(&blk, n, DirFound(dir, blk.data->parent) ? dir : 0, &has, &hasdir))
			date |= 0x80000000UL;
		for (p = &list; *p && (*p)->datestamp > date; p = &(*p)->next);
		c = pfsmalloc(sizeof(*c));
		c->next = *p;
		c->blocknr = nr;
		c->datestamp = date;
		c->anodenr = dir;
		*p = c;
	}
	bg_KillBitmap(&has);
	pfsfree(blk.data);
	return list;
}

/* An older copy is to be a block of its directory: only the entries stay of which nobody else has the
 * object, without a name that the directory has by now: nobody could open the second of two. They are
 * checked at once: what they have, with all below them, is not for an even older copy. False when
 * nothing is left. A block of today is as any other block of the tree: of two entries for an object the
 * newer one stays (NewerWaits), and a directory without its anode waits for its blocks.
 */
static bool TakeCopy(c_dirblock_t *blk)
{
	uint32 dir = blk->data->anodenr, parent = blk->data->parent;
	struct dirstack here = { NULL, "", dir, dirtype };
	struct direntry *de;
	struct lostdir *d;
	bool today = OfToday(blk->blocknr);
	error_t error;

	for (de = FIRSTENTRY(blk); de->next && !today; )
	{
		if (IsFree(de, dir) && !NameTaken(dir, de))
			de = NEXTENTRY(de);
		else
			RemoveDirEntry(de, blk);
	}
	if (!(d = FindLostDir(dir, parent)))
		d = NewLostDir(dir, parent);
	d->older |= !today;

	pushdirstack(&here);
	error = RepairDirBlock(blk->blocknr, dir, parent);
	popdirstack();
	CutLongFiles();
	return error == e_none || (today && error == e_empty);
}

/* Is [nr] an anode of directory [dir]? */
static bool HasAnode(uint32 dir, uint32 nr)
{
	canode_t node;

	for (; dir && dir != nr && GetAnode(&node, dir, false); dir = node.next);
	return dir == nr;
}

/* Does a directory of today have this number? A block of it that was in use tells, whatever its anode names: that can be
 * damaged, or from an older copy of its block (a write that got lost). A file gets the number when the directory is gone,
 * and all its blocks are free then.
 */
static bool DirsNumber(uint32 dir)
{
	c_dirblock_t blk;
	uint32 nr;
	bool has = false;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (nr = ROOTBLOCK; nr <= rbl->lastreserved && !has && !aborting; nr += volume.rescluster)
		has = OfToday(nr) && !volume.getblock((cachedblock_t *)&blk, nr) && blk.data->id == DBLKID &&
			blk.data->anodenr == dir;
	pfsfree(blk.data);
	return has;
}

/* Is this the anode of a file of today? It names a block of the data area that was in use, or none
 * at all as that of an empty file. The entry of a directory with this number is an older one, or
 * the number is damaged. That of the root is damaged, it has it for ever.
 */
static bool FilesAnode(canode_t *node)
{
	return node->nr != ANODE_ROOTDIR && node->blocknr > rbl->lastreserved && OfToday(AnodeBlock(node->nr)) &&
		(node->blocknr == 0xffffffff || DataOfToday(node->blocknr)) && !DirsNumber(node->nr);
}

/* And has nobody found that file yet? No other object has the block. */
static bool OfFile(canode_t *node)
{
	return FilesAnode(node) && (node->blocknr == 0xffffffff || !bg_IsItemUsed(volume.mainbitmap, node->blocknr));
}

/* The next anode of a directory that waits whose block is lost, false without one. Those that are a
 * file's by now are taken out of the chain. One from an older copy can name a block that another
 * directory has by now: that is lost too.
 */
static bool NextLost(struct lostdir *d, canode_t *node)
{
	c_dirblock_t blk;
	uint32 nr;
	bool lost = false;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (nr = d->anodenr; nr && GetAnode(node, nr, false); nr = node->next)
	{
		/* a block it still has, or the anode is another directory's */
		if (!volume.getblock((cachedblock_t *)&blk, node->blocknr) && blk.data->id == DBLKID &&
			((blk.data->anodenr == d->anodenr && !WasFree(node->blocknr)) ||
			(bg_IsItemUsed(volume.resbitmap, node->blocknr) && HasAnode(blk.data->anodenr, nr))))
			continue;
		if ((lost = nr == d->anodenr || (!IsAnodeUsed(nr) && !OfFile(node))))
			break;
		fixederror("Removing corrupt directory block");
		DeleteAnode(d->anodenr, nr);
	}
	pfsfree(blk.data);
	return lost;
}

/* Has the root directory a block of its own left? One from before a format looks the same as an older
 * copy, and gives the files of today other names: without one, or with the empty one that REPAIR made
 * (RepairDirTree), the root takes only a copy that was in use, or one that fits.
 */
static bool RootLeft(void)
{
	canode_t node;
	uint32 nr;

	for (nr = ss.newroot ? 0 : ANODE_ROOTDIR; nr && GetAnode(&node, nr, false); nr = node.next)
		if (bg_IsItemUsed(volume.resbitmap, node.blocknr))
			return true;
	return false;
}

/* The root directory has no block left, so nobody is known yet. Does this older copy fit the volume of
 * today, more of its entries than not? One from before a format names the anodes of other objects.
 * Its directories come first then, without those that are no more in it: with all below them they keep
 * what a file had that was deleted since.
 */
static bool FitRoot(c_dirblock_t *copy)
{
	dirblock_t *sorted = pfscalloc(1, SIZEOF_RESBLOCK);
	uint8 *to = sorted->entries;
	struct direntry *de;
	struct extrafields extra;
	canode_t last;
	uint32 stop;
	ULONG size, high;
	int dirs, n = 0;

	for (dirs = 1; dirs >= 0; dirs--)
		for (de = FIRSTENTRY(copy); de->next; de = NEXTENTRY(de))
		{
			if ((de->type == ST_USERDIR) != dirs)
				continue;
			if (dirs && !DirBlock(de->anode, ANODE_ROOTDIR))
			{
				n--;
				continue;
			}
			n += dirs;
			if (de->type == ST_FILE)
			{
				GetExtraFields(&extra, de);
				size = GetDEFileSize(de, &extra, &high);
				/* an empty one tells nothing */
				if (size || high)
					n += SoundChain(de->anode, de->anode, copy, &last, &stop) == FileBlocks(size, high) ? 1 : -1;
			}
			memcpy(to, de, de->next);
			to += de->next;
		}
	if (n > 0)
	{
		memcpy(copy->data->entries, sorted->entries, SIZEOF_RESBLOCK - offsetof(dirblock_t, entries));
		volume.writeblock((cachedblock_t *)copy);
	}
	pfsfree(sorted);
	return n > 0;
}

/* Write a new block of the reserved area, its place is returned: 0 without room. It is on the disk
 * before anybody names it. It takes no block that was in use when the volume was written last; when
 * that is not known none of a directory, one that lost its name can be there.
 */
static uint32 NewResBlock(cachedblock_t *blk)
{
	cachedblock_t old;
	uint32 nr;

	old.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (nr = rbl->firstreserved; nr <= rbl->lastreserved; nr += volume.rescluster)
		if (!bg_IsItemUsed(volume.resbitmap, nr) &&
			(ss.nbits ? WasFree(nr) : volume.getblock(&old, nr) || (old.data->id != DBLKID && old.data->id != DELDIRID)) &&
			c_ClearBlock(volume.firstblock + nr, SIZEOF_RESBLOCK))
			break;
	pfsfree(old.data);
	if (nr > rbl->lastreserved)
		return 0;
	blk->blocknr = nr;
	blk->mode = check;
	volume.writeblock(blk);
	UpdateCache();
	ResBlockUsed(nr);
	return nr;
}

/* Make the anode block [seqnr] that is not there, for an index block that is */
static bool NewAnodeBlock(uint32 seqnr)
{
	cachedblock_t iblk, ablk;
	uint32 nr = 0;

	iblk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	ablk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	ablk.data->indexblock.id = ABLKID;
	ablk.data->indexblock.datestamp = rbl->datestamp;
	ablk.data->indexblock.seqnr = seqnr;
	if (!GetResBlock(&iblk, IBLKID, seqnr / INDEX_PER_BLOCK, false) && iblk.mode == check && (nr = NewResBlock(&ablk)))
	{
		iblk.data->indexblock.index[seqnr % INDEX_PER_BLOCK] = nr;
		volume.writeblock(&iblk);
	}
	pfsfree(ablk.data);
	pfsfree(iblk.data);
	return nr != 0;
}

/* An empty anode that nobody has, 0 without one. It goes on where the last search ended: there are
 * about as many copies as directory blocks, and a large volume has very many anodes. As the handler
 * does, a new block of them comes when those before are full.
 */
static uint32 EmptyAnode(void)
{
	canode_t node;
	uint32 nr, seqnr;

	for (; ss.empty <= volume.anodebitmap->stop; ss.empty++)
	{
		seqnr = ss.empty / ANODES_PER_BLOCK;
		nr = (seqnr << 16) + ss.empty % ANODES_PER_BLOCK;
		if (IsAnodeUsed(nr))
			continue;
		if (GetAnode(&node, nr, false))
		{
			if (!node.clustersize && !node.blocknr && !node.next)
				return nr;
		}
		else if (AnodeBlockMissing(seqnr))
			return NewAnodeBlock(seqnr) ? nr : 0;
	}
	return 0;
}

/* Block [blocknr] becomes one more block of directory [dir], by the empty anode that there is. *last is
 * the anode that names it then: to be saved when both are on the disk.
 */
static void AddDirBlock(canode_t *last, uint32 dir, uint32 blocknr)
{
	canode_t add = { 1, blocknr, 0, EmptyAnode() };

	SaveAnode(&add, add.nr);
	AnodeUsed(add.nr);
	for (last->next = dir; last->next && GetAnode(last, last->next, false); );
	last->next = add.nr;
}

/* An older copy takes the place of the next lost block of its directory, or becomes one more block of
 * it. False when there is nothing in it for the directory, but a block of today always takes the place of a
 * lost one. When the check leaves nothing of it, anodes are marked that nobody has: one more pass, too.
 * The root without a block takes one that was not in use only when that fits.
 */
static bool PlaceCopy(c_dirblock_t *blk)
{
	uint32 dir = blk->data->anodenr, parent = blk->data->parent, nr = blk->blocknr;
	struct lostdir *d = FindLostDir(dir, parent);
	canode_t node, file;
	bool lost, useful = CountFree(blk) != 0;

	if (!OfToday(nr) && (!useful || (dir == ANODE_ROOTDIR && !RootLeft() && !FitRoot(blk))))
		return false;
	lost = d && d->waits && !Contested(dir) && NextLost(d, &node);
	if (!lost && (!useful || !DirFound(dir, parent) || !EmptyAnode()))
		return false;
	if (!TakeCopy(blk))
		return true;

	if (lost)
	{
		sprintf(bericht, "Replaced block %lu with backup %lu", node.blocknr, nr);
		fixederror(node.blocknr == nr ? NULL : bericht);
		/* a file of today that lost its name can have the number, and the directory be an older
		 * one with an old block of it in a place in use: the file goes on under another number
		 */
		file = node;
		if (file.blocknr > rbl->lastreserved && (file.nr = EmptyAnode()) && Nameless(&file) == LOST_DATA)
			SaveAnode(&file, file.nr);
		node.clustersize = 1;
		node.blocknr = nr;
		if (node.nr != dir)
			AnodeUsed(node.nr);
	}
	else
	{
		fixederror(NULL);
		AddDirBlock(&node, dir, nr);
	}
	UpdateCache();		/* the copy, and its anode, before they are named, as in NewestBlocks */
	SaveAnode(&node, node.nr);
	ResBlockUsed(nr);
	return true;
}

/* Directories lost blocks (DirWaits), or with [orphans] entries: a pass that knows what everybody has
 * ends with anodes that nobody has. Older copies know what was there. The newest entry that names an
 * object is the right one, whatever directory it is in: so the copies come by their date. A lost
 * block that gets none goes in the next pass. True when a copy was taken.
 */
static bool RestoreDirs(bool orphans)
{
	struct lostdir *d, **next;
	struct dircopy *list, *c, **p;
	c_dirblock_t blk;
	int dirs, most;
	bool done = false;

	for (d = ss.lostdirs; d && !d->waits; d = d->next);
	if (!d && !orphans)
		return false;
	redosyntax = true;
	/* an index block built on the way took it (GetResBlock): the next pass knows who has what */
	if (!volume.anodebitmap)
		return false;

	ss.stage = syntax;			/* the copies are checked as in the next pass */
	ss.empty = ANODE_USERFIRST;
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	ss.behind = Behind(&most);
	list = FindCopies();
	for (p = &list; (c = *p) && !aborting && volume.anodebitmap; )
	{
		dirs = stats.numdirs;
		if (!bg_IsItemUsed(volume.resbitmap, c->blocknr) && !volume.getblock((cachedblock_t *)&blk, c->blocknr))
		{
			d = FindLostDir(blk.data->anodenr, blk.data->parent);
			if (!(d && d->waits) && !DirFound(blk.data->anodenr, blk.data->parent))
			{
				p = &c->next;		/* one behind it may bring this directory back */
				continue;
			}
			done |= PlaceCopy(&blk);
		}
		*p = c->next;
		pfsfree(c);
		if (stats.numdirs != dirs)
			p = &list;
	}
	while ((c = list))
	{
		list = c->next;
		pfsfree(c);
	}
	bg_KillBitmap(&ss.behind);
	pfsfree(blk.data);
	if (aborting || !volume.anodebitmap)
		return done;

	/* one whose anode another entry claims too has its turn when that is decided */
	for (next = &ss.lostdirs; (d = *next); )
		if (d->waits && Contested(d->anodenr))
		{
			*next = d->next;
			pfsfree(d);
		}
		else
		{
			d->waits = false;
			next = &d->next;
		}
	if (orphans)
		redosyntax = done;
	ss.lastpass += done;
	return done;
}

/* The next anode from *i on, a number in the anode bitmap, that has something and that nobody has */
static bool NextOrphan(uint32 *i, canode_t *node)
{
	uint32 nr;

	for (; *i <= volume.anodebitmap->stop; (*i)++)
	{
		nr = (*i / ANODES_PER_BLOCK << 16) + *i % ANODES_PER_BLOCK;
		if (IsAnodeUsed(nr))
			continue;
		if (!GetAnode(node, nr, false))
			*i += ANODES_PER_BLOCK - 1 - *i % ANODES_PER_BLOCK;
		else if (node->clustersize)
		{
			(*i)++;
			return true;
		}
	}
	return false;
}

/* Does another anode that nobody has go over the first block of this one, or the end that a file lost (CutLongFiles)? */
static bool SharedBlock(canode_t *node)
{
	canode_t other;
	uint32 i;

	if (!volume.anodebitmap)
		return true;		/* not known */
	for (i = ANODE_USERFIRST; NextOrphan(&i, &other); )
		if (other.nr != node->nr && node->blocknr - other.blocknr < other.clustersize)
			return true;
	return node->blocknr - ss.cut.blocknr < ss.cut.clustersize;
}

/* What does an anode that nobody has hold? Only what nobody else has by now and what was in use when
 * the volume was written last counts: the blocks of something deleted were free. The bitmap tells
 * that when it is not older than the anode: the write of its block can have got lost.
 */
static enum nameless Nameless(canode_t *node)
{
	c_dirblock_t blk;
	enum nameless kind = LOST_NOTHING;
	uint32 bl, date;

	if (IsAnodeUsed(node->nr) || !node->clustersize || node->blocknr < rbl->firstreserved || node->blocknr >= volume.disksize)
		return LOST_NOTHING;
	if (node->blocknr > rbl->lastreserved)
	{
		if (node->clustersize > volume.disksize - node->blocknr)
			return LOST_NOTHING;
		date = AnodeDate(node->nr);
		for (bl = node->blocknr; bl < node->blocknr + node->clustersize; bl++)
			if (bg_IsItemUsed(volume.mainbitmap, bl) || (DataWasFree(bl) && date <= ss.bitmap.data->datestamp))
				return LOST_NOTHING;
		return LOST_DATA;
	}
	if (bg_IsItemUsed(volume.resbitmap, node->blocknr) || WasFree(node->blocknr))
		return LOST_NOTHING;
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	if (!volume.getblock((cachedblock_t *)&blk, node->blocknr) && blk.data->id == DBLKID)
		kind = blk.data->anodenr == node->nr ? LOST_DIR : LOST_BLOCK;
	pfsfree(blk.data);
	return kind;
}

/* The anodes with which another one goes on that nobody has: they are the head of nothing. So are those
 * of a delete that was cut off, it goes on. *most: the highest of what Nameless finds.
 */
static bitmap_t *Behind(int *most)
{
	bitmap_t *behind = bg_InitBitmap(0, volume.anodebitmap->stop, 1);
	canode_t node;
	uint32 i, nr;
	int kind;

	for (nr = ss.shorter ? 0 : ss.deleting; nr && !bg_ItemUsed(behind, (nr >> 16) * ANODES_PER_BLOCK + (uint16)nr) && GetAnode(&node, nr, false); nr = node.next);
	*most = LOST_NOTHING;
	for (i = ANODE_USERFIRST; NextOrphan(&i, &node); *most = max(*most, kind))
		if ((kind = Nameless(&node)) == LOST_DATA)
			bg_ItemUsed(behind, (node.next >> 16) * ANODES_PER_BLOCK + (uint16)node.next);
	return behind;
}

/* It stays: its anode and its blocks are in use */
static void KeepNameless(canode_t *node)
{
	uint32 bl;

	AnodeUsed(node->nr);
	if (node->blocknr <= rbl->lastreserved)
		ResBlockUsed(node->blocknr);
	else
		for (bl = 0; bl < node->clustersize; bl++)
			MainBlockUsed(node->blocknr + bl);
}

/* Has another directory without a name an entry for this one? Then it comes back with that */
static bool InLost(canode_t *node)
{
	c_dirblock_t blk;
	canode_t up;
	bool in;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	in = !volume.getblock((cachedblock_t *)&blk, node->blocknr) && GetAnode(&up, blk.data->parent, false) &&
		Nameless(&up) == LOST_DIR && SearchInDir(up.nr, node->nr);
	pfsfree(blk.data);
	return in;
}

/* A new block of directory [dir] with this entry, or without one. 0 without room */
static uint32 NewDirBlock(uint32 dir, uint32 parent, struct direntry *de)
{
	c_dirblock_t blk;
	uint32 nr;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	blk.data->id = DBLKID;
	blk.data->datestamp = rbl->datestamp;
	blk.data->anodenr = dir;
	blk.data->parent = parent;
	if (de)
		memcpy(FIRSTENTRY(&blk), de, de->next);
	nr = NewResBlock((cachedblock_t *)&blk);
	pfsfree(blk.data);
	return nr;
}

/* One more entry of a directory, behind the last one. False without room */
static bool AddEntry(uint32 dir, uint32 parent, struct direntry *de)
{
	canode_t node;
	c_dirblock_t blk;
	struct direntry *to;
	uint32 nr;
	bool room;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	for (node.next = dir; node.next && GetAnode(&node, node.next, false); );
	if ((room = FoundBlock(&blk, node.blocknr, dir)))
	{
		for (to = FIRSTENTRY(&blk); to->next; to = NEXTENTRY(to));
		if ((room = (uint8 *)to + de->next < (uint8 *)blk.data + SIZEOF_RESBLOCK))
		{
			memcpy(to, de, de->next);
			NEXTENTRY(to)->next = 0;
			volume.writeblock((cachedblock_t *)&blk);
		}
	}
	if (!room && EmptyAnode() && (nr = NewDirBlock(dir, parent, de)))
	{
		AddDirBlock(&node, dir, nr);
		UpdateCache();
		SaveAnode(&node, node.nr);
		room = true;
	}
	pfsfree(blk.data);
	return room;
}

/* An entry for this anode, in a buffer of MAX_ENTRYSIZE; [nr] is for the name. An object without its
 * entry has no date and no size: that of a file is all its blocks.
 */
static struct direntry *NewEntry(void *space, int type, uint32 anodenr, uint32 blocks, const char *name, uint32 nr)
{
	struct direntry *de = memset(space, 0, MAX_ENTRYSIZE);
	struct extrafields extra = { 0 };

	de->type = type;
	de->anode = anodenr;
	de->fsize = blocks << volume.blockshift;
	extra.fsizex = blocks >> (32 - volume.blockshift);
	sprintf((char *)&de->startofname, name, (unsigned long)nr);
	de->nlength = strlen((char *)&de->startofname);		/* sprintf of amiga.lib returns nothing */
	AddExtraFields(de, &extra);
	return de;
}

/* The directory in the root for what lost its name, a new one when there is none. 0 without room */
static uint32 RecoveredDir(void)
{
	uint32 space[MAX_ENTRYSIZE / 4 + 1], nr, n = 0;
	struct direntry *de, *old;
	c_dirblock_t blk;
	canode_t node = { 1 };

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	do
	{
		n++;
		de = NewEntry(space, ST_USERDIR, EmptyAnode(), 0, n > 1 ? "Recovered %lu" : "Recovered", n);
		old = NamedEntry(ANODE_ROOTDIR, de, &blk);
	}
	while (old && old->type != ST_USERDIR);
	strcpy(ss.recovered, (char *)&de->startofname);
	nr = old ? old->anode : de->anode;
	pfsfree(blk.data);
	if (old || !nr)
		return nr;

	if (!(node.blocknr = NewDirBlock(nr, ANODE_ROOTDIR, NULL)))
		return 0;
	SaveAnode(&node, nr);
	UpdateCache();
	if (AddEntry(ANODE_ROOTDIR, 0, de))
	{
		AnodeUsed(nr);
		return nr;
	}
	memset(&node, 0, sizeof(node));
	SaveAnode(&node, nr);
	return 0;
}

/* An object without a name gets one in directory [dir], after its anode. False without room */
static bool NameIt(uint32 *dir, int type, uint32 anodenr, uint32 blocks)
{
	uint32 space[MAX_ENTRYSIZE / 4 + 1], nr = anodenr;
	struct direntry *de;

	if (!*dir && !(*dir = RecoveredDir()))
		return false;
	do
		de = NewEntry(space, type, anodenr, blocks, type == ST_USERDIR ? "Drawer %lu" : "File %lu", nr++);
	while (NameTaken(*dir, de));
	if (!AddEntry(*dir, ANODE_ROOTDIR, de))
		return false;
	fixederror("Name lost, now %s/%s", ss.recovered, &de->startofname);
	return true;
}

/* Nothing more comes back, and before the anodes that nobody has are freed: what is in them gets a
 * name in a directory of its own. Directories first, what is in them has its name there; the files
 * that are left then in a later pass. Without room all of it stays in use. True when something got a
 * name: the next pass checks it as any other.
 */
static bool Recover(void)
{
	canode_t node, last;
	struct longfile *f;
	int most;			/* enum nameless */
	bitmap_t *behind = Behind(&most);
	uint32 i, nr, blocks, dir = 0;
	bool any, named = false, room = ss.recoveries < 10;

	/* those that no other one names; when each has another above it, the first */
	for (any = false; most == LOST_DIR && room && !named; any = true)
		for (i = ANODE_USERFIRST; room && !(any && named) && NextOrphan(&i, &node); )
			if (Nameless(&node) == LOST_DIR && (any || !InLost(&node)) && (room = NameIt(&dir, ST_USERDIR, node.nr, 0)))
				named = true;

	for (i = ANODE_USERFIRST; most == LOST_DATA && room && NextOrphan(&i, &node); )
	{
		if (bg_IsItemUsed(behind, i - 1) || Nameless(&node) != LOST_DATA)
			continue;
		nr = node.nr;
		blocks = 0;
		do
		{
			KeepNameless(&node);
			blocks += node.clustersize;
			last = node;
		}
		while (node.next && GetAnode(&node, node.next, false) && Nameless(&node) == LOST_DATA);
		/* the rest has a name, but its size was not that of the entry (CutFile): that can be from
		 * before it was of this file. When the block of this anode is of today an entry in an
		 * older one goes in the next pass (IsOlder), and then this is all of it
		 */
		for (f = ss.longfiles; f && f->anodenr != last.next; f = f->next);
		if (f && OfToday(AnodeBlock(last.nr)) && ClaimWaits(&ss.twice, last.next, AnodeDate(last.nr)))
		{
			named = true;
			continue;
		}
		if (last.next)
		{
			last.next = 0;
			SaveAnode(&last, last.nr);
		}
		if ((room = NameIt(&dir, ST_FILE, nr, blocks)))
			named = true;
	}
	bg_KillBitmap(&behind);

	if (!named && !room && most > LOST_BLOCK)
	{
		for (i = ANODE_USERFIRST; NextOrphan(&i, &node); )
			if (Nameless(&node))
				KeepNameless(&node);
		adderror("No room for Recovered. Remove a directory, then run REPAIR again");
	}
	if (named)
	{
		/* a link can have its object, or a file its size, in what has a name now: they wait once more */
		bg_KillBitmap(&ss.owned);
		ss.recoveries++;
		ss.lastpass += 2;
		redosyntax = true;
	}
	return named;
}

/* The type of an entry against what its anode holds: only a directory has a
 * block with its own anode number in the reserved area, only a file has
 * blocks behind it. Removing the entry for its type would lose a directory
 * with all below it. The anode can be an older one (RepairAnodeBlock), of what
 * had its number before: a directory has no size, that has to agree.
 */
static void RepairEntryType(struct direntry *de, c_dirblock_t *dirblk)
{
	canode_t node;
	c_dirblock_t blk;
	struct extrafields extra;
	int type = de->type;

	if (type == ST_LINKFILE || type == ST_LINKDIR || !GetAnode(&node, de->anode, false))
		return;

	if (node.blocknr > rbl->lastreserved)
	{
		/* a type nothing knows on data blocks is a file, unless a link says otherwise */
		if (type == ST_USERDIR ? de->fsize : (type != ST_FILE && type != ST_SOFTLINK && type != ST_ROLLOVERFILE &&
			!GetExtraFields(&extra, de) && !extra.link))
			type = ST_FILE;
	}
	else if (type != ST_USERDIR && !de->fsize && node.blocknr >= rbl->firstreserved)
	{
		blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
		if (!volume.getblock((cachedblock_t *)&blk, node.blocknr) &&
			blk.data->id == DBLKID && blk.data->anodenr == de->anode)
			type = ST_USERDIR;
		pfsfree(blk.data);
	}

	if (type != de->type)
	{
		de->type = type;
		volume.writeblock((cachedblock_t *)dirblk);
		fixedfileerror("Wrong type of directory entry");
	}
}

static error_t RepairDirEntry(struct direntry *de, c_dirblock_t *dirblk)
{
	struct dirstack dirstack;
	error_t error = e_none;
	uint8 *bad = NULL;

	volume.progress(0, 1);
	if (!de || !de->next)
		return e_empty;

	if (ss.stage == syntax)
	{
		if (IsOlder(de, dirblk))
			return e_remove;

		/* a flipped low bit: removing the entry would shift all behind it to odd offsets */
		if (de->next & 1)
		{
			de->next &= ~1;
			volume.writeblock((cachedblock_t *)dirblk);
			fixedfileerror("Odd directory entry length");
		}

		/* the name and the length byte of the filenote lie inside the entry, as the handler demands */
		if (offsetof(struct direntry, startofname) + de->nlength >= de->next ||
			((bad = BadName(de)) && !RepairName(de, dirblk, bad)))
		{
			addfileerror("Invalid filename");
			return e_direntry_error;
		}
		if (bad)
		{
			if (aborting)
				return e_none;
			volume.writeblock((cachedblock_t *)dirblk);
		}

		if (de->nlength >= FNSIZE)
		{
			addfileerror("Filename too long");
			return e_direntry_error;
		}

		/* the handler refuses the whole block over a filenote longer than CMSIZE
		 * or past its entry: cut it, keep the file */
		{
			int room = de->next - offsetof(struct direntry, startofname) - de->nlength - 1;

			if (*FILENOTE(de) > min(room, CMSIZE))
			{
				*FILENOTE(de) = min(room, CMSIZE);
				volume.writeblock((cachedblock_t *)dirblk);
				fixedfileerror("Filenote too long, cut");
			}
		}

		RepairEntryType(de, dirblk);
	}

	pushdirstack(&dirstack);
	strncpy(dirstack.name, (char *)&de->startofname, de->nlength);
	dirstack.name[de->nlength] = 0;
	dirstack.anodenr = de->anode;
	dirstack.objecttype = unknowntype;
	if (bad)
		fixedfileerror("Invalid filename");		/* here with the name it has now */

	/* The handler finds no name over the limit of the volume (InitModules). An older copy of the
	 * extension has the limit from before setfnsize, and a damaged name can be longer than it
	 * was: the limit goes up
	 */
	if (de->nlength >= (rext.data->fnsize < 30 ? 32 : rext.data->fnsize) && rext.data->fnsize < FNSIZE - 1)
	{
		rext.data->fnsize = min(de->nlength + 1, FNSIZE - 1);
		volume.writeblock((cachedblock_t *)&rext);
		fixedfileerror("Filename too long");
	}

	switch (de->type)
	{
		case ST_USERDIR:

			dirstack.objecttype = dirtype;
			error = RepairDir(de, dirblk);
			break;

		case ST_SOFTLINK:
	
			dirstack.objecttype = softlinktype;
			error = RepairSoftLink(de, dirblk);
			break;

		case ST_LINKFILE:
		case ST_LINKDIR:

			dirstack.objecttype = hardlinktype;
			error = RepairHardLink(de, dirblk);
			if (error == e_remove)
				redosyntax = true;
			break;

		case ST_ROLLOVERFILE:

			dirstack.objecttype = rollovertype;
			error = RepairRollover(de, dirblk);
			break;

		case ST_FILE:

			dirstack.objecttype = filetype;
			error = RepairFile(de, dirblk);
			break;

		case ST_PIPEFILE:
		case ST_ROOT:
		default:

			addfileerror("Invalid filetype");
			error = e_direntry_error;
			break;
	}

	popdirstack();
	return error;
}

static error_t RepairFile(struct direntry *de, c_dirblock_t *parent)
{
	int32 blokken;
	struct extrafields extra;
	canode_t filenode, last = { 0 };
	error_t error;
	uint32 anodenr, bl, guard, more, loopend = 0;
	ULONG size, high;

	stats.numfiles++;
	if ((error = GetExtraFields(&extra, de)))
		return error;

	/* check anode chain */
	if (ss.stage == syntax)
	{
		if (de->type != ST_ROLLOVERFILE && (extra.virtualsize || extra.rollpointer))
		{
			extra.virtualsize = 0;
			extra.rollpointer = 0;
			if (SetExtraFields(&extra, de, parent))
				addfileerror("Dangling rollover");
			else
				fixedfileerror("Dangling rollover");
		}
		
		/* a chain that loops back ends behind its last new anode; what the
		 * size says of those is checked as for any chain. A loop that stays
		 * would be walked for ever in a later pass: then the entry goes
		 */
		if ((loopend = ChainLoopEnd(de->anode)))
		{
			if (mode != repair)
				addfileerror("File anode chain loops");
			else
			{
				if (!GetAnode(&filenode, loopend, true))
					return e_remove;
				filenode.next = 0;
				if (!SaveAnode(&filenode, loopend))
					return e_remove;
				fixedfileerror("File anode chain loops, cut");
			}
		}

		blokken = 0;
		guard = MaxAnodeChain();
		for (anodenr = de->anode; anodenr; anodenr = anodenr == loopend ? 0 : filenode.next)
		{
			if (!guard--)
			{
				addfileerror("File anode chain does not end");
				return e_remove;
			}

			if ((error = CheckAnode(&filenode, anodenr, true)) || OthersBlock(&filenode, parent))
				break;

			blokken += filenode.clustersize;
		}

		/* a rebuilt rootblock does not know of files above 4 GB. This one has the
		 * blocks for all of its size: without the option it would be cut.
		 */
		if (!anodenr && extra.fsizex && !(rbl->options & MODE_LARGEFILE) && FileSizeCheck(de->fsize, extra.fsizex, blokken))
		{
			rbl->options |= MODE_LARGEFILE;
			if (rbl->disktype == ID_PFS_DISK)
				rbl->disktype = ID_PFS2_DISK;
			if (mode == repair)
			{
				c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
				fixederror("Rootblock options completed");
			}
			else
				adderror("Rootblock options incomplete");
		}

		size = GetDEFileSize(de, &extra, &high);
		more = blokken - FileBlocks(size, 0);
		if (!anodenr && (rbl->options & MODE_LARGEFILE) && more <= (uint32)blokken &&
			!(more << volume.blockshift) && more >> (32 - volume.blockshift) != high)
		{
			/* only the size above 4 GB is wrong, or went with the end of the entry: the
			 * blocks tell it, the file keeps its size below
			 */
			extra.fsizex = more >> (32 - volume.blockshift);
			if (mode != repair || SetExtraFields(&extra, de, parent))
				addfileerror("Invalid filesize above 4 GB");
			else
				fixedfileerror(more ? "Invalid filesize above 4 GB" : "Invalid filesize above 4 GB, cleared");
		}
		else if (anodenr || !FileSizeCheck(size, high, blokken))
		{
			if (!anodenr)
				addfileerror("Invalid filesize %08x-%08x %ld", high, size, blokken);

			/* the file keeps what is surely its own, the entry goes only when nothing is */
			if (mode != repair || !CutFile(de, &extra, parent))
				return e_remove;
			/* one that waits for CutLongFiles is not counted in this pass */
			if (ss.longfiles && ss.longfiles->waits && ss.longfiles->anodenr == de->anode)
				return e_none;
		}
	}

	if (extra.link)
		RepairLinkChain(de, parent);

	/* bitmap gen */
	blokken = 0;
	for (error = e_none, anodenr = de->anode; anodenr; anodenr = anodenr == loopend ? 0 : filenode.next)
	{
		/* On failure filenode keeps the previous anode's contents, so
		 * ignoring the result marked the previous file's blocks used a
		 * second time and re-read the same anodenr forever. The bitmap
		 * being generated here is incomplete either way: invalidate it
		 * so it is regenerated, rather than writing one built from
		 * stale data (or dropping the entry over a transient failure).
		 */
		if (!GetAnode(&filenode, anodenr, true))
		{
			InvalidBitmap(volume.mainbitmap);
			InvalidBitmap(volume.anodebitmap);
			return e_none;
		}

		if ((error = AnodeUsed(anodenr)))
		{
			if (NewerWaits(anodenr, parent))
				return e_none;
			break;
		}

		/* a damaged one can end behind the last number there is */
		for (bl = 0; !error && bl < filenode.clustersize; bl++)
			if (filenode.clustersize - bl >= 32 && Main32Used(filenode.blocknr + bl))
				bl += 31;
			else
				error = MainBlockUsed(filenode.blocknr + bl);
		if (error)
		{
			if (error == e_double_allocation && ClaimWaits(&ss.blocks, filenode.blocknr + bl - 1, ClaimDate(anodenr, parent)))
				return e_none;
			break;
		}

		last = filenode;
		blokken += filenode.clustersize;
	}

	if (error != e_none)
	{
		/* invalidate bitmaps to force generation in next stage. */
		InvalidBitmap(volume.mainbitmap);
		InvalidBitmap(volume.anodebitmap);

		/* the file keeps what comes before the anode with blocks of another object */
		if (mode != repair || !last.nr || !CutChain(de, parent, &last, blokken))
			return error;
		redosyntax = true;
	}

	return e_none;	
}

/* Blocks of the sound part of the chain from [anodenr]: up to the first
 * anode that cannot be read, is empty, lies outside the data area, belongs
 * to an object checked before, or heads another entry of the directory of [blk].
 * *last is the last sound anode (nr 0: none), *stop the anode it ends
 * before, 0 at the end of the chain. All ones for a chain without end.
 */
static uint32 SoundChain(uint32 anodenr, uint32 own, c_dirblock_t *blk, canode_t *last, uint32 *stop)
{
	canode_t node;
	uint32 blocks = 0, guard = MaxAnodeChain();

	for (last->nr = 0; anodenr; anodenr = node.next)
	{
		if (!guard--)
		{
			*stop = anodenr;
			return ~0UL;
		}
		if (CheckAnode(&node, anodenr, false) ||
			node.blocknr <= rbl->lastreserved || node.blocknr >= volume.disksize ||
			node.clustersize > volume.disksize - node.blocknr ||
			IsAnodeUsed(anodenr) || OthersBlock(&node, blk) || (anodenr != own && SearchInDir(blk->data->anodenr, anodenr)))
			break;

		blocks += node.clustersize;
		*last = node;
	}
	*stop = anodenr;
	return blocks;
}

/* Were the blocks of this chain from number [need] on, up to [blocks], in use when the volume was
 * written last? Then not the chain is wrong but the size: an older entry, or a damaged one.
 */
static bool HadAll(uint32 anodenr, uint32 need, uint32 blocks)
{
	canode_t node;
	uint32 bl, n = 0;

	for (; n < blocks && GetAnode(&node, anodenr, false); anodenr = node.next)
		for (bl = 0; bl < node.clustersize; bl++, n++)
			if (n >= need && !DataOfToday(node.blocknr + bl))
				return false;
	return true;
}

/* Has this chain of [blocks] blocks one behind number [need] by an older copy of a block of anodes
 * that is not newer than the entry, of [date]? Then the file had it once, and the size is right.
 */
static bool OldChain(uint32 anodenr, uint32 need, uint32 blocks, uint32 date)
{
	canode_t node;
	uint32 n = 0;

	for (; n < blocks && GetAnode(&node, anodenr, false); anodenr = node.next)
		if ((n += node.clustersize) > need && WasFree(AnodeBlock(anodenr)) && AnodeDate(anodenr) <= date)
			return true;
	return false;
}

static bool FileWaits(uint32 anodenr, uint32 blocks, uint32 need, bool keeps)
{
	struct longfile *f = pfscalloc(1, sizeof(*f));

	f->next = ss.longfiles;
	f->anodenr = anodenr;
	f->blocks = blocks;
	f->need = need;
	f->keeps = keeps;
	ss.longfiles = f;
	return f->waits = true;
}

/* A file whose anode chain is not what its size says. One anode with an
 * impossible size in an otherwise sound chain gets the size the file size
 * leaves for it. Else the file is cut to the sound part of its chain, unless
 * there is none. It waits for the end of the pass first (CutLongFiles): what a
 * damaged chain names can be a whole file's that comes later. So does an empty
 * file, it needs no more than an anode. An older entry has an older size: as long
 * as the one of today can come back nothing of all that is done.
 */
static bool CutFile(struct direntry *de, struct extrafields *extra, c_dirblock_t *parent)
{
	struct longfile *f;
	struct lostdir *d;
	canode_t last, node, rest;
	uint32 blocks, more, stop, reststop, dir = parent->data->anodenr;
	ULONG high, size = GetDEFileSize(de, extra, &high), need = FileBlocks(size, high);
	bool older, link;

	for (f = ss.longfiles; f && f->anodenr != de->anode; f = f->next);
	if (f && f->gone)
		return false;
	blocks = SoundChain(de->anode, de->anode, parent, &last, &stop);
	if ((blocks || !need) && LinksWait())
		return FileWaits(de->anode, blocks, need, true);
	if (blocks > need || !need)
	{
		/* the entry is older than the file (RestoreDirs, or all of its block is), which grew, or
		 * its size is wrong (HadAll), but not when the chain is the older one, or when the handler was
		 * freeing its end. All of it is its own when nobody else has it at the end of the pass
		 */
		older = blocks && de->type == ST_FILE && !OldChain(de->anode, need, blocks, parent->data->datestamp) &&
			(WasFree(parent->blocknr) || ((d = FindLostDir(dir, parent->data->parent)) && d->older) ||
				(de->anode != ss.deleting && HadAll(de->anode, need, blocks)));
		if (older && f && !stop)
		{
			fixederror(NULL);
			return SetBlocks(de, extra, parent, blocks);
		}
		/* a soft link has a target, in one block: an anode with more that were in use is a file's by
		 * now, unless another object has some of them at the end of the pass
		 */
		link = de->type == ST_SOFTLINK && HadAll(de->anode, need, blocks);
		if (de->type != ST_FILE && (!need || (link && f)))
			return false;
		if (!older && !link)
		{
			fixedfileerror(need ? "File anode longer than the file, cut to %lu blocks" :
				"File anode chain damaged, file cut to %lu blocks", need);
			blocks = need;
		}
	}
	else if (stop && GetAnode(&node, stop, false) && node.blocknr > rbl->lastreserved &&
		node.blocknr < volume.disksize && node.clustersize > volume.disksize - node.blocknr &&
		!IsAnodeUsed(stop) && !(stop != de->anode && SearchInDir(dir, stop)))
	{
		more = SoundChain(node.next, de->anode, parent, &rest, &reststop);
		if (!reststop && more < need - blocks && need - blocks - more <= volume.disksize - node.blocknr)
		{
			node.clustersize = need - blocks - more;
			SaveAnode(&node, stop);
			fixedfileerror("Anode %lx had an impossible size, set to what the file size leaves", stop);
			return true;
		}
	}

	if (!f && (blocks || !need))
		return FileWaits(de->anode, blocks, need, false);
	return last.nr && CutChain(de, parent, &last, blocks);
}

/* The files that wait (CutFile), now that the anodes and blocks of all other
 * objects are known: the chain ends behind the last block the file can have,
 * or before an anode that is not all its own. When it could have more than its size
 * says (CutFile), but another object has some of that, the size was right. An empty
 * file gets its anode as the handler makes one. The next pass takes the file as any
 * other. One that keeps all it has only counts that.
 */
static void CutLongFiles(void)
{
	struct longfile *f, *next;
	canode_t node, last;
	uint32 nr, bl;

	for (f = ss.longfiles; f && f->waits; f = next)
	{
		next = f->next;
		last.nr = 0;
		for (nr = f->anodenr; nr && f->blocks && !IsAnodeUsed(nr) && GetAnode(&node, nr, false); nr = node.next)
		{
			node.clustersize = min(node.clustersize, f->blocks);
			for (bl = 0; bl < node.clustersize && !bg_IsItemUsed(volume.mainbitmap, node.blocknr + bl); bl++);
			if (bl < node.clustersize)
			{
				if (!f->need || bl < f->need)
					break;
				bl = node.clustersize = f->blocks = f->need;
			}
			f->blocks -= bl;
			f->need -= min(f->need, bl);
			last = node;
			AnodeUsed(nr);		/* what it keeps nobody else gets in this pass (RestoreDirs) */
			while (bl--)
				MainBlockUsed(node.blocknr + bl);
		}
		if (!last.nr && !f->need && !IsAnodeUsed(f->anodenr))
		{
			last.nr = f->anodenr;
			last.clustersize = 0;
			last.blocknr = 0xffffffff;
			AnodeUsed(last.nr);
		}
		if (f->keeps)
		{
			ss.longfiles = next;
			pfsfree(f);
			continue;
		}
		/* the handler was freeing its end: that is no file without a name (Behind) */
		if (last.nr && f->anodenr == ss.deleting && GetAnode(&node, last.nr, false))
		{
			ss.deleting = node.next;
			ss.shorter = false;
			ss.cut = node;
		}
		last.next = 0;
		f->gone = !last.nr || !SaveAnode(&last, last.nr);
		f->waits = false;
		redosyntax = true;
	}
}

/* The size of a file becomes that of [blocks] whole blocks */
static bool SetBlocks(struct direntry *de, struct extrafields *extra, c_dirblock_t *parent, uint32 blocks)
{
	ULONG high = blocks >> (32 - volume.blockshift);

	de->fsize = blocks << volume.blockshift;
	if ((rbl->options & MODE_LARGEFILE) && extra->fsizex != high)
	{
		extra->fsizex = high;
		return !SetExtraFields(extra, de, parent);
	}
	volume.writeblock((cachedblock_t *)parent);
	return true;
}

/* End a file behind [last], the last anode of its first [blocks] blocks */
static bool CutChain(struct direntry *de, c_dirblock_t *parent, canode_t *last, uint32 blocks)
{
	struct extrafields extra;
	ULONG high, size;

	GetExtraFields(&extra, de);
	size = GetDEFileSize(de, &extra, &high);
	if (last->next)
	{
		last->next = 0;
		SaveAnode(last, last->nr);
	}
	if (blocks < FileBlocks(size, high) && !SetBlocks(de, &extra, parent, blocks))
		return false;
	fixedfileerror("File anode chain damaged, file cut to %lu blocks", blocks);
	return true;
}

/* Nobody has the object of this hard link, its entry was lost. The link becomes the entry, as when the
 * handler deletes the object (RemapLinks); it knows the size below 4 GB. The links from [next] on are
 * those of the object then. A link before it in the chain goes: only the lost entry named it.
 */
static bool TakesObject(struct direntry *de, struct extrafields *extra, uint32 next, c_dirblock_t *dirblok)
{
	canode_t node;
	uint32 nr = (extra->link >> 16) * ANODES_PER_BLOCK + (uint16)extra->link;

	if (mode != repair || bg_IsItemUsed(ss.owned, nr) || CheckAnode(&node, extra->link, false) || DataWasFree(node.blocknr))
		return false;
	bg_ItemUsed(ss.owned, nr);
	fixedfileerror("Invalid hardlink");
	de->type = de->type == ST_LINKDIR ? ST_USERDIR : ST_FILE;
	de->anode = currentobject->anodenr = extra->link;
	extra->link = next;
	return !SetExtraFields(extra, de, dirblok);
}

/* Is hard link [link] in the chain of its object? */
static bool Chained(struct direntry *object, uint32 link)
{
	struct extrafields extra;
	canode_t node;
	uint32 nr, guard = MaxAnodeChain();

	GetExtraFields(&extra, object);
	for (nr = extra.link; nr && nr != link && guard-- && GetAnode(&node, nr, false); nr = node.next);
	return nr == link;
}

/* The links that their objects do not know get into the chain. At the end of a pass: the entry of
 * the object can grow, and no block is worked on then. When there is no room for that the link goes.
 */
static void ChainLinks(void)
{
	struct stray *s;
	struct extrafields extra;
	struct direntry *de;
	canode_t node;
	c_dirblock_t blk;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	while ((s = ss.strays))
	{
		ss.strays = s->next;
		if (GetAnode(&node, s->link, false) && !Contested(s->link) &&
			(de = FindInDir(node.clustersize, s->object, &blk, NULL)) && !Chained(de, s->link))
		{
			GetExtraFields(&extra, de);
			node.next = extra.link;
			extra.link = s->link;
			if (!SetExtraFields(&extra, de, &blk))
				SaveAnode(&node, s->link);
			else if ((de = FindInDir(node.blocknr, s->link, &blk, NULL)))
				RemoveDirEntry(de, &blk);
		}
		pfsfree(s);
	}
	pfsfree(blk.data);
}

/* Repair hardlink. If a hardlink is removed that has consequences for
 * the linkchain and the linked to file.
 */
static error_t RepairHardLink(struct direntry *de, c_dirblock_t *dirblok)
{
	struct extrafields extra;
	struct direntry *object;
	struct stray *s;
	canode_t linknode, dirnode;
	c_dirblock_t blk;
	uint32 objectdir;
	error_t error;
	bool chained;
	int type;

	stats.numhardlink++;
	if ((error = GetExtraFields(&extra, de)))
		return e_remove;

	if (!extra.link)
	{
		addfileerror("Invalid hardlink");
		return e_remove;
	}

	/* check linknode linkdir (anode.blocknr) reference (objectdir is
	 * checked by CheckLinkChain) */
	objectdir = GetAnode(&linknode, de->anode, true) && linknode.blocknr == dirblok->data->anodenr ? linknode.clustersize : 0;

	/* Check object reference
	 * Find anodenr in objectdir, with problem of possible
     * corruption. A directory that this pass has not found counts when
	 * the root leads to it.
	 * It is not checked if the link itself is infact a link, 
     * just that it exists.
	 */
	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	object = GetAnode(&dirnode, objectdir, false) &&
		(objectdir == ss.treedir || bg_IsItemUsed(volume.resbitmap, dirnode.blocknr) || InTree(objectdir, false)) ?
		FindInDir(objectdir, extra.link, &blk, NULL) : NULL;
	if (object)
		ss.treedir = objectdir;
	type = object ? object->type : 0;
	chained = object && Chained(object, de->anode);
	pfsfree(blk.data);
	switch (type)
	{
		case 0:
			if (LinksWait())
			{
				/* nobody else gets its anode meanwhile; of two entries for it one goes, before the first takes the object */
				if (objectdir && AnodeUsed(de->anode))
					NewerWaits(de->anode, dirblok);
				return e_none;
			}
			if (TakesObject(de, &extra, objectdir ? linknode.next : 0, dirblok))
				return de->type == ST_USERDIR ? RepairDir(de, dirblok) : RepairFile(de, dirblok);
			addfileerror(objectdir ? "Dangling hardlink" : "Invalid linknode directory reference");
			return e_remove;

		case ST_FILE:
		case ST_ROLLOVERFILE:
		case ST_SOFTLINK:
		case ST_LINKFILE:
			if (de->type == ST_LINKDIR)
			{
				fixedfileerror("Invalid hardlink");
				de->type = ST_LINKFILE;
				volume.writeblock((cachedblock_t *)dirblok);
			}
			break;

		default:
			if (de->type == ST_LINKFILE)
			{
				fixedfileerror("Invalid hardlink");
				de->type = ST_LINKDIR;
				volume.writeblock((cachedblock_t *)dirblok);
			}
			break;
	}

	if ((error = AnodeUsed(de->anode)) && NewerWaits(de->anode, dirblok))
		return e_none;

	/* an older entry of the object, or a chain that was cut: who deletes the object would take the file from the link */
	if (!error && !chained)
	{
		fixedfileerror("Invalid hardlink chain");
		if (mode == repair)
		{
			s = pfsmalloc(sizeof(*s));
			s->next = ss.strays;
			s->link = de->anode;
			s->object = extra.link;
			ss.strays = s;
			redosyntax = true;
		}
	}
	return error;
}


static error_t RepairSoftLink(struct direntry *de, c_dirblock_t *dirblok)
{
	stats.numsoftlink++;
	if (de->fsize >= volume.blocksize)	/* the handler stores up to BLOCKSIZE-1 characters */
		return e_invalid_softlink;

	return RepairFile(de, dirblok);
}

static error_t RepairRollover(struct direntry *de, c_dirblock_t *dirblok)
{
	struct extrafields extra;
	error_t error;

	stats.numrollover++;
	if ((error = GetExtraFields(&extra, de)))
		return error;

	if (extra.virtualsize > de->fsize ||
		extra.rollpointer > de->fsize)
	{
		extra.virtualsize = 0;
		extra.rollpointer = 0;
		if (SetExtraFields(&extra, de, dirblok))
			addfileerror("Invalid rollover fields");
		else
			fixedfileerror("Invalid rollover fields");
	}

	return RepairFile(de, dirblok);
}


/*
 * Helper functions
 */

/* Upper bound on the length of an anode chain: a chain cannot have more
 * links than there are anodes in the reserved area. Used to break out of
 * a chain that loops back on itself, which would otherwise be walked
 * forever - the chain walks have no CTRL-C check either.
 */
static uint32 MaxAnodeChain(void)
{
	uint32 blocks, perblock;

	if (!rbl || !volume.rescluster || rbl->lastreserved < rbl->firstreserved)
		return 1;

	perblock = ANODES_PER_BLOCK;
	if (!perblock)
		return 1;

	blocks = (rbl->lastreserved - rbl->firstreserved + 1) / volume.rescluster;
	if (blocks > MAX_ANODE_CHAIN / perblock)
		return MAX_ANODE_CHAIN;

	return blocks * perblock;
}

/* Last anode of the loop that the chain from [head] runs into: the one
 * that links back to an anode seen before. 0 if the chain ends or cannot be
 * read. Brent's cycle detection gives the loop length, then a second walk
 * finds where the loop starts.
 * REPAIR fills lost anodes on its first walk (FillHole): where one leads is known
 * then, before anything is linked into the chain.
 */
static uint32 ChainLoopEnd(uint32 head)
{
	canode_t node;
	uint32 tortoise, hare, power, lam, i;

	if (!GetAnode(&node, head, mode == repair))
		return 0;
	tortoise = head;
	hare = node.next;
	power = lam = 1;
	while (hare != tortoise)
	{
		if (!hare)
			return 0;
		if (power == lam)
		{
			tortoise = hare;
			power <<= 1;
			lam = 0;
		}
		if (!GetAnode(&node, hare, mode == repair))
			return 0;
		hare = node.next;
		lam++;
	}

	/* hare runs lam anodes ahead; they meet at the first anode of the loop */
	tortoise = hare = head;
	for (i = 0; i < lam; i++)
	{
		if (!GetAnode(&node, hare, false))
			return 0;
		hare = node.next;
	}
	while (tortoise != hare)
	{
		if (!GetAnode(&node, tortoise, false))
			return 0;
		tortoise = node.next;
		if (!GetAnode(&node, hare, false))
			return 0;
		hare = node.next;
	}

	/* lam - 1 anodes on is the one that links back */
	for (i = 1; i < lam; i++)
	{
		if (!GetAnode(&node, tortoise, false))
			return 0;
		tortoise = node.next;
	}
	return tortoise;
}

static error_t RemoveDirEntry(struct direntry *de, c_dirblock_t *dirblk)
{
	uint8 *dest, *source, *base, *end;
	uint32 entrysize, movelen;

	base = (uint8 *)dirblk->data;
	end  = base + SIZEOF_RESBLOCK;
	dest = (uint8 *)de;
	entrysize = de->next;
	source = dest + entrysize;

	/* the entry has to lie entirely inside the block */
	if (!entrysize || dest < base + offsetof(dirblock_t, entries) || source > end)
		return e_fatal_error;

	/* Move only what follows the entry. The old length was the distance
	 * from the entry to the end of the block, which read 'entrysize'
	 * bytes of heap past the buffer and wrote them into the tail of the
	 * block. Clear the bytes the move vacates, so the chain keeps
	 * terminating on a zero 'next' instead of on whatever was there.
	 */
	movelen = end - source;
	memmove(dest, source, movelen);
	memset(dest + movelen, 0, entrysize);
	volume.writeblock((cachedblock_t *)dirblk);

	return e_none;
}


/* remove node from the anodechain of a directory. When the entry of that is an older one the head
 * can be a file's by now: with data blocks in the next anode it stays as it is
 */
static error_t DeleteAnode(uint32 anodechain, uint32 node)
{
	canode_t prev_node, next_node;
	uint32 previous, guard;

	/* node is head */
	if (anodechain == node)
	{
		if (!GetAnode(&next_node, node, false))
			return e_anode_error;

		if (!next_node.next || !GetAnode(&next_node, next_node.next, false) || next_node.blocknr > rbl->lastreserved)
			return e_anode_error;

		SaveAnode(&next_node, node);
	}
	else
	{
		/* find previous */
		previous = anodechain;
		guard = MaxAnodeChain();
		while (true)
		{
			/* a chain that does not contain 'node', or loops, used to
			 * be walked forever (a zero 'next' re-read anode 0)
			 */
			if (!previous || !guard--)
				return e_anode_error;

			if (!GetAnode(&prev_node, previous, false))
				return e_anode_error;

			if (prev_node.next == node) 
				break;		// we found it

			previous = prev_node.next;
		}

		prev_node.next = GetAnode(&next_node, node, false) ? next_node.next : 0;
		SaveAnode(&prev_node, prev_node.nr);
	}
	
	return e_none;
}

/* Get the directory entry extension fields
 */
static error_t GetExtraFields(struct extrafields *extrafields, struct direntry *de)
{
	uint16 *extra = (uint16 *)extrafields;
	uint16 *fields = (uint16 *)(((uint8 *)de)+de->next);
	uint16 *limit = (uint16 *)((uint8 *)de + ((sizeof(struct direntry) + de->nlength + *FILENOTE(de)) & 0xfffe));
	uint16 flags, i;

	// extract extrafields from directoryentry: only what lies behind the filenote
	flags = fields > limit ? *(--fields) : 0;
	for (i=0; i < sizeof(struct extrafields)/2; i++, flags>>=1)
	{
		if ((flags&1) && fields <= limit)
		{
			// a field the flags name is not there: none of them count, as in the handler
			memset(extrafields, 0, sizeof(struct extrafields));
			flags = 0;
			break;
		}
		*(extra++) = (flags&1) ? *(--fields) : 0;
	}

	// check flags field
	if (flags)
		addfileerror("Unknown extrafield flags found (ignored)");

	// patch protection lower 8 bits
	extrafields->prot |= de->protection;
	return e_none;
}

/* Set extrafields. Fails without a change when the new entry does not fit.
 */
static error_t SetExtraFields(struct extrafields *extrafields, struct direntry *from,
	 c_dirblock_t *dirblk)
{
	uint8 entrybuffer[MAX_ENTRYSIZE];
	struct direntry *to, *last;
	uint8 *dest, *start, *end;
	uint32 movelen;
	int diff;

	/* the copy and the rebuilt entry must fit the buffer and the one byte next */
	if (from->next > sizeof(entrybuffer) ||
		((sizeof(struct direntry) + from->nlength + *FILENOTE(from)) & 0xfffe) + sizeof(struct extrafields) + 2 > sizeof(entrybuffer))
		return e_direntry_error;

	to = (struct direntry *)entrybuffer;
	memcpy(to, from, from->next);
	AddExtraFields(to, extrafields);

	/* make room for new direntry */
	diff = to->next - from->next;
	dest = (uint8 *)from + to->next;
	start = (uint8 *)from + from->next;
	end = (uint8 *)dirblk->data + SIZEOF_RESBLOCK;
	if (diff > 0)
	{
		/* the entries behind must stay inside the block */
		for (last = from; DirEntryFits(last, dirblk, 1) && last->next; last = NEXTENTRY(last));
		if ((uint8 *)last + diff >= end)
			return e_direntry_error;
	}
	movelen = (diff > 0) ? (end - dest) : (end - start);
	memmove(dest, start, movelen);

	/* add new direntry */
	memcpy((uint8 *)from, to, to->next);

	return volume.writeblock((cachedblock_t *)dirblk);
}

static void AddExtraFields(struct direntry *direntry, struct extrafields *extra)
{
	UWORD offset, *dirext;
	UWORD array[16], i = 0, j = 0;
	UWORD flags = 0, orvalue;
	UWORD *fields = (UWORD *)extra;

	/* patch protection lower 8 bits */
	extra->prot &= 0xffffff00;
	offset = (sizeof(struct direntry) + (direntry->nlength) + *FILENOTE(direntry)) & 0xfffe;
	dirext = (UWORD *)((UBYTE *)(direntry) + (UBYTE)offset);

	orvalue = 1;
	/* fill packed field array */
	for (i = 0; i < sizeof(struct extrafields) / 2; i++)
	{
		if (*fields)
		{
			array[j++] = *fields++;
			flags |= orvalue;
		}
		else
		{
			fields++;
		}

		orvalue <<= 1;
	}

	/* add fields to direntry */
	i = j;
	while (i)
		*dirext++ = array[--i];
	*dirext++ = flags;

	direntry->next = offset + 2 * j + 2;
}


/* The type of the entry of a hard link in the chain of [object], that has its entry in [dirblk]; 0
 * without one. When it names another object the newer one of the two entries is right: this link
 * leaves the chain, or its entry goes in the next pass.
 */
static int LinkType(canode_t *link, uint32 object, c_dirblock_t *dirblk)
{
	struct extrafields extra;
	struct direntry *de;
	c_dirblock_t blk;
	int type;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	de = FindInDir(link->blocknr, link->nr, &blk, NULL);
	type = de ? de->type : 0;
	if (type == ST_LINKFILE || type == ST_LINKDIR)
	{
		GetExtraFields(&extra, de);
		if (extra.link != object && (blk.data->datestamp >= dirblk->data->datestamp || !NewerWaits(link->nr, dirblk)))
			type = 0;
	}
	pfsfree(blk.data);
	return type;
}

/* Repair the hardlinks chain referring to a file
 */
static error_t RepairLinkChain(struct direntry *de, c_dirblock_t *dirblk)
{
	struct extrafields extra;
	canode_t linknode, prev = { 0 };
	error_t error;
	uint32 nr, parent, guard;
	int type;

	/* check extra fields */
	if ((error = GetExtraFields(&extra, de)))
		return error;

	/* check if object has a linkchain */
	if (!extra.link)
		return e_none;

	/* a chain that loops back ends behind its last new link */
	if ((guard = ChainLoopEnd(extra.link)))
	{
		fixedfileerror("Hardlink chain loops, cut");
		if (mode != repair || !GetAnode(&linknode, guard, false))
			return e_anode_error;
		linknode.next = 0;
		SaveAnode(&linknode, guard);
	}

	parent = dirblk->data->anodenr;
	guard = MaxAnodeChain();
	for (nr = extra.link; nr; nr = linknode.next)
	{
		if (!guard--)
		{
			addfileerror("Hardlink chain does not end");
			return e_anode_error;
		}

		/* a number that no anode has is no link: the chain ends before it */
		if (!GetAnode(&linknode, nr, true))
		{
			memset(&linknode, 0, sizeof(linknode));
			linknode.nr = nr;
		}

		type = LinkType(&linknode, de->anode, dirblk);

		// check objectdir (clustersize) against actual objectdir
		if (linknode.clustersize != parent && (type == ST_LINKFILE || type == ST_LINKDIR))
		{
			fixedfileerror("Invalid hardlink");
			linknode.clustersize = parent;
			SaveAnode(&linknode, linknode.nr);
		}

		// check linkdir left to HardLink::Check
		if (linknode.clustersize == parent && (type || LinksWait()))
			prev = linknode;
		else if (LinksWait())
			return e_none;
		else
		{
			/* No link entry names the anode: it leaves the chain and is left
			 * alone. With another objectdir it is no link anode, maybe another
			 * file's, and the chain ends before it. A link entry names its
			 * anode by number, so the next one cannot move into the head.
			 */
			if (linknode.clustersize != parent)
			{
				fixedfileerror("Invalid hardlink chain, cut");
				linknode.next = 0;
			}
			else
				fixedfileerror("Dangling hardlink");

			if (linknode.nr == extra.link)
			{
				extra.link = linknode.next;
				if (SetExtraFields(&extra, de, dirblk))
					addfileerror("Invalid hardlink chain");
			}
			else
			{
				prev.next = linknode.next;
				SaveAnode(&prev, prev.nr);
			}
		}
	}
	return e_none;
}

/* Get & check an anode
 */
static error_t CheckAnode(canode_t *anode, uint32 nr, bool fix)
{
	/* if an anodeblock does not exist, it is considered empty */
	if (!GetAnode(anode, nr, fix))
		return e_empty;

	if (anode->clustersize == 0 && anode->blocknr == 0 && anode->next == 0)
		return e_empty;

	return e_none;
}

/* Search file by anodenr in a directory: its entry in [dirblk], NULL for not found. With [all] none
 * is searched, the anodes of all entries are marked there.
 */
static struct direntry *FindInDir(uint32 diranodenr, uint32 target, c_dirblock_t *dirblk, bitmap_t *all)
{
	canode_t anode;
	struct direntry *de;
	error_t error = e_none;
	uint32 seen = diranodenr, steps = 0, power = 1;

	while (error == e_none && diranodenr)
	{
		if (!GetAnode(&anode, diranodenr, false))
			break;

		/* of a block with a bad sector the entries in front of it, as the repair keeps them */
		if ((error = volume.getblock((cachedblock_t *)dirblk, anode.blocknr)) == e_read_error)
		{
			ReadFront(dirblk->data, anode.blocknr);
			dirblk->blocknr = anode.blocknr;
			error = e_none;
		}
		if (error)
			break;

		de = FIRSTENTRY(dirblk);
		/* a wrong length may still be on the disk: what is behind it is not lost */
		while (RepairEntryLength(de, dirblk), DirEntryFits(de, dirblk, 0) && de->next > 1)
		{
			if (all)
				bg_ItemUsed(all, (de->anode >> 16) * ANODES_PER_BLOCK + (uint16)de->anode);
			else if (de->anode == target)
				return de;

			/* step over an odd length as the repair evens it: no odd address for a 68000 */
			de = (struct direntry *)((uint8 *)de + (de->next & ~1));
		}

		/* a chain that loops back comes to [seen] again (Brent) */
		if ((diranodenr = anode.next) == seen)
			break;
		if (++steps == power)
		{
			seen = diranodenr;
			power <<= 1;
			steps = 0;
		}
	}
	return NULL;
}

/* The type of that entry, 0 for not found */
int SearchInDir(uint32 diranodenr, uint32 target)
{
	c_dirblock_t dirblk;
	struct direntry *de;
	int ftype;

	dirblk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	de = FindInDir(diranodenr, target, &dirblk, NULL);
	ftype = de ? de->type : 0;
	pfsfree (dirblk.data);
	return ftype;
}

/**************************************
 * Anode tree checker				L2 
 **************************************/

/* Check anode tree.
 * Returns fatal errors (e_none = continue)
 */
static error_t RepairAnodeTree(void)
{
	int i;
	error_t error;
	uint32 child_blk_nr;

	volume.showmsg("Checking anodetree\n");
	if (rbl->options & MODE_SUPERINDEX)
	{
		volume.status(0, "Anodetree", 100);
		RenewSlots((cachedblock_t *)&rext, SBLKID, rext.data->superindex, MAXSUPER + 1, 0);

		for (i=0; i<MAXSUPER+1; i++)
		{
			if ((child_blk_nr = rext.data->superindex[i]))
			{
				error = RepairSuperIndex(&rext.data->superindex[i], i);
				if (error == e_not_found && mode == repair)
				{
					/* a lost block with nothing to index: an empty slot */
					rext.data->superindex[i] = 0;
					error = e_none;
				}
				if (error || aborting)
					return error;

				if (rext.data->superindex[i] != child_blk_nr)
					volume.writeblock((cachedblock_t *)&rext);
			}
		}
	}
	else
	{
		volume.status(0, "Anodetree", 100);

		for (i=0; i<MAXSMALLINDEXNR+1; i++)
		{
			if ((child_blk_nr = rbl->idx.small.indexblocks[i]))
			{
				error = RepairAnodeIndex(&rbl->idx.small.indexblocks[i], i);
				if (error == e_not_found && mode == repair)
				{
					rbl->idx.small.indexblocks[i] = 0;
					error = e_none;
				}
				if (error || aborting)
					return error;

				if (rbl->idx.small.indexblocks[i] != child_blk_nr)
					c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
			}
		}
	}

	return e_none;
}

error_t RepairSuperIndex(uint32 *bloknr, uint32 seqnr)
{
	return RepairIndexBlock(SBLKID, RepairAnodeIndex, bloknr, seqnr);
}

error_t RepairAnodeIndex(uint32 *bloknr, uint32 seqnr)
{
	volume.progress(0, 0);	// reset progress bar
	return RepairIndexBlock(IBLKID, RepairAnodeBlock, bloknr, seqnr);
}

/* A block without its id is still the current one when it is of an update
 * the rootblock knows. A backup is an older copy: all written since would
 * go with it. With the id of another kind of block it was written to the
 * wrong place.
 */
static bool OnlyIdLost(uint16 id, uint32 datestamp)
{
	switch (id)
	{
		case DBLKID: case ABLKID: case IBLKID: case BMBLKID: case BMIBLKID:
		case DELDIRID: case EXTENSIONID: case SBLKID:
			return false;
	}
	return datestamp && datestamp <= rbl->datestamp;
}

/* The anodes in front of a bad sector are newer than those of the backup: they go into
 * it, or back to their place when there is none, the others empty. *bloknr can be read
 * then. False when the front does not tell that it is this anode block, when the copy
 * found is the newer one (an older index names older blocks), or when the disk does not
 * take the block back.
 */
static bool KeepAnodes(uint32 *bloknr, uint32 seqnr)
{
	c_anodeblock_t ablk = { *bloknr, check };
	anodeblock_t *front = pfscalloc(1, SIZEOF_RESBLOCK);
	uint32 bytes = ReadFront(front, *bloknr), backup = 0;
	bool keep = front->id == ABLKID && front->seqnr == seqnr;

	ablk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	if (keep)
	{
		volume.status(1, "Searching anode block", 256);
		if ((backup = SearchBlock(ABLKID, seqnr, *bloknr, 0, 0, 0)))
			volume.getblock((cachedblock_t *)&ablk, backup);
		keep = ablk.data->datestamp <= front->datestamp &&
			(backup || c_ClearBlock(volume.firstblock + *bloknr + bytes / volume.blocksize, SIZEOF_RESBLOCK - bytes));
	}
	if (keep)
	{
		/* the last one can end in the bad sector */
		memcpy(ablk.data, front, bytes - (bytes - sizeof(anodeblock_t)) % sizeof(anode_t));
		volume.writeblock((cachedblock_t *)&ablk);
		UpdateCache();		/* before it is named, as in NewestBlocks */
		if (backup)
		{
			sprintf(bericht, "Replaced block %lu with backup %lu", *bloknr, backup);
			*bloknr = backup;
		}
		fixederror(backup ? bericht : NULL);
	}
	pfsfree (ablk.data);
	pfsfree (front);
	return keep;
}

/* missing: check of first, reserved anodes.
 * if blocknr is 0 --> search and build
 */
error_t RepairAnodeBlock(uint32 *bloknr, uint32 seqnr)
{
	error_t error = e_none;
	c_anodeblock_t ablk = { 0 };	/* blocknr stays 0 when the read fails */
	uint32 oldbloknr;
	bool own;

	// get anodeblock
	ablk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	if (*bloknr)
	{
		if ((error = volume.getblock((cachedblock_t *)&ablk, *bloknr)))
		{
			bool lost = LostBlock(error, (cachedblock_t *)&ablk);

			if (!lost || (error == e_read_error && KeepAnodes(bloknr, seqnr)))
			{
				pfsfree (ablk.data);
				return lost ? RepairAnodeBlock(bloknr, seqnr) : error;
			}
		}
		error = e_none;

		enterblock(*bloknr);
	}

	// check syntax block
	if (ss.stage == syntax)
	{
		if (ablk.data->id != ABLKID || ablk.data->seqnr != seqnr)
		{
			if (*bloknr)
			{
				sprintf(bericht, "Anodeblock seqnr %lu blocknr %lu has an incorrect id", seqnr, *bloknr);
				adderror(bericht);
			}

			if (mode == repair)
			{
				volume.status(1, "Searching anode block", 256);
				oldbloknr = *bloknr;
				/* the index names it and its number is right, or one that no anode block
				 * can ever have had (anode numbers have 16 bits for it). With any other
				 * number it may be an old block where a write got lost
				 */
				own = oldbloknr && ablk.blocknr == oldbloknr && (ablk.data->seqnr == seqnr ||
					(ablk.data->id == ABLKID && ablk.data->seqnr > 0xffff));
				if (!(own && (ablk.data->id == ABLKID || OnlyIdLost(ablk.data->id, ablk.data->datestamp))) &&
					(*bloknr = SearchBlock(ABLKID, seqnr, oldbloknr, 0, 0, 0)))
				{
					sprintf(bericht, "Replaced block %lu with backup %lu", oldbloknr, *bloknr);
					fixederror(bericht);
				}
				else if (own)
				{
					ablk.data->id = ABLKID;
					ablk.data->seqnr = seqnr;
					volume.writeblock((cachedblock_t *)&ablk);
					*bloknr = oldbloknr;
					fixederror("Anode block id restored");
				}
				else
				{
					/* remove corrupt block */
					fixederror("No replacement found - removing block");
					pfsfree (ablk.data);
					exitblock();
					return e_remove;
				}
			}
		}
		else if (mode == repair)
			FillHole(&ablk, ANODES_PER_BLOCK);
	}

	ResBlockUsed(*bloknr);
	pfsfree (ablk.data);
	exitblock();
	return error;
}

/**************************************
 * Bitmap tree checker				L2 
 **************************************/

/* Check bitmap tree.
 * Returns fatal errors (e_none = continue)
 */
static error_t RepairBitmapTree(void)
{
	error_t error = e_none;
	uint32 i, num;
	uint32 blknr;

	volume.status(0, "Bitmap", 100);
	volume.showmsg("Checking bitmap\n");

	num = (volume.lastblock - volume.firstblock - rbl->lastreserved + 31) / 32;
	num = (num + INDEX_PER_BLOCK*INDEX_PER_BLOCK - 1)/(INDEX_PER_BLOCK * INDEX_PER_BLOCK);
	for (i=0; i < ((rbl->options & MODE_SUPERINDEX) ? (MAXBITMAPINDEX + 1) : (MAXSMALLBITMAPINDEX + 1)); i++)
	{
		blknr = rbl->idx.large.bitmapindex[i];
		if (i < num)
		{
			/* force bitmapindexblock to be searched and created */
			if (!blknr)
				rbl->idx.large.bitmapindex[i] = rbl->lastreserved;

			if ((error = RepairBitmapIndex(&rbl->idx.large.bitmapindex[i], i)) || aborting)
				return error;
			
			if (rbl->idx.large.bitmapindex[i] != blknr)
				c_WriteBlock((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
		}
	}

	return e_none;
}


/* change blocknr if necessary
 */
error_t RepairBitmapIndex(uint32 *bloknr, uint32 seqnr)
{
	volume.progress(0, 0);	// reset progress bar
	return RepairIndexBlock(BMIBLKID, RepairBitmapBlock, bloknr, seqnr);
}

error_t RepairBitmapBlock(uint32 *bloknr, uint32 seqnr)
{
	error_t error = e_none;
	c_bitmapblock_t bmblk;
	uint32 oldbloknr;

	if (GetBuildBlock(BMBLKID, seqnr))
		return e_none;

	// get bitmapblock
	bmblk.data = pfscalloc(1, SIZEOF_RESBLOCK);

	if (*bloknr)
	{
		if ((error = volume.getblock((cachedblock_t *)&bmblk, *bloknr)) && !LostBlock(error, (cachedblock_t *)&bmblk))
		{
			pfsfree (bmblk.data);
			return error;
		}
		error = e_none;
	}

	enterblock(*bloknr);

	// check syntax block
	if (ss.stage == syntax)
	{
		if (bmblk.data->id != BMBLKID || bmblk.data->seqnr != seqnr)
		{
			if (*bloknr)
			{
				sprintf(bericht, "Bitmapblock seqnr %lu blocknr %lu has an incorrect id", seqnr, *bloknr);
				adderror(bericht);
			}

			if (mode == repair)
			{
				volume.status(1, "Searching bitmap block", 256);
				oldbloknr = *bloknr;
				if ((*bloknr = SearchBlock(BMBLKID, seqnr, oldbloknr, 0, 0, 0)))
				{
					sprintf(bericht, "Replaced block %lu with backup %lu", oldbloknr, *bloknr);
					fixederror(bericht);
				}
				else
				{
					volume.showmsg("No replacement block found\n");
					pfsfree (bmblk.data);
					error = BuildBitmapBlock(&bmblk, seqnr);
					exitblock();
					if (error)
						adderror("Building new bitmapblock failed");
					else
						fixederror("New bitmapblock created");
					return error;
				}
			}
		}
	}

	ResBlockUsed(*bloknr);
	pfsfree (bmblk.data);
	exitblock();
	return error;
}

/**************************************
 * Check index blocks.
 * Returns fatal errors (e_none = continue)
 */
error_t RepairIndexBlock(uint16 bloktype, error_t (*repairchild)(uint32 *, uint32),
	uint32 *bloknr, uint32 seqnr)
{
	error_t error = e_none;
	c_indexblock_t iblk = { 0 };
	cachedblock_t *cblk;
	int i;
	uint32 child_blk_nr, oldbloknr;

	enterblock(*bloknr);

	if ((cblk = GetBuildBlock(bloktype, seqnr)))
		iblk = *(c_indexblock_t *)cblk;

	if (!iblk.data)
	{
		iblk.data = pfscalloc(1, SIZEOF_RESBLOCK);

		/* read or build indexblock
		 */
		if ((error = volume.getblock((cachedblock_t *)&iblk, *bloknr)) && !LostBlock(error, (cachedblock_t *)&iblk))
		{
			pfsfree (iblk.data);
			return error;
		}
		error = e_none;

		/* check id */
		if (ss.stage == syntax)
		{
			if (iblk.data->id != bloktype || iblk.data->seqnr != seqnr)
			{
				if (*bloknr)
				{
					sprintf(bericht,
						"Indexblock %lu blocknr %lu type %lx has incorrect id of %lx, %lu",
						seqnr, *bloknr,	(unsigned long)bloktype, (unsigned long)iblk.data->id, iblk.data->seqnr);
					adderror(bericht);
				}

				if (mode == repair)
				{
					volume.status(1, "Searching index block", 256);
					oldbloknr = *bloknr;
					/* as an anode block: the tree names it and its number is right */
					if (oldbloknr && iblk.blocknr == oldbloknr && iblk.data->seqnr == seqnr &&
						OnlyIdLost(iblk.data->id, iblk.data->datestamp))
					{
						iblk.data->id = bloktype;
						volume.writeblock((cachedblock_t *)&iblk);
						fixederror("Index block id restored");
					}
					else if ((*bloknr = SearchBlock(bloktype, seqnr, oldbloknr, 0, 0, 0)))
					{
						sprintf(bericht, "Replaced block %lu with backup %lu", oldbloknr, *bloknr);
						fixederror(bericht);
						RenewIndex(bloktype, *bloknr, seqnr);
						pfsfree (iblk.data);
						return RepairIndexBlock(bloktype, repairchild, bloknr, seqnr);
					}
					else
					{
						volume.showmsg("No replacement block found\n");
						pfsfree (iblk.data);
						/* build only for blocks found to index (a bitmap index
						 * that is needed is built empty, its blocks follow)
						 */
						if ((error = BuildIndexBlock(&iblk, bloktype, seqnr,
								!oldbloknr || bloktype != BMIBLKID)))
						{
							/* the caller empties the slot of a lost block: that is the repair */
							if (error == e_not_found && oldbloknr)
								fixederror("No replacement found - removing block");
							else
								adderror("Building new indexblock failed");
							exitblock();
							return error;
						}
						/* the slot stays in use: the size of the anode bitmap and the
						 * next pass go by it, until the block gets its place
						 */
						if (bloktype != BMIBLKID)
							*bloknr = oldbloknr;
						fixederror("New indexblock created");
					}
				}
				else
				{
					/* check mode failure */
					ResBlockUsed(*bloknr);
					pfsfree(iblk.data);
					return e_none;
				}
			}
		}
	}

	RenewSlots((cachedblock_t *)&iblk, bloktype == SBLKID ? IBLKID : bloktype == IBLKID ? ABLKID : BMBLKID,
		(uint32 *)iblk.data->index, LONGS_PER_BMB, seqnr * LONGS_PER_BMB);

	for (i=0; i<LONGS_PER_BMB; i++)
	{
		if ((child_blk_nr = iblk.data->index[i]))
		{
			volume.progress(0, 1);
			switch (repairchild((uint32 *)&iblk.data->index[i], seqnr*LONGS_PER_BMB + i))
			{
				case e_none:
					break;

				default:
					/* kill block */
					iblk.data->index[i] = 0;
					break;
			}

			if (aborting)
				break;

			/* save changes */
			if (child_blk_nr != iblk.data->index[i] && iblk.mode == check)
				volume.writeblock((cachedblock_t *)&iblk);
		}
	}
	
	exitblock();
	if (iblk.mode == check)
	{
		/* not necessary (allowed) for generated blocks */
		ResBlockUsed(*bloknr);
		pfsfree (iblk.data);
	}
	return error;
}


/**************************************
 * Bitmap Generator					L3
 **************************************/

// public data

// enable flags

// public functions

static error_t InitReservedBitmap(void)
{
	uint32 reservedsize, bloknr, cluster;

	KillReservedBitmap();

	/* 19.2 can write the extension over the one before, in front of the rootblock. When the power
	 * went in between, the blocks are those of the last commit, but the bitmap behind the rootblock
	 * is older and has them free. The handler writes nothing until the dates agree (IsRootTorn).
	 */
	if (rext.data->datestamp == rbl->datestamp + 1)
	{
		fixederror("Rootblock older than its extension");
		rbl->datestamp++;
		ss.nbits = 0;
	}

	if (rbl->firstreserved != 2)
	{
		fixederror("Illegal firstreserved");
		rbl->firstreserved = 2;
	}

	volume.lastreserved = rbl->lastreserved;
	reservedsize = rbl->lastreserved/volume.rescluster - rbl->firstreserved + 1;

	/* format makes the area a multiple of 32 blocks and keeps a twentieth of the others free. When that
	 * does not fit (one of the two is damaged, or that twentieth is one of pfsdoctor) the bitmap behind
	 * the rootblock tells the end. Without it an area up to an eighth of the volume counts as right.
	 */
	bloknr = rbl->lastreserved;
	if (bloknr <= rbl->firstreserved || (bloknr - rbl->firstreserved + 1) % (32 * volume.rescluster) ||
		rbl->alwaysfree != (volume.disksize - bloknr - 1) / 20)
	{
		bloknr = BitmapLastReserved(rbl, &cluster);
		if (!bloknr && rbl->lastreserved > rbl->firstreserved && (reservedsize <= volume.disksize/8 || SizeFits(rbl, volume.disksize, 0)))
			bloknr = rbl->lastreserved;
	}

	if (!bloknr || bloknr != rbl->lastreserved)
	{
		sprintf(bericht, "Illegal reserved area size of %lu blocks", reservedsize);
		adderror(bericht);

		if (!bloknr && !(bloknr = SearchLastReserved(&volume)))
			return e_fatal_error;

		fixederror(NULL);
		rbl->lastreserved = volume.lastreserved = bloknr;
		reservedsize = rbl->lastreserved/volume.rescluster - rbl->firstreserved + 1;
	}

	if ((rext.data->reserved_roving + 31)/32 > reservedsize)
	{
		rext.data->reserved_roving = 0;
		volume.writeblock((cachedblock_t *)&rext);
	}

	// check cluster size which is the rootblock together with the reserved bitmap.
	// There is one bit per reserved block in the reserved bitmap
	cluster = 1 + ((reservedsize > 125*32) ? (reservedsize - 125*32 + 256*32 - 1)/(256*32) : 0);
	// cluster is rounded up to closest reserved blocksize
	cluster = (((cluster + rbl->reserved_blksize / 1024 - 1) & ~(rbl->reserved_blksize / 1024 - 1)) * 1024)>>volume.blockshift;
	if (rbl->rblkcluster != cluster)
	{
		rbl->rblkcluster = cluster;
		fixederror("Wrong rootblock cluster size");
	}
	
	volume.resbitmap = bg_InitBitmap(rbl->firstreserved, rbl->lastreserved, volume.rescluster);

	/* mark rootblock cluster as used */
	for (bloknr = 2; bloknr < 2+cluster; bloknr += volume.rescluster)
		ResBlockUsed(bloknr);

	return e_none;
}

/* assumes valid anodetree syntax
 */
static error_t InitAnodeBitmap(void)
{
	c_indexblock_t iblk;
	int i;
	uint32 s;
	error_t error;

	KillAnodeBitmap();
	iblk.data = pfscalloc(1, SIZEOF_RESBLOCK);

	/* determine number of anodebitmap blocks
	 * If any anode or indexblocks are generated, the anodebitmap has to be
     * destroyed and regenerated.
	 */
	if (rbl->options & MODE_SUPERINDEX)
	{
		for (s=MAXSUPER; !rext.data->superindex[s] && s; s--);

		if ((error = GetResBlock((cachedblock_t *)&iblk, SBLKID, s, false)))
		{
			pfsfree (iblk.data);
			return error;
		}

		for (i=INDEX_PER_BLOCK - 1; !iblk.data->index[i] && i; i--);
	}
	else
	{
		for (s=0, i=MAXSMALLINDEXNR; !rbl->idx.small.indexblocks[i] && i; i--);
	}

	s = s*INDEX_PER_BLOCK*INDEX_PER_BLOCK*ANODES_PER_BLOCK;
	s += (++i * INDEX_PER_BLOCK * ANODES_PER_BLOCK) - 1;
	volume.anodebitmap = bg_InitBitmap(0, s, 1);
	for (i=0; i<ANODE_ROOTDIR; i++)
		AnodeUsed(i);
	
	pfsfree (iblk.data);
	return e_none;
}

/* Initialise generation of main bitmap
 */
static error_t InitMainBitmap(void)
{
	KillMainBitmap();
	volume.mainbitmap = bg_InitBitmap(rbl->lastreserved+1, 
			volume.lastblock-volume.firstblock, 1);
	return e_none;
}

void KillAnodeBitmap(void)
{
	bg_KillBitmap(&volume.anodebitmap);
}

void KillMainBitmap(void)
{
	bg_KillBitmap(&volume.mainbitmap);
}

void KillReservedBitmap(void)
{
	bg_KillBitmap(&volume.resbitmap);
}

/* The number of bits set in a long of a bitmap, mostly all of them or none */
static uint32 BitsSet(uint32 bits)
{
	uint32 n;

	if (bits == 0xffffffff)
		return 32;
	for (n = 0; bits; bits &= bits - 1)
		n++;
	return n;
}

/* Compare generated reserved bitmap with the actual bitmap
 * and fix differences.
 * Pre:
 *	- syntax disk is correct
 *	- rootblock read
 *	- reserved bitmap generated AND valid
 * Without [all] no block gets free: something may come back in a later pass, and when REPAIR
 * is cut off before that, the next one must not take the blocks of today for older copies.
 * A bitmap that tells nothing (ss.nbits) is written anew at once.
 */
static error_t RepairReservedBitmap(bool all)
{
	rootblock_t *lrb;
	bitmapblock_t *bitmap;
	uint32 i, j, mask, blknr, blocksfree = 0;
	bool dirty = false;
	error_t error;
	uint32 nuba=0, ubna=0;
	uint8 *t;

	volume.status(0, "Validating reserved", volume.resbitmap->lwsize/0xff);

	/* first save current rootblock */
	if ((error = c_WriteBlock ((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize)))
		return error;		
	
	/* now get reserved bitmap with rootblock in memory */
	lrb = pfscalloc(rbl->rblkcluster, volume.blocksize);
	t = (uint8 *)lrb;
	for (i=0; i<rbl->rblkcluster; i++)
	{
		if ((error = c_GetBlock (t, ROOTBLOCK + volume.firstblock + i, volume.blocksize)))
		{
			fixederror("Reserved bitmap could not be loaded");
			if (mode != repair || !c_ClearBlock(ROOTBLOCK + volume.firstblock + i, volume.blocksize))
			{
				pfsfree(lrb);
				return error;
			}
			dirty = true;		/* written anew, from the generated one */
		}
		t += volume.blocksize;
	}

	bitmap = (bitmapblock_t *)(lrb + 1);
	if (bitmap->id != BMBLKID)
	{
		/* this is also done at BUILD ROOTBLOCK */
		if (mode == check || mode == info)
			adderror("Reserved bitmap id is wrong");
		else
			fixederror("Reserved bitmap id was wrong");

		memset(bitmap, 0, rbl->rblkcluster*volume.blocksize - sizeof(*lrb));
		bitmap->id = BMBLKID;
	}

	/* now we can check */
	for (i=0; i<volume.resbitmap->lwsize; i++)
	{
		if (!(i&0xff))
			volume.progress(0, 1);

		/* mostly 32 blocks agree; the area can end within the last long */
		if (bitmap->bitmap[i] == volume.resbitmap->map[i] && i + 1 < volume.resbitmap->lwsize)
		{
			blocksfree += BitsSet(bitmap->bitmap[i]);
			continue;
		}

		for (j=0; j<32; j++)
		{
			mask = 0x80000000 >> j;
			blknr = (i*32 + j)*volume.resbitmap->step + volume.resbitmap->start;

			if (blknr <= volume.resbitmap->stop)
			{
				if ((volume.resbitmap->map[i] & mask) !=
					(bitmap->bitmap[i] & mask) && (all || !(volume.resbitmap->map[i] & mask)))
				{
					if (volume.resbitmap->map[i] & mask)
					{
						nuba++;
						sprintf(bericht, "Reserved block %lu not used but allocated", blknr);
						if (ss.verbose)
							fixederror(bericht);
						lrb->reserved_free++;
					}
					else
					{
						ubna++;
						sprintf(bericht, "Reserved block %lu used but not allocated", blknr);
						if (ss.verbose)
							fixederror(bericht);
						lrb->reserved_free--;
					}
					
					bitmap->bitmap[i] ^= mask;
					dirty = true;
				}
					
				if (bitmap->bitmap[i] & mask)
					blocksfree++;
			}
		}
	}

	if (nuba > 0)
	{
		sprintf(bericht, "%lu reserved blocks not used but allocated", nuba);
		fixederror(bericht);
	}

	if (ubna > 0)
	{
		sprintf(bericht, "%lu reserved blocks used but not allocated", ubna);
		fixederror(bericht);
	}

	// check blocks free
	if (lrb->reserved_free != blocksfree)
	{
		sprintf(bericht, "Wrong number of reserved blocks free (%lu <> %lu)", lrb->reserved_free, blocksfree);
		fixederror(bericht);
		lrb->reserved_free = blocksfree;
		dirty = true;
	}

	error = e_none;
	if (dirty)
	{
		t = (uint8 *)lrb;
		for (i=0; i<lrb->rblkcluster; i++)
		{
			error = c_WriteBlock (t, ROOTBLOCK + volume.firstblock + i, volume.blocksize);
			t += volume.blocksize;
		}
		memcpy(rbl, lrb, SIZEOF_RESBLOCK);
	}
	
	pfsfree(lrb);
	return error;
}

/* Compare generated bitmap with actual bitmap and fix found
 * differences. Pre conditions:
 * - syntax disk correct
 * - main bitmap generated and VALID
 * - rootblock and rext loaded
 */
static error_t RepairMainBitmap(void)
{
	uint32 k=0, i, bmseqnr;
	uint32 mask, wrong, blocksfree = 0;
	c_bitmapblock_t bmb;
	bitmap_t *gbm;
	error_t error = e_none;
	bool dirty = false;
	bool build, changed;
	uint32 nuba=0, ubna=0;

	if (ss.verbose)
		volume.showmsg("Checking main bitmap\n");

	gbm = volume.mainbitmap;
	bmb.data = pfscalloc(1, SIZEOF_RESBLOCK);
	volume.status(0, "Validating main", gbm->lwsize/INDEX_PER_BLOCK);

	for (bmseqnr = 0; bmseqnr < (gbm->lwsize + INDEX_PER_BLOCK - 1) / INDEX_PER_BLOCK; bmseqnr++)
	{
		volume.progress(0, 1);
		/* CTRL-C, but a bitmap that is partly repaired is finished */
		if (aborting && (mode == check || !dirty))
		{
			pfsfree (bmb.data);
			return e_none;
		}

		build = changed = false;
		if ((error = GetResBlock((cachedblock_t *)&bmb, BMBLKID, bmseqnr, true)))
		{
			pfsfree (bmb.data);
			if ((error = BuildBitmapBlock(&bmb, bmseqnr)))
				return error;
			build = true;
		}

		/* check block, 32 bits at once; those behind the end of the volume do not count */
		for (i=0; i<INDEX_PER_BLOCK && k<gbm->lwsize; i++, k++)
		{
			mask = 0xffffffff;
			if (k + 1 == gbm->lwsize)
				mask <<= 31 - (gbm->stop - gbm->start) % 32;

			wrong = (bmb.data->bitmap[i] ^ gbm->map[k]) & mask;
			if (wrong)
			{
				nuba += BitsSet(wrong & gbm->map[k]);
				ubna += BitsSet(wrong & ~gbm->map[k]);
				bmb.data->bitmap[i] ^= wrong;
				dirty = changed = true;
			}
			blocksfree += BitsSet(bmb.data->bitmap[i] & mask);
		}

		if (changed && (error = volume.writeblock((cachedblock_t *)&bmb)))
		{
			pfsfree (bmb.data);
			return error;
		}

		/* the built block is the build list's: the next one read into it
		 * would overwrite it, the next one missing would free it twice
		 */
		if (build)
			bmb.data = pfscalloc(1, SIZEOF_RESBLOCK);
	}

	if (nuba > 0)
	{
		sprintf(bericht, "%lu data blocks not used but allocated", nuba);
		fixederror(bericht);
	}

	if (ubna > 0)
	{
		sprintf(bericht, "%lu data blocks used but not allocated", ubna);
		fixederror(bericht);
	}

	// check blocks free
	rbl->blocksfree += nuba - ubna;
	if (rbl->blocksfree != blocksfree)
	{
		sprintf(bericht, "Wrong number of blocks free (%lu <> %lu)\n", rbl->blocksfree, blocksfree);
		fixederror(bericht);
		rbl->blocksfree = blocksfree;
		dirty = true;
	}

	if (dirty)
		error = c_WriteBlock ((uint8 *)rbl, ROOTBLOCK + volume.firstblock, volume.blocksize);
	
	pfsfree (bmb.data);
	return error;
}

/* the index has no anode block seqnr, unlike a block that cannot be read */
static bool AnodeBlockMissing(uint32 seqnr)
{
	cachedblock_t blk;
	error_t error;

	blk.data = pfscalloc(1, SIZEOF_RESBLOCK);
	error = GetResBlock(&blk, ABLKID, seqnr, false);
	pfsfree(blk.data);
	return error == e_not_found;
}

/* Compare anodes with generated anode bitmap. Fix found
 * differences. Pre conditions:
 * - syntax disk correct
 * - anode bitmap generated and VALID
 * - rootblock and rext loaded
 */
static error_t RepairAnodeBitmap(void)
{
	uint32 i, anodenr, missingseq = ~0UL;
	int anodeused;
	canode_t anode;
	bitmap_t *gbm = volume.anodebitmap;
	error_t error;
	uint32 nuba=0, ubna=0;
	uint32 progress = (gbm->stop - gbm->start) / 70, next = 0;
	/* anode i is number offset of block seqnr, counted along without a division for each */
	uint32 perblock = ANODES_PER_BLOCK, seqnr = 0, offset = 0;

	if (ss.verbose)
		volume.showmsg("Checking anode bitmap\n");
	volume.status(0, "Validating anodes", (gbm->stop - gbm->start)/32);

	for (i=0; i<=gbm->stop; i++, offset++)
	{
		if (offset == perblock)
		{
			offset = 0;
			seqnr++;
		}

		if (i >= next)
		{
			next += progress;
			volume.progress(0,1);
			/* CTRL-C, but anodes that are partly repaired are finished */
			if (aborting && (mode == check || !(nuba + ubna)))
				return e_none;
		}

		/* 32 anodes of a missing block and nobody has one of them */
		if (seqnr == missingseq && !(i%32) && offset + 32 <= perblock && gbm->map[i/32] == 0xffffffff)
		{
			i += 31;
			offset += 31;
			continue;
		}

		anodeused = !(gbm->map[i/32] & (0x80000000UL >> i%32));
		anodenr = (seqnr << 16) + offset;

		/* a missing anode block holds only empty anodes, look it up once */
		if (seqnr == missingseq)
			error = e_empty;
		else if (!GetAnode(&anode, anodenr, false))
		{
			if (AnodeBlockMissing(seqnr))
				missingseq = seqnr;
			error = e_empty;
		}
		else
			error = (anode.clustersize == 0 && anode.blocknr == 0 && anode.next == 0) ? e_empty : e_none;

		if ((error == e_empty) == anodeused)
		{
			if (anodeused)
			{
				if (ss.verbose)
				{
					sprintf(bericht, "Anode %lx used but not allocated", anodenr);
					fixederror(bericht);
				}

				ubna++;
				if (mode == repair)
				{
					anode.clustersize = 0;
					anode.blocknr     = 0xffffffff;
					anode.next        = 0;
					SaveAnode(&anode, anodenr);
				}
			}
			else
			{
				/* before the first of them goes; the next pass finds what was given back */
				if (mode == repair && !nuba && (RestoreDirs(true) || aborting || !volume.anodebitmap || SettleLinks() || Recover()))
					return e_none;
				if (IsAnodeUsed(anodenr))
					continue;		/* no room for its name */

				if (ss.verbose)
				{
					sprintf(bericht, "Anode %lx not used but allocated", anodenr);
					fixederror(bericht);
				}

				nuba++;
				if (mode == repair)
				{
					anode.clustersize =
					anode.blocknr     =
					anode.next        = 0;
					SaveAnode(&anode, anodenr);
				}
			}
		}
	}

	if (nuba > 0)
	{
		sprintf(bericht, "%lu anodes not used but allocated", nuba);
		fixederror(bericht);
	}

	if (ubna > 0)
	{
		sprintf(bericht, "%lu anodes used but not allocated", ubna);
		fixederror(bericht);
	}

	return e_none;
}

error_t ResBlockUsed(uint32 bloknr)
{
	error_t error = e_none;

	if (ss.stage <= resbitmap)
	{
		error = bg_ItemUsed(volume.resbitmap, bloknr);
		if (error == e_double_allocation)
		{
			sprintf(bericht, "Reserved block %lu is double allocated", bloknr);
			adderror(bericht);
		}
	}
	return error;
}

static error_t MainBlockUsed(uint32 bloknr)
{
	error_t error = e_none;

	if (ss.stage <= mainbitmap)
	{
		error = bg_ItemUsed(volume.mainbitmap, bloknr);
		if (error == e_double_allocation)
		{
			sprintf(bericht, "Block %lu is double allocated", bloknr);
			addfileerror(bericht);
		}
	}
	return error;
}

/* The same for 32 blocks at once. Only when they are a whole long of the bitmap and nobody has
 * one of them, else nothing is done
 */
static bool Main32Used(uint32 bloknr)
{
	bitmap_t *bm = volume.mainbitmap;

	if (ss.stage > mainbitmap || !bm)
		return false;

	/* a block in front of the volume gives a number far behind it */
	bloknr -= bm->start;
	if (bloknr % 32 || bloknr / 32 + 1 >= bm->lwsize || bm->map[bloknr / 32] != 0xffffffff)
		return false;

	bm->map[bloknr / 32] = 0;
	return true;
}

static error_t AnodeUsed(uint32 nr)
{
	error_t error = e_none;

	if (ss.stage <= anodebitmap)
	{
		error = bg_ItemUsed(volume.anodebitmap, (nr >> 16) * ANODES_PER_BLOCK + (uint16)nr);
		if (error == e_double_allocation)
		{
			sprintf(bericht, "Anode %lx is double allocated", nr);
			addfileerror(bericht);
		}
	}
	return error;
}

static BOOL IsAnodeUsed(uint32 nr)
{
	if (!nr) return FALSE;
	nr = (nr >> 16) * ANODES_PER_BLOCK + (uint16)nr;
	return bg_IsItemUsed(volume.anodebitmap, nr);
}

/* private functions
 */

/* initialise a bitmap for generation. The range is start to stop with
 * stepsize step
 */
static bitmap_t *bg_InitBitmap(uint32 start, uint32 stop, uint32 step)
{
	bitmap_t *mybitmap = pfscalloc(1, sizeof(bitmap_t));

	mybitmap->start = start;
	mybitmap->stop = stop;
	mybitmap->step = step;
	mybitmap->lwsize = (((stop-start+step)/step)+31)/32;
	mybitmap->map = pfsmalloc(4 * mybitmap->lwsize);
	memset(mybitmap->map, 0xff, mybitmap->lwsize*4);
	mybitmap->valid = true;
	return mybitmap;
}

static void bg_KillBitmap(bitmap_t **bm)
{
	if (*bm)
	{
		if ((*bm)->map)
			pfsfree((*bm)->map);
		pfsfree(*bm);
	}

	*bm = NULL;
}

static error_t bg_ItemUsed(bitmap_t *bm, uint32 nr)
{
	uint32 index, bit;

	if (!bm)
		return e_none;

	if (nr < bm->start || nr > bm->stop)
		return e_outside_bitmap_error;

	nr -= bm->start;
	nr /= bm->step;
	index = nr/32;
	bit = nr%32;

	// check & set bit
	if (bm->map[index] & (0x80000000UL >> bit))
	{
		bm->map[index] ^= (0x80000000UL >> bit);
		return e_none;
	}
	else
	{
		return e_double_allocation;
	}
}

static BOOL bg_IsItemUsed(bitmap_t *bm, uint32 nr)
{
	uint32 index, bit;

	if (!bm || nr < bm->start || nr > bm->stop)
		return FALSE;

	nr -= bm->start;
	nr /= bm->step;
	index = nr/32;
	bit = nr%32;

	if (bm->map[index] & (0x80000000UL >> bit))
		return FALSE;
	else
		return TRUE;
}


