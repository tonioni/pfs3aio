/* LIVE @src dd_funcs.c @func dd_WriteSFS @func dd_SeekRead
 *
 * A program that hands the -1 of a failed Read() to Write() asks for a negative
 * length. As an unsigned one it is 4 GB: on a volume with that much free the
 * handler would copy over all memory. A read of a negative length would get the
 * whole rest of the file, behind the end of the buffer too. Both get an error, and
 * the file and the buffer stay as they are. Lengths of 0 and more go on unchanged,
 * and so do the negative offsets of SetFileSize() and the mode -1 of Seek().
 */
#include <stdio.h>
#include <stdint.h>
#include "live.h"

#define ACTION_READ 'R'
#define ACTION_WRITE 'W'
#define ACTION_SEEK 1008
#define ACTION_SET_FILE_SIZE 1022
#define PFS_ERROR_INCONSISTENT ERROR_DISK_NOT_VALIDATED
struct DosPacket { LONG dp_Type; SIPTR dp_Arg1, dp_Arg2, dp_Arg3, dp_Res2; };
struct volumedata;
typedef struct { int dummy; } globaldata;
typedef struct { struct volumedata *volume; ULONG dirblocknr; } listentry_t;
typedef listentry_t fileentry_t;

static int moves, sizes, seeks;
static ULONG length;
static LONG offset, mode;
static BOOL CheckVolume(struct volumedata *v, BOOL w, SIPTR *e, globaldata *g) { (void)v; (void)w; (void)e; (void)g; return TRUE; }
static void UpdateLE(listentry_t *l, globaldata *g) { (void)l; (void)g; }
static ULONG WriteToObject(fileentry_t *f, UBYTE *b, ULONG n, SIPTR *e, globaldata *g) { (void)f; (void)b; (void)e; (void)g; moves++; length = n; return n; }
static ULONG ReadFromObject(fileentry_t *f, UBYTE *b, ULONG n, SIPTR *e, globaldata *g) { return WriteToObject(f, b, n, e, g); }
static LONG ChangeObjectSize(fileentry_t *f, LONG o, LONG m, SIPTR *e, globaldata *g) { (void)f; (void)m; (void)e; (void)g; sizes++; offset = o; return 7; }
static LONG SeekInObject(fileentry_t *f, LONG o, LONG m, SIPTR *e, globaldata *g) { (void)f; (void)e; (void)g; seeks++; offset = o; mode = m; return 9; }

#include "gen/dd_WriteSFS.c"
#include "gen/dd_SeekRead.c"

int main(void)
{
	static const LONG good[] = { 0, 1, 5000, 0x7fffffff }, bad[] = { -1, -5000, (LONG)0x80000000 };
	static const struct { const char *name; LONG type; SIPTR (*func)(struct DosPacket *, globaldata *); } what[] =
		{ { "write", ACTION_WRITE, dd_WriteSFS }, { "read", ACTION_READ, dd_SeekRead } };
	globaldata g = { 0 };
	listentry_t file = { 0 };
	struct DosPacket pkt = { 0, (SIPTR)&file, 0, 0, 0 };
	unsigned i, w;
	LONG r;

	for (w = 0; w < 2; w++)
	{
		pkt.dp_Type = what[w].type; moves = 0;
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		{
			pkt.dp_Arg3 = bad[i]; pkt.dp_Res2 = 0;
			r = (LONG)what[w].func(&pkt, &g);
			CHECK(r == -1 && pkt.dp_Res2 == ERROR_BAD_NUMBER && !moves, "%s of %d bytes: refused (%d, error %d, %d done)", what[w].name, bad[i], r, (int)pkt.dp_Res2, moves);
		}
		for (i = 0; i < sizeof(good) / sizeof(good[0]); i++)
		{
			pkt.dp_Arg3 = good[i]; pkt.dp_Res2 = 0; moves = 0;
			r = (LONG)what[w].func(&pkt, &g);
			CHECK(r == good[i] && !pkt.dp_Res2 && moves == 1 && length == (ULONG)good[i], "%s of %d bytes: goes on (%d)", what[w].name, good[i], r);
		}
	}
	pkt.dp_Type = ACTION_SET_FILE_SIZE; pkt.dp_Arg2 = -10; pkt.dp_Arg3 = 1; moves = 0;
	r = (LONG)dd_WriteSFS(&pkt, &g);
	CHECK(r == 7 && sizes == 1 && offset == -10 && !moves, "SetFileSize 10 bytes before the end: goes on (%d, offset %d)", r, offset);
	pkt.dp_Type = ACTION_SEEK; pkt.dp_Arg2 = 20; pkt.dp_Arg3 = -1;
	r = (LONG)dd_SeekRead(&pkt, &g);
	CHECK(r == 9 && seeks == 1 && offset == 20 && mode == -1 && !moves, "Seek from the beginning: goes on (%d, offset %d, mode %d)", r, offset, mode);

	if (fails) { printf("dd_write_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a read or write of a negative length is refused\n");
	return 0;
}
