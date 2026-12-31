/* LIVE @src pfsdoctor/standardscan.c @func RepairSoftLink
 *
 * The handler stores a soft link target of up to BLOCKSIZE-1 characters
 * (CreateSoftLink refuses BLOCKSIZE and more with ERROR_LINE_TOO_LONG), and
 * pfsdoctor accepts the same. Cases, for blocks of 512, 1024 and 4096 bytes:
 * 0, 108, 109 and BLOCKSIZE-1 are valid and checked as a file, BLOCKSIZE and
 * more are invalid.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_invalid_softlink };
typedef struct { dirblock_t *data; } c_dirblock_t;
static struct { uint32 blocksize; } volume;
static struct { int numsoftlink; } stats;
static int files;
static error_t RepairFile(struct direntry *de, c_dirblock_t *b) { (void)de; (void)b; files++; return e_none; }

#include "gen/RepairSoftLink.c"			/* the REAL function from ../../pfsdoctor/standardscan.c */

int main(void)
{
	static const uint32 sizes[] = { 512, 1024, 4096 };
	struct direntry de;
	c_dirblock_t b = { 0 };
	unsigned i, j;

	for (i = 0; i < 3; i++) {
		uint32 bs = sizes[i];
		const uint32 valid[] = { 0, 108, 109, bs - 1 }, invalid[] = { bs, bs + 1, 0xffffffffu };
		volume.blocksize = bs;
		for (j = 0; j < 4; j++) {
			memset(&de, 0, sizeof(de)); de.fsize = valid[j]; files = 0;
			CHECK(RepairSoftLink(&de, &b) == e_none && files == 1, "block %lu: target of %lu is valid", (unsigned long)bs, (unsigned long)valid[j]);
		}
		for (j = 0; j < 3; j++) {
			memset(&de, 0, sizeof(de)); de.fsize = invalid[j]; files = 0;
			CHECK(RepairSoftLink(&de, &b) == e_invalid_softlink && files == 0, "block %lu: target of %lu is invalid", (unsigned long)bs, (unsigned long)invalid[j]);
		}
	}
	return fails ? 1 : 0;
}
