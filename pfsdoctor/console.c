
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dos.h>
#include <dos/filehandler.h>

#include "pfs3.h"
#include "doctor.h"
#include "../versionhistory.doc"

const char version[] = "$VER: pfsdoctor " REVISION " (" REVDATE ")";

enum mode mode = repair;	/* check, info, repair or unformat */

struct stats stats;

struct
{
	char name[200];
} targetdevice;
static BOOL verbose = FALSE;
BOOL noninteractive = FALSE;
FILE *logfh = NULL;
static BOOL directscsi = FALSE;
static BOOL inhibited = FALSE;
static BOOL progressmark;
/* the device reads into it: MAXRESBLOCKSIZE bytes that its Mask allows */
UBYTE *detectbuf;
/* all memory of pfsmalloc and pfscalloc */
static struct MinList memlist = { (struct MinNode *)&memlist.mlh_Tail, NULL, (struct MinNode *)&memlist.mlh_Head };

static const char *accessmodes[] = { "", "Standard", "Direct SCSI", "TD64", "NSD" };

void dummyMsg(char *message)
{
}

static void clearProgress(void)
{
	if (progressmark) {
		printf("\n");
		progressmark = 0;
	}
}

void guiMsg(const char *format, ...)
{
	clearProgress();
	va_list parms;
	va_start (parms, format);
	vprintf (format, parms);
	va_end (parms);
}

void guiUpdateStats(void)
{
}

void guiStatus(int level, char *message, long maxval)
{
	clearProgress();
	if (!message)
		return;
	printf("%s %ld...\n", message, maxval);
}

void guiProgress(int level, long progress)
{
	static uint32 blocks;

	/* a search calls this for each block it reads */
	if (level && ++blocks % 1024)
		return;
	printf(".");
	fflush(stdout);
	progressmark = 1;
}

/* The first key of a line typed in a console, 0 at the end of the input or
 * after Ctrl-C. Ctrl-C does not end a read there, so the console is raw and
 * read only when there is a key. */
static int ReadConsoleKey(BPTR in)
{
	int len = 0;
	UBYTE c, key = 0;

	SetMode(in, 1);
	for (;;)
	{
		if (WaitForChar(in, 200000))
		{
			if (Read(in, &c, 1) != 1 || c == 0x1c)
			{
				key = 0;
				break;
			}
			if (c == 3)
				aborting = 1;
			else if (c == '\r' || c == '\n')
			{
				if (!len)
					key = '\n';
				break;
			}
			else if (c == 8)
			{
				if (len)
				{
					len--;
					printf("\b \b");
				}
			}
			else if (c >= ' ' && c < 0x7f)
			{
				if (!len++)
					key = c;
				putchar(c);
			}
			fflush(stdout);
		}
		__chkabort();
		if (aborting)
		{
			key = 0;
			break;
		}
	}
	SetMode(in, 0);
	printf("\n");
	return key;
}

/* The first key of a line of the input, 0 at its end or after Ctrl-C */
static int ReadKey(void)
{
	BPTR in = Input();
	int key, c;

	fflush(stdout);
	if (IsInteractive(in))
		return ReadConsoleKey(in);
	key = c = getchar();
	while (c != '\n' && c != EOF)
		c = getchar();
	return key == EOF || aborting ? 0 : key;
}

int guiAskUser(char *message, char *okstr, char *cancelstr)
{
	clearProgress();
	int ch;
	for (;;) {
		printf("%s\n", message);
		if (cancelstr) {
			printf("1=<%s> 0=<%s>\n", okstr, cancelstr);
			if (noninteractive)
				return 1;
			/* the end of the input or Ctrl-C cancels */
			if (!(ch = ReadKey()))
				return 0;
			if (ch == '1')
				return 1;
			if (ch == '0')
				return 0;
		} else {
			printf("Press RETURN to continue\n");
			if (noninteractive)
				return 1;
			ReadKey();
			return 1;
		}
	}
}

