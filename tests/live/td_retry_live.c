/* LIVE @src disk.c @func RawReadWrite_TD
 *
 * A transfer with the trackdisk, TD64 or NSD commands that fails. A card that
 * fails with several sectors, by an error or only by an io_Actual of -1, can give
 * each of them alone: the sectors of that command go one by one, what is behind
 * them together again. What is done is not done again, but on a floppy all of it
 * is: the device writes a track later. Every sector has to come from its place,
 * also past 4 GB, and a sector that always fails has to end the transfer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "live.h"

#define DB(x)
#define PROFILE_OFF()
#define PROFILE_ON()
#define min(a,b) ((a)<(b)?(a):(b))
#define SCSIDIRECT 0
#define CMD_READ 2
#define CMD_WRITE 3
#define TD_READ64 24
#define TD_WRITE64 25
#define NSCMD_TD_READ64 0xc000
#define NSCMD_TD_WRITE64 0xc001
#define ACCESS_TD64 2
#define ACCESS_NSD 3
#define BLOCKSHIFT (g->blockshift)
#define BLOCKSIZE (1UL << BLOCKSHIFT)
#define BLOCKSIZEMASK (BLOCKSIZE - 1)
#define BLOCKNATIVESHIFT (g->blockshift - g->blocklogshift)
#define SECTORS 256

struct IORequest { UWORD io_Command; BYTE io_Error; ULONG io_Length, io_Offset, io_Actual; UBYTE *io_Data; };
struct IOExtTD { struct IORequest iotd_Req; };
struct dosenvec { ULONG de_MaxTransfer; };
typedef struct globaldata {
	ULONG firstblock, maxtransfermax; int blocklogshift, blockshift, tdmode, softprotect, newvolumepending, trackdisk;
	void *currentvolume; struct dosenvec *dosenvec; struct IOExtTD *request;
} globaldata;

static UBYTE disk[SECTORS][512];
static int cmds, multi, quietfail, dead, most, tries;
static unsigned long long base;			/* of the partition, in bytes */

static BOOL BoundsCheck(BOOL w, ULONG b, ULONG n, globaldata *g) { (void)w; (void)b; (void)n; (void)g; return 1; }

static int DoIO(struct IORequest *r)
{
	unsigned long long at = r->io_Offset;
	ULONG s, n = r->io_Length / 512;
	int wr = r->io_Command == CMD_WRITE || r->io_Command == TD_WRITE64 || r->io_Command == NSCMD_TD_WRITE64;

	if (r->io_Command >= TD_READ64)
		at |= (unsigned long long)r->io_Actual << 32;
	cmds++;
	r->io_Error = 0; r->io_Actual = r->io_Length;
	CHECK(at >= base && at - base + r->io_Length <= sizeof disk && !(r->io_Length % 512), "command outside the partition");
	if (fails) exit(1);
	s = (at - base) / 512;
	if ((n > 1 && multi) || (dead >= 0 && s <= (ULONG)dead && s + n > (ULONG)dead)) {
		memset(wr ? disk[s] : r->io_Data, 0xEE, 512);	/* part of it can be anything */
		if (quietfail) { r->io_Actual = -1; return 0; }
		return r->io_Error = 20;
	}
	if (wr) memcpy(disk[s], r->io_Data, r->io_Length); else memcpy(r->io_Data, disk[s], r->io_Length);
	return 0;
}

static BOOL ErrorRequest(BOOL w, ULONG e, ULONG b, ULONG n, ULONG tried, globaldata *g)
{
	(void)w; (void)e; (void)b; (void)n; (void)g;
	tries++;
	if ((int)tried > most) most = tried;
	return g->trackdisk ? tries <= 4 : tried < 4;	/* on a floppy the user is asked each time, and gives up */
}

#include "gen/RawReadWrite_TD.c"	/* the REAL function from ../../disk.c */

int main(void)
{
	static UBYTE buf[sizeof disk], want[sizeof disk];
	struct dosenvec e; struct IOExtTD rq; globaldata g;
	int round, i;

	srand(1);
	for (round = 0; round < 4000 && !fails; round++) {
		int wr = rand() & 1, log = rand() % 4, per = 1 << log;
		ULONG blocks = 1 + rand() % (64 / per), nr = rand() % (SECTORS / per - blocks + 1), rc;

		memset(&g, 0, sizeof g);
		g.blocklogshift = log; g.blockshift = 9 + log;
		e.de_MaxTransfer = (ULONG)(8 << (rand() % 4)) * 512;
		g.maxtransfermax = 0x7ffffffe; g.dosenvec = &e; g.request = &rq;
		g.tdmode = rand() & 1 ? ACCESS_TD64 + (rand() & 1) : 1;
		g.trackdisk = g.tdmode == 1 && !(rand() % 4);
		base = g.tdmode >= ACCESS_TD64 ? 0xFFFFF000ULL : 0x10000;	/* goes over the 4 GB line */
		g.firstblock = base >> g.blockshift;
		base = (unsigned long long)g.firstblock << g.blockshift;
		multi = !g.trackdisk && rand() & 1; quietfail = rand() & 1;
		dead = rand() % 4 ? -1 : (int)(nr * per + rand() % (blocks * per));
		for (i = 0; i < (int)sizeof disk; i++) { disk[0][i] = rand(); buf[i] = rand(); }
		memcpy(want, wr ? buf : disk[nr * per], blocks * per * 512);
		cmds = most = tries = 0;
		rc = RawReadWrite_TD(wr, buf, blocks, nr, &g);
		if (dead >= 0)
			CHECK(rc == ERROR_NOT_A_DOS_DISK && (g.trackdisk ? tries == 5 : most == 4) && cmds < 200, "round %d: a dead sector ends it: error %u, %d tries, %d commands", round, rc, most, cmds);
		else
			CHECK(!rc && !memcmp(want, wr ? disk[nr * per] : buf, blocks * per * 512) && (multi || !tries),
				"round %d: every sector at its place: error %u, %d commands", round, rc, cmds);
	}
	if (!fails) printf("  PASS: %d transfers: sectors one by one behind an error, each at its place, a dead one ends it\n", round);
	return fails != 0;
}
