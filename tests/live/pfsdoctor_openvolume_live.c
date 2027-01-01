/* LIVE @src pfsdoctor/console.c @func OpenVolume @func SetBlocksize @func SetAccessmode
 *
 * pfsdoctor and pfstrim take a partition as the handler does: one that starts
 * past sector 2^32, starts after its end, has HighCyl ~0 or no cylinder size
 * is refused with a line before the device is opened, so its limits cannot
 * wrap onto another partition. Any other gets its limits, and one that ends
 * past 2^32 loses the part beyond it, but not its size: the handler compares that with
 * the rootblock, and would not mount a volume with the cut one. Its blocks have at most
 * 4096 bytes: the block size in the RDB can be 32768, more than a buffer.
 *
 * A name is that of a device first, and that of a volume when no device has it: a
 * volume can have the name of another partition. The device of a volume is the one
 * with its task; a volume that is in no drive has none, and none is taken for it.
 * DOS can take such a name for the volume, and Inhibit goes by the name: a device
 * whose handler would not be the one that stops is refused.
 *
 * SetAccessmode takes the functions and flags of the way to the disk that was
 * found, nothing stays of the way before, and a check gets no write function. The
 * buffer the device reads into is one that the Mask of the partition allows.
 */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "live.h"

typedef void *BPTR;
#define BADDR(x) ((void *)(x))
#define LDF_READ 1
#define LDF_DEVICES 4
#define LDF_VOLUMES 8
#define OV_Flags LDF_DEVICES|LDF_VOLUMES	/* console.c */
#define DLT_DEVICE 0
#define DLT_VOLUME 2
#define FNSIZE 108
#define MAXRESBLOCKSIZE 16384
#define MEMF_PUBLIC 1
#define CACHELINESIZE(b) (b)
enum mode { check, info, build, repair };
enum { ACCESS_UNDETECTED, ACCESS_STD, ACCESS_DS, ACCESS_TD64, ACCESS_NSD };

struct DosEnvec { ULONG de_SizeBlock, de_Surfaces, de_SectorPerBlock, de_BlocksPerTrack, de_LowCyl, de_HighCyl; };
struct FileSysStartupMsg { ULONG fssm_Unit; BPTR fssm_Device, fssm_Environ; };
struct DosList { BPTR dol_Next; LONG dol_Type; void *dol_Task; BPTR dol_Name; struct { struct { BPTR dol_Startup; } dol_handler; } dol_misc; };
struct DosInfo { BPTR di_DevInfo; };
struct RootNode { BPTR rn_Info; };
static struct RootNode rootnode;
static struct { void *dl_Root; } dosbase = { &rootnode }, *DOSBase = &dosbase;

static struct {
	struct FileSysStartupMsg *fssm;
	struct DosEnvec *dosenvec;
	char devicename[200], execdevice[64];
	ULONG firstblock, lastblock, fulldisksizenative, blocklogshift, blocksize, blockshift, rescluster,
		disksizenative, firstblocknative, lastblocknative, disksize, lastreserved, execunit;
	void (*showmsg)(const char *, ...);
	void *status, *askuser, *progress, *updatestats, *getblock, *writeblock, *getrawblocks, *writerawblocks;
	void *port, *request;
	int accessmode;
	BOOL td64mode, nsdmode;
} volume;
static struct { char name[200]; } targetdevice;
static BOOL inhibited, verbose, directscsi;
static enum mode mode;
static const char *accessmodes[] = { "", "", "", "", "" };

static char out[256];
static int opened;
static void guiMsg(const char *f, ...) { va_list ap; va_start(ap, f); vsnprintf(out, sizeof out, f, ap); va_end(ap); }
static void guiStatus(void) { }
static void guiAskUser(void) { }
static void guiProgress(void) { }
static void guiUpdateStats(void) { }
static void vol_GetBlock(void) { }
static void vol_WriteBlock(void) { }
static void dev_GetBlocks(void) { }
static void dev_WriteBlocks(void) { }
static void dev_GetBlocksDS(void) { }
static void dev_WriteBlocksDS(void) { }
static void dev_WriteBlocksDummy(void) { }

static struct DosEnvec env;
static struct FileSysStartupMsg fssm = { 0, "dev", &env };
static char taska, taskb;		/* of the handlers of DH0: and DH1:, nobody has used DH5: yet */
static struct DosList dh1 = { 0, DLT_DEVICE, &taskb, "\3DH1", { { &fssm } } }, dh0 = { &dh1, DLT_DEVICE, &taska, "\3DH0", { { &fssm } } },
	dh5 = { &dh0, DLT_DEVICE, NULL, "\3DH5", { { &fssm } } }, gone = { &dh5, DLT_VOLUME, NULL, "\4Gone" },
	work = { &gone, DLT_VOLUME, &taskb, "\4Work" }, clone = { &work, DLT_VOLUME, &taska, "\3DH0" };