/* the way to the disk that reaches the end of the volume; buffer: MAXRESBLOCKSIZE bytes */
BOOL SetAccessmode(UBYTE *buffer)
{
	if (!DetectAccessmode(buffer, directscsi)) {
		printf("PFSDoctor failed to access this disk\n"
				"above the 4G boundary after attempting\n"
				"TD64, NSD and Direct SCSI\n");
		return FALSE;
	}
	printf("Autodetected disk access mode: %s\n", accessmodes[volume.accessmode]);

	volume.td64mode = volume.accessmode == ACCESS_TD64;
	volume.nsdmode = volume.accessmode == ACCESS_NSD;
	volume.getrawblocks = volume.accessmode == ACCESS_DS ? dev_GetBlocksDS : dev_GetBlocks;
	volume.writerawblocks = volume.accessmode == ACCESS_DS ? dev_WriteBlocksDS : dev_WriteBlocks;
	if (mode == check || mode == info)
		volume.writerawblocks = dev_WriteBlocksDummy;
	return TRUE;
}

/* the limits of the partition, which OpenVolume found valid, in blocks of
 * 1 << blocklogshift sectors
 */
void SetBlocksize(int blocklogshift)
{
	ULONG cylsectors = volume.dosenvec->de_Surfaces * volume.dosenvec->de_BlocksPerTrack, b;
	int i;

	/* saturate instead of wrapping at 2^32 sectors (2TB with 512 byte
	 * sectors): a wrapped partition end turns every derived value
	 * (lastblock, partition size, the access mode test read) into
	 * garbage. Losing the last partial block is the safe direction.
	 */
	if ((volume.dosenvec->de_HighCyl + 1) > 0xFFFFFFFFUL / cylsectors)
		volume.lastblock = 0xFFFFFFFFUL;
	else
		volume.lastblock = (volume.dosenvec->de_HighCyl + 1) * cylsectors;

	volume.firstblock = volume.dosenvec->de_LowCyl * cylsectors;
	/* not cut at 2^32: the handler has this size in the rootblock and compares it */
	b = volume.dosenvec->de_HighCyl - volume.dosenvec->de_LowCyl;
	volume.fulldisksizenative = b < 0xFFFFFFFFUL / cylsectors ? (b + 1) * cylsectors : 0xFFFFFFFFUL;
	volume.blocklogshift = blocklogshift;

	volume.firstblock += (1 << volume.blocklogshift) - 1;
	volume.firstblock &= ~((1 << volume.blocklogshift) - 1);
	volume.lastblock -= 1 << volume.blocklogshift;
	volume.lastblock &= ~((1 << volume.blocklogshift) - 1);

	b = volume.blocksize = (volume.dosenvec->de_SizeBlock << 2) << volume.blocklogshift;
	for (i=-1; b; i++)
		b >>= 1;
	volume.blockshift = i;
	volume.rescluster = 0;

	volume.disksizenative = volume.lastblock - volume.firstblock;
	volume.firstblocknative = volume.firstblock;
	volume.lastblocknative = volume.lastblock + (1 << volume.blocklogshift) - 1;

	volume.firstblock >>= volume.blocklogshift;
	volume.lastblock >>= volume.blocklogshift;

	/* usable blocks, derived from the aligned limits. Deriving it from
	 * the raw partition size counts one block too many whenever the
	 * partition start is not a multiple of the logical block size (with
	 * 255x63 geometry and 4K blocks, 7 out of 8 LowCyl values): that
	 * phantom block past lastblock can never be read or written.
	 */
	volume.disksize = volume.lastblock - volume.firstblock + 1;

	volume.lastreserved = volume.disksize - 256;	/* temp value, calculated later */
}

