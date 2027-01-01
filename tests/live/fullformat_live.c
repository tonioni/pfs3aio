/* LIVE @src pfsdoctor/device.c @func PartitionEnv @src tools/fullformat.c @func Fill @func TDCommand @func SetupPartition @func OpenPartition @func ClosePartition @func FullFormat
 *
 * The full format of pfsformat writes every sector of the partition once and none of
 * another one, also when the cylinders are no multiple of a transfer and when the table
 * of the partition is a short one. It is refused before the device is opened when the
 * end is not known (HighCyl ~0, what a geometry without cylinders leaves) or lies past
 * sector 2^32. It takes the way to the disk that was found, and none is no format. It ends
 * at an error; with VERIFY also at a sector that has other contents, if the user wants
 * that. trackdisk.device is told to store every transfer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "live.h"

typedef char *STRPTR;
#define BADDR(p) (p)
#define CopyMem(from, to, n) memcpy(to, from, n)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define MEMF_PUBLIC 1
#define DE_DOSTYPE 16
#define CHUNK 128		/* fullformat.c */
#define CMD_UPDATE 4
#define CMD_CLEAR 5
#define TD_MOTOR 9
enum { ACCESS_UNDETECTED, ACCESS_STD, ACCESS_DS, ACCESS_TD64, ACCESS_NSD };
enum { e_none, e_error };

struct DosEnvec {
	ULONG de_TableSize, de_SizeBlock, de_SecOrg, de_Surfaces, de_SectorPerBlock, de_BlocksPerTrack, de_Reserved, de_PreAlloc, de_Interleave,
		de_LowCyl, de_HighCyl, de_NumBuffers, de_BufMemType, de_MaxTransfer, de_Mask, de_BootPri, de_DosType;
};
struct FileSysStartupMsg { void *fssm_Environ; };
struct DosList { struct { struct { void *dol_Startup; } dol_handler; } dol_misc; };
struct IORequest { int unused; };
struct IOExtTD { struct { UWORD io_Command; ULONG io_Length; } iotd_Req; };
static struct {
	struct FileSysStartupMsg *fssm;
	struct DosEnvec *dosenvec;
	void (*showmsg)(const char *, ...);
	ULONG blocksize, firstblock, firstblocknative, lastblock, lastblocknative;
	int blockshift, blocklogshift, accessmode;
	BOOL td64mode, nsdmode;
	struct IOExtTD *request;
	void *port;
	int (*getrawblocks)(UBYTE *, ULONG, ULONG), (*writerawblocks)(UBYTE *, ULONG, ULONG);
} volume;
static struct DosEnvec env;
static BOOL trackdisk, opened;

#define SECTORS 2000
#define NONE 0xffffffffUL
static ULONG disk[SECTORS][128];
static int written[SECTORS], outside, transfers, stored, ds, opens, closes, buffers;
static ULONG badwrite, badread;		/* sector whose write fails, that reads something else */
static int way;						/* what DetectAccessmode finds */
static BOOL istrackdisk;
static int answer;

static int put(UBYTE *data, ULONG n, ULONG nr)
{
	if (++transfers > 100)		/* it goes on for ever */
		return e_error;
	for (; n--; nr++, data += 512)
	{
		if (nr == badwrite)
			return e_error;
		if (nr >= SECTORS)
			outside++;
		else
		{
			written[nr]++;
			memcpy(disk[nr], data, 512);
		}
	}
	return e_none;
}
static int get(UBYTE *data, ULONG n, ULONG nr)
{
	memcpy(data, disk[nr], n * 512);
	if (badread >= nr && badread < nr + n)
		data[(badread - nr) * 512 + 511] ^= 1;
	return e_none;
}
static int dev_WriteBlocks(UBYTE *d, ULONG n, ULONG nr) { ds = 0; return put(d, n, nr); }
static int dev_WriteBlocksDS(UBYTE *d, ULONG n, ULONG nr) { ds = 1; return put(d, n, nr); }
static int dev_GetBlocks(UBYTE *d, ULONG n, ULONG nr) { return get(d, n, nr); }
static int dev_GetBlocksDS(UBYTE *d, ULONG n, ULONG nr) { return get(d, n, nr); }
static BOOL DetectAccessmode(UBYTE *buffer, BOOL first) { (void)buffer; (void)first; volume.accessmode = way; return way != 0; }
static struct IOExtTD io;
static BOOL OpenDiskDevice(struct FileSysStartupMsg *f, void **port, struct IOExtTD **request, BOOL *td)
{
	(void)f; *port = &io; *request = &io; *td = istrackdisk; opens++;
	return TRUE;
}
static void CloseDevice(struct IORequest *r) { (void)r; closes++; }
static void DeleteIORequest(struct IORequest *r) { (void)r; }
static void DeleteMsgPort(void *p) { (void)p; }
static int DoIO(struct IORequest *r) { (void)r; if (io.iotd_Req.io_Command == CMD_UPDATE) stored = transfers; return 0; }
static void *AllocBufMem(ULONG n) { buffers++; return malloc(n); }
static void FreeBufMem(void *p) { buffers--; free(p); }
static BOOL Break(void) { return FALSE; }
static void ShowMsg(const char *f, ...) { (void)f; }
static void PutStr(const char *t) { (void)t; }
static void Printf(const char *f, ...) { (void)f; }
static int Output(void) { return 0; }
static int Input(void) { return 0; }
static void Flush(int f) { (void)f; }
static LONG FGetC(int f) { (void)f; return answer; }