static struct DosInfo dosinfo = { &clone };
static struct RootNode rootnode = { &dosinfo };
static struct DosList *LockDosList(ULONG f) { return &clone; }
static struct DosList *FindDosEntry(struct DosList *d, char *name, ULONG f)
{
	for (; d; d = d->dol_Next)
		if ((f & (d->dol_Type == DLT_DEVICE ? LDF_DEVICES : LDF_VOLUMES)) && !strcmp((char *)d->dol_Name + 1, name))
			return d;
	return NULL;
}
static void UnLockDosList(ULONG f) { }
static char stopped[200];		/* the name the packet went to */
static LONG Inhibit(char *name, LONG on) { strcpy(stopped, name); return DOSTRUE; }
static void BCPLtoCString(void *dst, void *src) { }
static void PartitionEnv(struct FileSysStartupMsg *f, struct DosEnvec *to) { *to = *(struct DosEnvec *)f->fssm_Environ; }
/* stops OpenVolume right after the limits */
static BOOL opens;
static BOOL OpenDiskDevice(struct FileSysStartupMsg *f, void *port, void *req, BOOL *t) { opened++; return opens; }
static int InitCache(ULONG l, int n, ULONG b) { return 0; }
static void *AllocVec(ULONG size, ULONG type) { return NULL; }
static void FreeVec(void *p) { }
static UBYTE dma[MAXRESBLOCKSIZE], *detectbuf;
static void *seen;
static void *AllocBufMem(ULONG size) { return size <= sizeof(dma) ? dma : NULL; }
static int found;		/* the way DetectAccessmode finds, 0 = none */
static BOOL DetectAccessmode(void *buf, BOOL ds) { seen = buf; volume.accessmode = found; return found != 0; }

#define printf(...) ((void)0)
#include "gen/SetAccessmode.c"
#include "gen/SetBlocksize.c"
#include "gen/OpenVolume.c"
#undef printf

/* OpenVolume on DH0: with cylinders of 'surfaces' x 63 sectors of 512 bytes;
 * TRUE: the limits are taken and the device is opened */
static BOOL tryvol(ULONG surfaces, ULONG lo, ULONG hi)
{
	env = (struct DosEnvec){ .de_SizeBlock = 128, .de_Surfaces = surfaces, .de_SectorPerBlock = 1,
							 .de_BlocksPerTrack = 63, .de_LowCyl = lo, .de_HighCyl = hi };
	strcpy(targetdevice.name, "DH0");
	out[0] = 0; opened = 0; inhibited = FALSE;
	CHECK(!OpenVolume(), "%lu-%lu: the device is not opened, so the volume is not", (unsigned long)lo, (unsigned long)hi);
	CHECK(inhibited, "%lu-%lu: inhibited, CloseVolume ends it", (unsigned long)lo, (unsigned long)hi);
	if (opened)
		CHECK(strcmp(out, "Device could not be opened.\nEXITING ...\n\n") == 0, "%lu-%lu: line %s", (unsigned long)lo, (unsigned long)hi, out);
	else
		CHECK(strcmp(out, "Partition DH0: cannot be used (it starts past sector 2^32 or has no valid size)\nEXITING ...\n\n") == 0,
			  "%lu-%lu: refused with line %s", (unsigned long)lo, (unsigned long)hi, out);
	return opened;
}

/* the partition that OpenVolume takes for this name, "" when it refuses it */
static const char *takes(const char *name)
{
	strcpy(targetdevice.name, name);
	opened = 0; inhibited = FALSE;
	OpenVolume();
	CHECK(!inhibited || !strcmp(stopped, targetdevice.name), "%s is used, but %s is inhibited", targetdevice.name, stopped);
	return opened && inhibited ? targetdevice.name : "";
}

