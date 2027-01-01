/* LIVE @src volume.c @func ErrorMsg @src disk.c @func ErrorRequest @src dd_funcs.c @func dd_WriteProtect
 *
 * ErrorMsg protects the volume at the first error. While that protection
 * lasts, the same message again shows no requester (a scan over damaged blocks
 * would show one per block); another message does, and so does the same one
 * after the protection was lifted or under a softprotect of the user. Every
 * call still counts as a soft error. ErrorRequest, which protects the volume
 * after its own requester, starts the protection without a last message, and
 * does nothing for a read of ReadAhead. Behind "Cancel" it looks what is in the
 * drive (CheckCurrentVolumeBack). "Lock OFF" lifts a protection of
 * an error only with our disk in the drive, as we know it: the changes in the
 * memory would go over another one.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

typedef void *APTR;
typedef const char *CONST_STRPTR;
typedef char *DSTR;
#define ACCESS_DS 2
#define TDERR_NotSpecified 20
static const char AFS_ERROR_READ_ERROR[] = "read error";
static const char AFS_ERROR_WRITE_ERROR[] = "write error";
static const char MSG_A[] = "wrong block id";
static const char MSG_B[] = "anode error";

struct SCSICmd { UWORD scsi_SenseLength; };
#define PFS_ERROR_INCONSISTENT ERROR_DISK_NOT_VALIDATED
struct DosPacket { SIPTR dp_Res2, dp_Arg1, dp_Arg2; };
struct volumedata { ULONG numsofterrors; BOOL metadata_error; };
typedef struct globaldata {
	DSTR mountname;
	BYTE softprotect;
	ULONG protectkey;
	CONST_STRPTR lasterror;
	UBYTE tdmode;
	UBYTE sense[20];
	struct SCSICmd scsicmd;
	struct volumedata *currentvolume;
	struct { BOOL quiet; } dc;
	BOOL newvolumepending, dirty, trackdisk;
	LONG (*ErrorMsg)(CONST_STRPTR, APTR, ULONG, struct globaldata *);
} globaldata;

static int nreq, retries;			/* "Retry" so many times, the disk is back behind the last one */
static char lastreq[256];
static LONG Requester(CONST_STRPTR text, APTR arg, ULONG n, globaldata *g)
{
	nreq++;
	snprintf(lastreq, sizeof lastreq, "%s", text);
	return retries ? retries-- : 0;
}
static BOOL stored;			/* the drive has written what it held */
static void UpdateAndMotorOff(globaldata *g) { stored = TRUE; }
static BOOL elsewhere;			/* it was changed in another machine */
static int looks, early;
static BOOL CheckCurrentVolumeBack(globaldata *g) { looks++; early += !stored; g->newvolumepending = !retries && elsewhere; return !retries; }
#define _NormalErrorMsg Requester
static LONG MountErrorMsg(CONST_STRPTR text, APTR arg, ULONG n, globaldata *g) { return 0; }
static LONG NoErrorMsg(CONST_STRPTR text, APTR arg, ULONG n, globaldata *g) { return 0; }

#include "gen/ErrorMsg.c"
#include "gen/ErrorRequest.c"
static BOOL UpdateDisk(globaldata *g) { g->dirty = FALSE; return TRUE; }
#include "gen/dd_WriteProtect.c"

static int failures;
static void check(int cond, const char *what)
{
	if (!cond) { printf("  FAIL: %s\n", what); failures++; }
}

static char name[] = "\003DH0";
static struct volumedata vol;
static globaldata g;

static void reset(void)
{
	memset(&g, 0, sizeof g);
	g.mountname = name; g.currentvolume = &vol; g.ErrorMsg = Requester;
	vol.numsofterrors = 0; nreq = 0; lastreq[0] = 0;
}

