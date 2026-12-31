/* LIVE @src support.c @func AllocMemPR @func AllocBufmemR @func AllocMemR @func OutOfMemory
 *
 * Without memory the user is asked to free some, until there is enough. The
 * blocks in the cache stay as they are: dropping them gives no memory back, as
 * their buffers go back to the handler only, and changed ones would be lost. A
 * look what is in the drive needs memory, too, in the middle of an update.
 */
#include <stdio.h>
#include <stdlib.h>
#include "live.h"

#define VOID void
struct volumedata { int x; };
typedef struct globaldata { struct volumedata *currentvolume; } globaldata;

static int missing, asked, dropped;		/* so many tries find no memory */
static void *get(ULONG size) { return missing && missing-- ? NULL : malloc(size); }
#define AllocMemP(size, g) get(size)
#define AllocBufmem(size, g) get(size)
#define AllocVec(size, flags) get(size)
#define NormalErrorMsg(msg, arg, n) (asked++)
static void FreeUnusedResources(struct volumedata *volume, globaldata *g) { dropped++; }
static void OutOfMemory(globaldata *g);

#include "gen/AllocMemPR.c"
#include "gen/AllocBufmemR.c"
#include "gen/AllocMemR.c"
#include "gen/OutOfMemory.c"

int main(void)
{
	struct volumedata vol;
	globaldata g = { &vol };
	int i, tries;

	for (i = 0; i < 3; i++)
		for (tries = 0; tries < 4; tries += 3)
		{
			void *p;

			missing = tries; asked = dropped = 0;
			p = i == 0 ? AllocBufmemR(1024, &g) : i == 1 ? AllocMemPR(100, &g) : AllocMemR(100, 0, &g);
			CHECK(p && asked == tries && !dropped, "case %d, %d tries without memory: asked %d times, the cache dropped %d times", i, tries, asked, dropped);
			free(p);
		}

	if (fails) { printf("outofmemory_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: without memory the user is asked and the cache stays\n");
	return 0;
}