int main(void)
{
	const ULONG maxcyl = 0xFFFFFFFFUL / 1008;	/* the last cylinder that starts below 2^32 */

	CHECK(tryvol(16, 2, 1000) && volume.firstblock == 2016 && volume.lastblock == 1001 * 1008 - 1,
		  "below 2^32: limits %lu-%lu", (unsigned long)volume.firstblock, (unsigned long)volume.lastblock);
	CHECK(tryvol(16, 2, maxcyl + 100) && volume.firstblock == 2016 && volume.lastblock == 0xFFFFFFFEUL,
		  "end past 2^32: cut at it, limits %lu-%lu", (unsigned long)volume.firstblock, (unsigned long)volume.lastblock);
	CHECK(volume.fulldisksizenative == 0xFFFFFFFFUL && tryvol(16, 2, maxcyl + 2) && volume.fulldisksizenative == 0xFFFFFFFFUL && tryvol(16, 2, 1000) && volume.fulldisksizenative == 999 * 1008 &&
		  tryvol(16, maxcyl - 1000, maxcyl + 100) && volume.fulldisksizenative == 1101 * 1008 && volume.disksize == 0xFFFFFFFFUL - (maxcyl - 1000) * 1008,
		  "the size in the rootblock is not cut at 2^32, the usable blocks are: %lu, %lu", (unsigned long)volume.fulldisksizenative, (unsigned long)volume.disksize);
	CHECK(tryvol(16, maxcyl, maxcyl) && volume.firstblock == maxcyl * 1008,
		  "one cylinder starting at the last one below 2^32: taken, first %lu", (unsigned long)volume.firstblock);
	CHECK(!tryvol(16, maxcyl + 1, maxcyl + 100), "start past 2^32: refused");
	CHECK(!tryvol(16, 10, 9), "LowCyl after HighCyl: refused");
	CHECK(!tryvol(16, 2, 0xFFFFFFFFUL), "HighCyl ~0: refused");
	CHECK(!tryvol(0, 2, 1000), "no cylinder size: refused");
	CHECK(volume.dosenvec != &env, "the table of DOS itself is used, which can be a short one");

	for (int i = 0; i < 6; i++) {
		static const struct { ULONG sector, per, block; } size[] = { { 512, 1, 512 }, { 512, 3, 1024 }, { 512, 8, 4096 }, { 512, 16, 4096 }, { 512, 64, 4096 }, { 4096, 8, 4096 } };

		tryvol(16, 2, 1000);
		env.de_SizeBlock = size[i].sector / 4;
		env.de_SectorPerBlock = size[i].per;
		takes("DH0");
		CHECK(opened && volume.blocksize == size[i].block && size[i].sector << volume.blocklogshift == size[i].block && 1 << volume.blockshift == size[i].block,
			  "%u sectors of %u bytes: blocks of %u bytes, %u in the handler", size[i].per, size[i].sector, volume.blocksize, size[i].block);
	}

	CHECK(tryvol(16, 2, 1000) && !strcmp(takes("DH0"), "DH0:"), "DH0 is the device, also with a volume DH0 on it");
	clone.dol_Task = &taskb;
	stopped[0] = 0;
	CHECK(!strcmp(takes("DH0"), "") && !strcmp(out, "Another volume has the name DH0. Rename it, then try again.\nEXITING ...\n\n") && !stopped[0], "a volume DH0 on DH1: refused, %s", out);
	clone.dol_Name = "\3DH5";
	CHECK(!strcmp(takes("DH5"), ""), "a volume DH5 on DH1, and nobody has used DH5 yet: refused");
	clone.dol_Name = "\5Other";
	CHECK(!strcmp(takes("DH5"), "DH5:"), "a device that nobody has used yet");
	CHECK(!strcmp(takes("Work"), "DH1:"), "the device of a volume");
	CHECK(!strcmp(takes("Gone"), "") && !strcmp(out, "DEVICE Gone not found\nEXITING ...\n\n"), "a volume in no drive: refused, %s", out);
	CHECK(!strcmp(takes("None"), ""), "no such name: refused");

	mode = repair;
	for (int i = 0; i < 5; i++) {
		static const int way[] = { ACCESS_TD64, ACCESS_NSD, ACCESS_DS, ACCESS_STD, ACCESS_TD64 };
		BOOL ds = way[i] == ACCESS_DS;

		found = way[i];
		CHECK(SetAccessmode(NULL) && volume.td64mode == (found == ACCESS_TD64) && volume.nsdmode == (found == ACCESS_NSD) &&
			  volume.getrawblocks == (ds ? dev_GetBlocksDS : dev_GetBlocks) && volume.writerawblocks == (ds ? dev_WriteBlocksDS : dev_WriteBlocks),
			  "access mode %d after another one: its functions and flags only", found);
	}
	opens = TRUE;
	strcpy(targetdevice.name, "DH0");
	env.de_Surfaces = 16;
	CHECK(OpenVolume() && seen == dma && detectbuf == dma, "the way to the disk is tried with a buffer that the Mask allows");
	mode = check;
	CHECK(SetAccessmode(NULL) && volume.writerawblocks == dev_WriteBlocksDummy, "a check writes nothing");
	found = 0;
	CHECK(!SetAccessmode(NULL), "no way to the disk: refused");

	if (fails)
		printf("pfsdoctor_openvolume_live: %d FAILED\n", fails);
	return fails != 0;
}