#define OV_Flags LDF_DEVICES|LDF_VOLUMES
static BOOL OpenVolume(void)
{
	static struct DosEnvec env;
	struct DosList *dl, *start, *vol;
	ULONG cylsectors, b;
	BOOL t;
	int i;

	/* DH0: is the device also when a volume on another one has that name */
	start = LockDosList (OV_Flags|LDF_READ);
	if (!(dl = FindDosEntry(start, targetdevice.name, LDF_DEVICES)))
		dl = FindDosEntry(start, targetdevice.name, LDF_VOLUMES);

	/* a volume that is in no drive has no task, and neither has a device that nobody used yet */
	if (dl && dl->dol_Type == DLT_VOLUME && dl->dol_Task)
	{
		struct DosList *dl2;
		struct DosInfo *di;
		
		di = (struct DosInfo *)BADDR(((struct RootNode *)DOSBase->dl_Root)->rn_Info);
		for (dl2 = (struct DosList *)BADDR(di->di_DevInfo);
			 dl2;
			 dl2 = (struct DosList *)BADDR(dl2->dol_Next))
		{
			if (dl2->dol_Type == DLT_DEVICE && dl->dol_Task == dl2->dol_Task)
			{
				unsigned char *dname;

				dl = dl2;
				dname = (char *)BADDR(dl->dol_Name);
				strncpy(targetdevice.name, dname+1, *dname);
				targetdevice.name[*dname] = 0;
				break;
			}
		}
	}

	if (!dl || dl->dol_Type == DLT_VOLUME)
	{
		UnLockDosList(OV_Flags|LDF_READ);
		guiMsg("DEVICE %s not found\nEXITING ...\n\n", targetdevice.name);
		return FALSE;
	}

	/* DOS can take the name for a volume on another device: Inhibit would stop the handler
	 * of that one, and the one of this device goes on writing
	 */
	if ((vol = FindDosEntry(start, targetdevice.name, LDF_VOLUMES)) && vol->dol_Task == dl->dol_Task)
		vol = NULL;

	UnLockDosList(OV_Flags|LDF_READ);

	if (vol)
	{
		guiMsg("Another volume has the name %s. Rename it, then try again.\nEXITING ...\n\n", targetdevice.name);
		return FALSE;
	}

	/* inhibit device */
	strcat(targetdevice.name, ":");
	if (!(inhibited = Inhibit(targetdevice.name, DOSTRUE)))
	{
		guiMsg("Device could not be inhibited.\nEXITING ...\n\n");
		return FALSE;
	}

	/* init volume structure */
	memset(&volume, 0, sizeof(volume));
	volume.fssm = (struct FileSysStartupMsg *)BADDR(dl->dol_misc.dol_handler.dol_Startup);
	PartitionEnv(volume.fssm, &env);
	volume.dosenvec = &env;
	strcpy(volume.devicename, targetdevice.name);
	cylsectors = volume.dosenvec->de_Surfaces * volume.dosenvec->de_BlocksPerTrack;

	/* refused as the handler refuses it: a start past 2^32 sectors or
	 * limits without a size would wrap onto another partition */
	if (!cylsectors || volume.dosenvec->de_LowCyl > 0xFFFFFFFFUL / cylsectors ||
		volume.dosenvec->de_LowCyl > volume.dosenvec->de_HighCyl ||
		volume.dosenvec->de_HighCyl == 0xFFFFFFFFUL)
	{
		guiMsg("Partition %s cannot be used (it starts past sector 2^32 or has no valid size)\nEXITING ...\n\n", targetdevice.name);
		return FALSE;
	}

	/* as the handler: blocks have at most 4096 bytes, also when the RDB says more */
	b = volume.dosenvec->de_SectorPerBlock;
	for (i = 0; b > 1 && volume.dosenvec->de_SizeBlock << 2 << i < 4096; i++)
		b >>= 1;
	SetBlocksize(i);

	volume.status = guiStatus;
	volume.showmsg = guiMsg;
	volume.askuser = guiAskUser;
	volume.progress = guiProgress;
	volume.updatestats = guiUpdateStats;
	volume.getblock = vol_GetBlock;
	volume.writeblock = vol_WriteBlock;
	BCPLtoCString(volume.execdevice, (UBYTE *)BADDR(volume.fssm->fssm_Device));
	volume.execunit = volume.fssm->fssm_Unit;

	BOOL unaligned = (volume.dosenvec->de_LowCyl * cylsectors) & ((1 << volume.blocklogshift) - 1);

	if (verbose || unaligned) {
		UBYTE name[FNSIZE];
		BCPLtoCString(name, (UBYTE *)BADDR(volume.fssm->fssm_Device));
		volume.showmsg("Device: %s:%lu\n", name, volume.fssm->fssm_Unit);
		volume.showmsg("Firstblock: %lu (%lu), %lu\n", volume.firstblocknative, volume.dosenvec->de_LowCyl * cylsectors, volume.firstblock);
		volume.showmsg("Lastblock : %lu (%lu), %lu\n", volume.lastblocknative,
			volume.dosenvec->de_LowCyl * cylsectors + volume.fulldisksizenative - 1, volume.lastblock);
		volume.showmsg("Blocksize : %lu\n", volume.blocksize);
		volume.showmsg("Partitionsize : %lu (%lu)\n", volume.disksize, volume.disksizenative);
		if (volume.fulldisksizenative != (volume.disksize << volume.blocklogshift)) {
			volume.showmsg("WARNING: Partition total number of blocks is not block size aligned (%lu != %lu).\n",
				volume.disksize, (volume.fulldisksizenative >> volume.blocklogshift));
		}
		if (unaligned) {
			volume.showmsg("WARNING: Partition start is not logical block size aligned.\n");
		}
	}

	/* open device */
	if (!OpenDiskDevice(volume.fssm, &volume.port, &volume.request, &t))
	{
		guiMsg("Device could not be opened.\nEXITING ...\n\n");
		return FALSE;
	}

	if (InitCache(CACHELINESIZE(volume.blocksize), 32, volume.blocksize))
	{
		guiMsg("DOCTOR ERROR: out of memory\n");
		return FALSE;
	}

	detectbuf = AllocBufMem(MAXRESBLOCKSIZE);
	if (!detectbuf) {
		printf("Could not allocated %ld byte buffer.\n", volume.blocksize);
		return FALSE;
	}
	return SetAccessmode(detectbuf);
}

