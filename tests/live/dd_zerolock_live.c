/* LIVE @src dd_support.c @macro GetFileInfoFromLock @src volume.c @func CheckVolume @src dd_funcs.c @func dd_DeleteObject @func dd_SetProperty
 *
 * A path that starts at the volume ("DH1:file") reaches the handler with the
 * zero lock. Lifts the real macro, CheckVolume, dd_DeleteObject and
 * dd_SetProperty and asserts that a write protected volume refuses delete, set
 * protection, set comment, set owner and set date with
 * ERROR_DISK_WRITE_PROTECTED for the zero lock as it does for a real lock,
 * before the object is looked up or changed. Without the protection every
 * packet still reaches its worker, and without a volume the zero lock still
 * answers ERROR_NO_DISK.
 */
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "live.h"
#include "pfs3disk.h"
typedef intptr_t BPTR; typedef UBYTE *DSTR; typedef char *STRPTR;
#define MULTIUSER 0
#define DELDIR 1
#define PATHSIZE 256
#define PFS_ERROR_INCONSISTENT 213
#define ERROR_IS_SOFT_LINK 233
#define SPECIAL_FLUSHED 3
#define IPTR uintptr_t
#define ID_NO_DISK_PRESENT (-1)
#define ID_UNREADABLE_DISK 0x42414400
#define ID_NOT_REALLY_DOS 0x4E444F53
#define ID_WRITE_PROTECTED 80
#define ID_VALIDATING 81
#define ID_VALIDATED 82
#define BADDR(x) ((void *)((intptr_t)(x) << 2))
#define MKBADDR(x) ((BPTR)((intptr_t)(x) >> 2))
#define BARG2(p) BADDR((p)->dp_Arg2)
#define BARG3(p) BADDR((p)->dp_Arg3)
#define BARG4(p) BADDR((p)->dp_Arg4)

struct DosPacket { LONG dp_Type; SIPTR dp_Arg1, dp_Arg2, dp_Arg3, dp_Arg4, dp_Res2; };
struct DateStamp { LONG d, m, t; };
struct FileLock { BPTR fl_Link; };
struct fileinfo { void *direntry, *dirblock; };
union objectinfo { struct fileinfo file; };
struct volumedata { int dummy; };
typedef struct listentry { struct FileLock lock; union objectinfo info; ULONG dirblocknr; struct volumedata *volume; } listentry_t;
typedef struct { listentry_t le; } lockentry_t;
typedef struct globaldata { struct volumedata *currentvolume; LONG disktype, diskstate; BYTE softprotect; } globaldata;

#define LockEntryFromLock(x) ((x) ? (lockentry_t *)((UBYTE *)BADDR(x) - offsetof(listentry_t, lock)) : 0)
#define SkipColon(filename, pathname) (filename = (pathname))
#define CheckPropertyAccess(objectfi, extrafields, flags, error)
#define IsSoftLink(oi) 0
static int lookups, changes;
static void *entry;		/* what the name leads to; NULL: the volume */
#define LocateFile(parentfi, filename, objectfi, error) (lookups++, (objectfi).file.direntry = entry)
static void UpdateLE(listentry_t *le, globaldata *g) { (void)le; (void)g; }
static UBYTE *BCPLtoCString(STRPTR dest, ULONG capacity, DSTR src) { (void)capacity; (void)src; *dest = 0; return (UBYTE *)dest; }
static void PFSDoNotify(struct fileinfo *o, BOOL p, globaldata *g) { (void)o; (void)p; (void)g; }
static BOOL DeleteObject(union objectinfo *i, SIPTR *e, globaldata *g) { (void)i; (void)e; (void)g; changes++; return DOSTRUE; }
static BOOL ProtectFile(struct fileinfo *f, ULONG p, SIPTR *e, globaldata *g) { (void)f; (void)p; (void)e; (void)g; changes++; return DOSTRUE; }
static BOOL AddComment(union objectinfo *i, STRPTR c, SIPTR *e, globaldata *g) { (void)i; (void)c; (void)e; (void)g; changes++; return DOSTRUE; }
static BOOL SetOwnerID(struct fileinfo *f, ULONG o, SIPTR *e, globaldata *g) { (void)f; (void)o; (void)e; (void)g; changes++; return DOSTRUE; }
static BOOL SetDate(union objectinfo *i, struct DateStamp *d, SIPTR *e, globaldata *g) { (void)i; (void)d; (void)e; (void)g; changes++; return DOSTRUE; }

#include "gen/CheckVolume.c"             /* the REAL function from volume.c */
#include "gen/GetFileInfoFromLock.c"     /* the REAL macro from dd_support.c */
#include "gen/dd_DeleteObject.c"         /* the REAL functions from dd_funcs.c */
#include "gen/dd_SetProperty.c"

static const LONG types[] = { ACTION_DELETE_OBJECT, ACTION_SET_PROTECT, ACTION_SET_COMMENT, ACTION_SET_OWNER, ACTION_SET_DATE };
static UBYTE bstr[4] __attribute__((aligned(16)));

/* one packet of every type; the lock is in Arg1 for delete and in Arg2 for the others */
static void all(const char *what, globaldata *g, BPTR lock, SIPTR want_res, SIPTR want_err, int want_changes)
{
	unsigned i;
	for (i = 0; i < sizeof(types) / sizeof(types[0]); i++)
	{
		struct DosPacket pkt = { types[i], lock, lock, MKBADDR(bstr), MKBADDR(bstr), 0 };
		SIPTR res;
		if (types[i] == ACTION_DELETE_OBJECT) pkt.dp_Arg2 = MKBADDR(bstr);
		lookups = changes = 0;
		res = types[i] == ACTION_DELETE_OBJECT ? dd_DeleteObject(&pkt, g) : dd_SetProperty(&pkt, g);
		CHECK(res == want_res && pkt.dp_Res2 == want_err && changes == want_changes && lookups == want_changes,
			"%s, packet %d: res %d err %d lookups %d changes %d", what, (int)types[i], (int)res, (int)pkt.dp_Res2, lookups, changes);
	}
	printf("  %-44s res=%d err=%d changes=%d\n", what, (int)want_res, (int)want_err, want_changes);
}

int main(void)
{
	static struct volumedata vol;
	static listentry_t le __attribute__((aligned(16)));
	globaldata g = { &vol, 0, ID_VALIDATED, 1 };
	BPTR lock = MKBADDR(&le.lock);

	setvbuf(stdout, NULL, _IONBF, 0);
	le.volume = &vol;
	all("protected volume, zero lock", &g, 0, DOSFALSE, ERROR_DISK_WRITE_PROTECTED, 0);
	all("protected volume, lock on the volume", &g, lock, DOSFALSE, ERROR_DISK_WRITE_PROTECTED, 0);
	g.softprotect = 0;
	all("writable volume, zero lock", &g, 0, DOSTRUE, 0, 1);
	all("writable volume, lock on the volume", &g, lock, DOSTRUE, 0, 1);
	g.currentvolume = NULL;
	all("no volume, zero lock", &g, 0, DOSFALSE, ERROR_NO_DISK, 0);

	if (fails == 0) { printf("  PASS: the zero lock obeys the write protection\n"); return 0; }
	printf("  FAIL: %d check(s) failed\n", fails);
	return 1;
}