int main(void)
{
	int i;
	LONG rv;

	reset();
	for (i = 0; i < 5; i++)
		rv = ErrorMsg(MSG_A, NULL, &g);
	check(nreq == 1, "the same error five times: one requester");
	check(strcmp(lastreq, "Device DH0:\nwrong block id") == 0, "the requester names the device and the error");
	check(g.softprotect == 1 && g.protectkey == ~0, "the first error protects the volume");
	check(vol.numsofterrors == 5 && rv == 0, "every call counts as a soft error and answers 0");

	ErrorMsg(MSG_B, NULL, &g);
	ErrorMsg(MSG_B, NULL, &g);
	ErrorMsg(MSG_A, NULL, &g);
	check(nreq == 3, "another error shows its requester once, then the first one again");

	reset();
	g.softprotect = 1; g.protectkey = 1234;      /* set by the user */
	for (i = 0; i < 3; i++)
		ErrorMsg(MSG_A, NULL, &g);
	check(nreq == 3 && g.protectkey == 1234, "softprotect of the user: every error shows, the key stays");

	reset();
	ErrorMsg(MSG_A, NULL, &g);
	g.softprotect = 0; g.protectkey = 0;         /* lifted: new volume, Lock OFF, format */
	ErrorMsg(MSG_A, NULL, &g);
	check(nreq == 2, "the protection was lifted: the same error shows again");

	reset();
	ErrorMsg(MSG_A, NULL, &g);
	g.softprotect = 0; g.protectkey = 0;
	check(ErrorRequest(FALSE, 21, 100, 1, 1, &g) == FALSE, "read error, cancelled");
	check(nreq == 2 && strcmp(lastreq, "read error") == 0, "its own requester");
	check(g.softprotect == 1 && g.protectkey == ~0, "it protects the volume");
	ErrorMsg(MSG_A, NULL, &g);
	check(nreq == 3, "a protection started by a read error has shown no ErrorMsg yet");

	reset();
	ErrorMsg(MSG_A, NULL, &g);
	ErrorRequest(TRUE, 21, 100, 1, 1, &g);
	ErrorMsg(MSG_A, NULL, &g);
	check(nreq == 2, "a write error while the volume is protected keeps the last message");

	reset();
	retries = 3;
	check(ErrorRequest(FALSE, 21, 100, 1, 1, &g) && nreq == 3 && !g.softprotect, "the disk is back at the third Retry: go on");
	reset();
	retries = 1; elsewhere = TRUE;
	check(!ErrorRequest(FALSE, 21, 100, 1, 1, &g) && nreq == 1, "it is back, but changed elsewhere: an error, no other bytes");

	reset();
	g.dc.quiet = TRUE;                           /* ReadAhead */
	looks = 0;
	check(ErrorRequest(FALSE, 21, 100, 8, 1, &g) == FALSE && !nreq && !g.softprotect && !vol.numsofterrors && !looks,
		"blocks nobody asked for yet: no requester, no protection, no soft error");

	/* "Cancel" can be the answer to the only error that tells of another disk: a look. Not for one in
	 * the look itself, or while a volume mounts: it would come here again
	 */
	reset();
	looks = 0;
	check(!ErrorRequest(FALSE, 21, 100, 1, 1, &g) && looks == 1, "cancelled: one look what is in the drive");
	reset();
	g.ErrorMsg = MountErrorMsg; looks = 0;
	check(!ErrorRequest(FALSE, 21, 100, 1, 1, &g) && !looks, "nobody was asked: no look");
	reset();
	g.currentvolume = NULL; looks = 0;
	check(!ErrorRequest(FALSE, 21, 100, 1, 1, &g) && !looks, "no volume: no look");

	/* nobody is asked at first: four times when the device does not name the error (0: only -1 in io_Actual),
	 * else once. Not with another disk, nor over what another machine wrote, nor for an error in the look itself
	 */
	for (i = 0; i < 16; i++)
	{
		static const struct { int away; BOOL elsewhere, mount /* 2: the root is looked for */, none, quiet; int want, nreq, looks; const char *what; ULONG tried, err; } first[] = {
			{ 0, 0, 0, 0, 0, 1, 0, 1, "our disk is there: once more, nobody is asked" },
			{ 2, 0, 0, 0, 0, 1, 2, 3, "it is not there: the user is asked" },
			{ 0, 1, 0, 0, 0, 0, 0, 1, "changed elsewhere: an error" },
			{ 0, 0, 1, 0, 0, 0, 0, 0, "while a volume mounts: no look" },
			{ 0, 0, 2, 1, 0, 1, 0, 0, "no error, only -1, no volume yet, the root is looked for, for the fourth time: once more without a look", 3 },
			{ 0, 0, 2, 1, 0, 0, 0, 0, "for the fifth time: an error", 4 },
			{ 0, 0, 2, 1, 0, 0, 0, 0, "an error with a name there: an error", 0, 21 },
			{ 0, 0, 2, 0, 0, 0, 0, 0, "in the look for the volume that is mounted: an error" },
			{ 0, 0, 0, 1, 0, 0, 1, 0, "no volume: the user is asked" },
			{ 0, 0, 0, 0, 1, 0, 0, 0, "blocks nobody asked for: nothing" },
			{ 0, 0, 0, 0, 0, 1, 0, 1, "no error, only -1, for the fourth time: once more", 3 },
			{ 0, 0, 0, 0, 0, 0, 1, 1, "for the fifth time: the user is asked", 4 },
			{ 0, 0, 0, 0, 0, 1, 0, 1, "an error without a name for the fourth time: once more", 3, TDERR_NotSpecified },
			{ 0, 0, 0, 0, 0, 0, 1, 1, "for the fifth time: the user is asked", 4, TDERR_NotSpecified },
			{ 0, 0, 0, 0, 0, 1, 0, 1, "an error with a name: once more", 0, 21 },
			{ 0, 0, 0, 0, 0, 0, 1, 1, "for the second time: the user is asked", 1, 21 },
		};

		reset();
		retries = first[i].away; elsewhere = first[i].elsewhere; looks = 0;
		g.dc.quiet = first[i].quiet;
		if (first[i].mount)
			g.ErrorMsg = first[i].mount == 2 ? NoErrorMsg : MountErrorMsg;
		if (first[i].none)
			g.currentvolume = NULL;
		check(ErrorRequest(FALSE, first[i].err, 100, 1, first[i].tried, &g) == first[i].want && nreq == first[i].nreq && looks == first[i].looks, first[i].what);
	}
	elsewhere = FALSE;

	/* a look at a floppy drops the track that its device has not written yet: that comes first, with the window */
	reset();
	g.trackdisk = TRUE; retries = 1; early = stored = 0;
	check(ErrorRequest(TRUE, 21, 100, 1, 0, &g) && nreq == 1 && !early, "floppy: the user is asked, no look before the drive wrote what it held");

	{
		static const struct { int away; BOOL elsewhere; ULONG key; SIPTR arg; int want; } lock[] = {	/* away: our disk is not there */
			{ 0, 0, ~0, 0, 1 }, { 1, 0, ~0, 0, 0 }, { 0, 1, ~0, 0, 0 }, { 1, 0, 1234, 1234, 1 }, { 0, 0, 1234, 0, 0 }, { 1, 0, 0, 0, 1 } };

		for (i = 0; i < 6; i++)
		{
			struct DosPacket pkt = { 0, 0, lock[i].arg };
			char what[40];

			reset();
			retries = lock[i].away; elsewhere = lock[i].elsewhere;
			g.softprotect = 1; g.protectkey = lock[i].key;
			rv = dd_WriteProtect(&pkt, &g);
			snprintf(what, sizeof what, "Lock OFF, case %d", i);
			check(!rv == !lock[i].want && g.softprotect == !lock[i].want && g.protectkey == (lock[i].want ? 0 : lock[i].key), what);
		}
	}

	if (failures) { printf("  FAIL: %d check(s) wrong\n", failures); return 1; }
	printf("  PASS: ErrorMsg shows an error once while the volume is protected by it\n");
	return 0;
}