static void CloseVolume(void)
{
	struct Node *node;

	FreeCache();
	FreeBufMem(detectbuf);
	/* what a scan that ran out of memory left */
	while ((node = RemHead((struct List *)&memlist)))
		FreeVec(node);

	if (inhibited)
		Inhibit(targetdevice.name, FALSE);

	if (volume.request)
	{
		CloseDevice((struct IORequest *)volume.request);
		DeleteIORequest(volume.request);
	}

	if (volume.port)
		DeleteMsgPort(volume.port);

	volume.request = NULL;
	volume.port = NULL;
}

#define TEMPLATE "DEVICE/A,INFO/S,CHECK/S,REPAIR/S,SEARCH/S,UNFORMAT/S,VERBOSE/S,NONINTERACTIVE/S,LOGFILE/K,DIRECTSCSI/S"

#define ARGS_DEVICE 0
#define ARGS_INFO 1
#define ARGS_CHECK 2
#define ARGS_REPAIR 3
#define ARGS_SEARCH 4
#define ARGS_UNFORMAT 5
#define ARGS_VERBOSE 6
#define ARGS_NONINTER 7
#define ARGS_LOGFILE 8
#define ARGS_DIRECTSCSI 9
#define ARGS_SIZE 10


#if 0

static const ULONG schijf[][2] =
{ 
	{20480,20},
	{51200,30},
	{512000,40},
	{1048567,50},
	{10000000,70},
	{0xffffffff,80}
};

#define MAXNUMRESERVED (4096 + 255*1024*8)

static ULONG CalcNumReserved (ULONG total, ULONG resblocksize, ULONG sectorsize)
{
  ULONG temp, taken, i;

  	// temp is the number of reserved blocks if the whole disk is
  	// taken. taken is the actual number of reserved blocks we take.
	temp = total;
	temp /= (resblocksize/512);
	temp *= (sectorsize/512);
	taken = 0;

	for (i=0; temp > schijf[i][0]; i++)
	{
		taken += schijf[i][0]/schijf[i][1];
		temp -= schijf[i][0];
	}
	taken += temp/schijf[i][1];
	taken += 10;
	taken = min(MAXNUMRESERVED, taken);
	taken = (taken + 31) & ~0x1f;		/* multiple of 32 */

	return taken;
}
#endif

/* Prints the last line of the output and gives the return code for it. The
 * last pass of a repair tells what is left: it fixed nothing, unless the
 * passes ran out.
 */
static LONG Verdict(BOOL opened, error_t error)
{
	BOOL left = stats.passerrors || stats.passfixed;

	if (!opened || error == e_out_of_memory || (aborting && !left))
		return RETURN_FAIL;
	if (left || error)
	{
		guiMsg("Errors are left, see above\n");
		return RETURN_WARN;
	}
	if (mode != info)
		guiMsg(stats.numerrors ? "All errors repaired\n" : "No errors found\n");
	return RETURN_OK;
}

