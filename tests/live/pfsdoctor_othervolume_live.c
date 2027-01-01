/* LIVE @src pfsdoctor/standardscan.c @func OtherVolume
 *
 * A partition that was one of PFS and has another filesystem now often still has
 * the old rootblock: REPAIR would bring the old volume back over the files of
 * today. The bootblock and the RDB both name the filesystem of today then. One of
 * them alone does not count: a PFS volume can be formatted by mistake, have a
 * damaged bootblock, or a mountlist without a DosType.
 */
#include <stdbool.h>
#include <stdlib.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_read_error };
#define BOOTBLOCK 0
#define FIRST 100

static struct DosEnvec { ULONG de_DosType; } env;
static struct { uint32 blocksize, firstblock; struct DosEnvec *dosenvec; } volume = { 512, FIRST, &env };
static ULONG boot;		/* the type in the bootblock */
static bool bad;
static error_t c_GetBlock(uint8 *data, uint32 nr, uint32 bytes)
{
	CHECK(nr == FIRST && bytes == 512, "block %u read, not the bootblock", nr);
	((bootblock_t *)data)->disktype = boot;
	return bad ? e_read_error : e_none;
}
#define pfscalloc calloc
#define pfsfree free

#include "gen/OtherVolume.c"

int main(void)
{
	static const struct { ULONG boot, dostype; bool bad, other; const char *what; } cases[] = {
		{ 0x444F5303, 0x444F5303, false, true, "FFS formatted the partition, and the RDB has it" },
		{ 0x444F5301, 0x444F5303, false, true, "another DosType of FFS" },
		{ 0x53465300, 0x53465300, false, true, "SFS" },
		{ ID_PFS_DISK, 0x50465303, false, false, "a PFS partition" },
		{ 0x50465303, 0x50465303, false, false, "its bootblock with a wrong bit" },
		{ ID_PFS_DISK, 0x444F5300, false, false, "a mountlist without a DosType" },
		{ 0x444F5303, 0x50465303, false, false, "FFS formatted it by mistake" },
		{ 0, 0, false, false, "an empty bootblock and no DosType" },
		{ 0x444F5303, 0x444F5303, true, false, "a bootblock that cannot be read" } };
	unsigned i;

	for (i = 0; i < sizeof(cases) / sizeof(*cases); i++)
	{
		boot = cases[i].boot; env.de_DosType = cases[i].dostype; bad = cases[i].bad;
		CHECK(OtherVolume() == cases[i].other, "%s: %s", cases[i].what, cases[i].other ? "repaired as PFS" : "refused");
	}

	if (fails)
		printf("pfsdoctor_othervolume_live: %d FAILED\n", fails);
	return fails != 0;
}