#include "gen/PartitionEnv.c"
#include "gen/Fill.c"
#include "gen/TDCommand.c"
#include "gen/SetupPartition.c"
#include "gen/OpenPartition.c"
#include "gen/ClosePartition.c"
#include "gen/FullFormat.c"

static struct DosEnvec table;
static struct FileSysStartupMsg fssm = { &table };
static struct DosList dl = { { { &fssm } } };

/* a table of [size] entries, cylinders of 200 sectors */
static void partition(ULONG size, ULONG lo, ULONG hi)
{
	memset(&table, 0xa5, sizeof(table));	/* what is behind a short one */
	table = (struct DosEnvec) { size, 128, 0, 2, 1, 100, 2, 0, 0, lo, hi, table.de_NumBuffers, table.de_BufMemType, table.de_MaxTransfer, table.de_Mask, 0, table.de_DosType };
	if (size == DE_DOSTYPE)
	{
		table.de_BufMemType = 1; table.de_MaxTransfer = 0x20000; table.de_Mask = 0xfffffffe;
	}
}

/* sectors of cylinder 3 to 6 that were not written once, and any other that was */
static int format(BOOL verify, BOOL *ok)
{
	int i, wrong;

	memset(written, 0, sizeof(written));
	outside = transfers = stored = opens = closes = 0;
	*ok = FullFormat(&dl, verify);
	for (wrong = outside, i = 0; i < SECTORS; i++)
		wrong += written[i] != (i >= 600 && i < 1400);
	CHECK(opens == closes && !buffers, "%d times opened, %d closed, %d buffers left", opens, closes, buffers);
	return wrong;
}

int main(void)
{
	const ULONG maxcyl = 0xFFFFFFFFUL / 200;
	BOOL ok;
	int n;

	badwrite = badread = NONE;
	way = ACCESS_STD;
	partition(DE_DOSTYPE, 3, 6);
	n = format(FALSE, &ok);
	CHECK(ok && !n && !strcmp((char *)disk[1399], "Disk formatted with PFS3 format") && disk[1399][127] == 800 * 120 - 1, "sectors 600 to 1399: %d wrong", n);
	partition(10, 3, 6);
	n = format(TRUE, &ok);
	CHECK(ok && !n && volume.dosenvec->de_MaxTransfer == 0x20000, "a table that ends at HighCyl: %d wrong", n);

	partition(DE_DOSTYPE, 3, NONE);
	format(FALSE, &ok);
	CHECK(!ok && !opens && !transfers, "HighCyl ~0: refused (%d transfers)", transfers);
	partition(DE_DOSTYPE, 3, maxcyl);
	CHECK(!SetupPartition(&dl), "the end past sector 2^32: refused");
	partition(DE_DOSTYPE, 3, maxcyl - 1);
	CHECK(SetupPartition(&dl) && volume.firstblock == 600 && volume.lastblock == maxcyl * 200 - 1, "the last cylinder before it: taken");

	partition(DE_DOSTYPE, 3, 6);
	for (way = ACCESS_UNDETECTED; way <= ACCESS_NSD; way++)
	{
		n = format(FALSE, &ok);
		if (way == ACCESS_UNDETECTED)
			CHECK(!ok && !transfers, "no way to the disk: nothing is written (%d transfers)", transfers);
		else
			CHECK(ok && !n && ds == (way == ACCESS_DS) && volume.td64mode == (way == ACCESS_TD64) && volume.nsdmode == (way == ACCESS_NSD), "way %d: its functions and flags", way);
	}
	way = ACCESS_STD;

	badwrite = 900;
	format(FALSE, &ok);
	CHECK(!ok && !written[901] && !written[1000], "a write error ends it");
	badwrite = NONE;
	badread = 900;
	answer = 'b';
	format(TRUE, &ok);
	CHECK(!ok && written[900] && !written[1000], "VERIFY: other contents, break");
	answer = 'c';
	n = format(TRUE, &ok);
	CHECK(ok && !n, "VERIFY: other contents, continue");
	badread = NONE;

	istrackdisk = TRUE;
	n = format(FALSE, &ok);
	CHECK(ok && !n && transfers == 8 && stored == 8, "trackdisk.device: %d of %d transfers stored", stored, transfers);

	if (fails)
		printf("fullformat_live: %d FAILED\n", fails);
	return fails != 0;
}
