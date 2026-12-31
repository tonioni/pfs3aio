/* LIVE @src dd_funcs.c @func dd_PFSFormat @func dd_ExamineAllEnd
 *
 * dd_PFSFormat drops the dirty flag of a volume that is not inhibited; if the
 * dos list is locked, the volume stays mounted and keeps it, so its changes
 * are still written. dd_ExamineAllEnd answers DOSTRUE.
 */
#include <stdio.h>
#include <stdint.h>
#include "live.h"
typedef UBYTE *DSTR;
#define BADDR(x) ((void *)((intptr_t)(x) << 2))

struct DosPacket { SIPTR dp_Arg1, dp_Arg2, dp_Res2; };
struct volumedata { int dummy; };
typedef struct { struct volumedata *volume; } listentry_t;
#define ListEntryFromLock(x) ((listentry_t *)(x))
typedef struct globaldata { LONG inhibitcount; BOOL dirty, inhibit_metadata_error; struct volumedata *currentvolume; } globaldata;

static BOOL removed, formatted;
static BOOL SafeDiskRemoveSequence(globaldata *g) { (void)g; return removed; }
static SIPTR FDSFormat(DSTR name, SIPTR type, SIPTR *err, ULONG reservedkib, BOOL requester, globaldata *g)
{
	(void)name; (void)type; (void)err; (void)reservedkib; (void)requester; (void)g;
	formatted = TRUE;
	return DOSTRUE;
}
static BOOL CheckVolume(struct volumedata *v, BOOL write, SIPTR *err, globaldata *g) { (void)v; (void)write; (void)err; (void)g; return TRUE; }

#include "gen/dd_PFSFormat.c"
#include "gen/dd_ExamineAllEnd.c"

int main(void)
{
	struct volumedata vol;
	globaldata g = { 0, TRUE, FALSE, &vol };
	struct DosPacket pkt = { 0, 0, 0 };
	SIPTR r;

	removed = FALSE;
	r = dd_PFSFormat(&pkt, 0, TRUE, &g);
	CHECK(r == DOSFALSE && pkt.dp_Res2 == ERROR_OBJECT_IN_USE && g.dirty && !formatted,
		  "dos list locked: no format, the volume keeps its dirty flag (r=%ld dirty=%d)", (long)r, g.dirty);

	removed = TRUE;
	r = dd_PFSFormat(&pkt, 0, TRUE, &g);
	CHECK(r == DOSTRUE && !g.dirty && formatted, "volume removed: dirty flag dropped, formatted (r=%ld)", (long)r);

	CHECK(dd_ExamineAllEnd(&pkt, &g) == DOSTRUE, "ExamineAllEnd answers DOSTRUE");

	if (fails) { printf("dd_format_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a refused format keeps the dirty flag, ExamineAllEnd answers DOSTRUE\n");
	return 0;
}