int main(int argc, char *argv[])
{
	struct RDArgs *rdarg;
	LONG args[ARGS_SIZE] =  { 0 };
	int cnt = 0;
	uint32 opties;
	error_t error = e_none;
	BOOL opened;

#if 0
	ULONG taken = 32;
	for (uint32 i = 2048; i ; i <<= 1) {
		ULONG taken2 = CalcNumReserved(i, 1024, 512);
		UWORD m;
		if (i >= 512 * 2048) {
			m = 10;
		} else {
			m = 14;
		}
		taken += taken * m / 16;
		ULONG outtaken = min(MAXNUMRESERVED, taken - 1);
		outtaken = (outtaken + 31) & ~0x1f;		/* multiple of 32 */
		if (i >= 1024 * 2048) {
			printf("%luG: %lu %lu\n", i / (1024 * 2048), outtaken, taken2);		
		} else {
			printf("%luM: %lu %lu\n", i / 2048, outtaken, taken2);
		}
	}
	return 0;
#endif

	if (DOSBase->dl_lib.lib_Version < 37)
		return RETURN_FAIL;
	if (!(rdarg = ReadArgs (TEMPLATE, args, NULL)))
	{
		PrintFault (ERROR_REQUIRED_ARG_MISSING, "pfsdoctor");
		return RETURN_FAIL;
	}

	strncpy(targetdevice.name, (char*)args[ARGS_DEVICE], sizeof(targetdevice.name) - 2);
	if (targetdevice.name[0] && targetdevice.name[strlen(targetdevice.name) - 1] == ':') {
		targetdevice.name[strlen(targetdevice.name) - 1] = 0;
	}

	if (args[ARGS_VERBOSE])
		verbose = TRUE;

	if (args[ARGS_NONINTER])
		noninteractive = TRUE;

	if (args[ARGS_CHECK]) {
		mode = check;
		cnt++;
	}
	if (args[ARGS_REPAIR]) {
		mode = repair;
		cnt++;
	}
	if (args[ARGS_SEARCH]) {
		mode = check;	/* no search of its own */
		cnt++;
	}
	if (args[ARGS_UNFORMAT]) {
		mode = unformat;
		cnt++;
	}
	if (args[ARGS_INFO]) {
		mode = info;
		cnt++;
	}
	
	if (args[ARGS_DIRECTSCSI]) {
		directscsi = TRUE;
	}
	
	if (cnt == 0) {
		printf("INFO, CHECK, REPAIR, SEARCH or UNFORMAT required.\n");
		FreeArgs(rdarg);
		return RETURN_FAIL;
	}
	if (cnt > 1) {
		printf("Only one command (INFO, CHECK, REPAIR, SEARCH, UNFORMAT) parameter allowed.\n");
		FreeArgs(rdarg);
		return RETURN_FAIL;
	}
	
	if (args[ARGS_LOGFILE]) {
		logfh = fopen((char*)args[ARGS_LOGFILE], "w");
		if (!logfh) {
			printf("Could not open log file '%s'\n", (char*)args[ARGS_LOGFILE]);
			FreeArgs(rdarg);
			return RETURN_FAIL;
		}
	}

	if (mode == repair)
		opties = SSF_FIX|SSF_ANALYSE|SSF_GEN_BMMASK;
	else if (mode == unformat)
		opties = SSF_UNFORMAT|SSF_FIX|SSF_ANALYSE|SSF_GEN_BMMASK;
	else if (mode == info)
		opties = SSF_INFO;		
	else
		opties = SSF_CHECK|SSF_ANALYSE|SSF_GEN_BMMASK;
		
	if (verbose)
		opties |= SSF_VERBOSE;

	if ((opened = OpenVolume()))
		error = StandardScan(opties);
	CloseVolume();

	if (logfh)
		fclose(logfh);

	FreeArgs(rdarg);
	return Verdict(opened, error);
}

void pfsfree(void *p)
{
	struct MinNode *node = p;

	if (!node--)
		return;
	MinRemove(node);
	FreeVec(node);
}

static void *NeedMem(ULONG size, ULONG flags)
{
	struct MinNode *node;

	if (!(node = AllocVec(sizeof(*node) + size, flags)))
	{
		volume.showmsg("DOCTOR ERROR: out of memory\n");
		longjmp(giveup, e_out_of_memory);
	}
	MinAddHead(&memlist, node);
	return node + 1;
}

void *pfsmalloc(size_t a)
{
	return NeedMem(a, 0);
}

void *pfscalloc(size_t a, size_t b)
{
	return NeedMem(a * b, MEMF_CLEAR);
}