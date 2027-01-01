/* LIVE @src pfsdoctor/access.c @func GetResBlock
 *
 * A search for a lost block reads the whole reserved area, and every anode of
 * that block asks for it: REPAIR searches an index block, a superblock or an
 * anode block that is not there once, not once for each anode. The same number
 * of another kind of block is another block. A block that got its place
 * meanwhile is read: its files must not go for a search that was in vain.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_remove, e_not_found, e_number_error };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define ROOTBLOCK 2
#define SIZEOF_RESBLOCK 1024
#define INDEX_PER_BLOCK ((SIZEOF_RESBLOCK - 3*4) / sizeof(LONG))
#define pfscalloc calloc
#define pfsfree free
typedef union { uint16 id; indexblock_t indexblock; uint8 b[SIZEOF_RESBLOCK]; } reservedblock_t;
typedef struct { uint32 blocknr; enum mode mode; reservedblock_t *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; extensionblock_t *data; } c_extensionblock_t;

static rootblock_t root, *rbl = &root;
static extensionblock_t rextdata;
static c_extensionblock_t rext = { 0, check, &rextdata };
static enum mode mode = repair;
static reservedblock_t disk[16];
static error_t getblock(cachedblock_t *b, uint32 nr) { b->blocknr = nr; b->mode = check; memcpy(b->data, &disk[nr], SIZEOF_RESBLOCK); return e_none; }
static error_t writeblock(cachedblock_t *b) { (void)b; return e_none; }
static struct {
	error_t (*getblock)(cachedblock_t *, uint32); error_t (*writeblock)(cachedblock_t *); uint32 firstblock, blocksize;
} volume = { getblock, writeblock, 0, 512 };
static void adderror(char *t, ...) { (void)t; }
static void KillAnodeBitmap(void) { }
static error_t c_WriteBlock(uint8 *d, uint32 b, uint32 n) { (void)d; (void)b; (void)n; return e_none; }
static cachedblock_t *GetBuildBlock(uint16 t, uint32 s) { (void)t; (void)s; return NULL; }

/* every search is in vain */
static int supers, indexes, anodes;
static error_t RepairSuperIndex(uint32 *b, uint32 s) { (void)b; (void)s; supers++; return e_not_found; }
static error_t RepairAnodeIndex(uint32 *b, uint32 s) { (void)b; (void)s; indexes++; return e_not_found; }
static error_t RepairAnodeBlock(uint32 *b, uint32 s) { (void)b; (void)s; anodes++; return e_remove; }
static error_t RepairBitmapIndex(uint32 *b, uint32 s) { (void)b; (void)s; return e_not_found; }
static error_t RepairBitmapBlock(uint32 *b, uint32 s) { (void)b; (void)s; return e_not_found; }

#include "gen/GetResBlock.c"

int main(void)
{
	static reservedblock_t data;
	cachedblock_t b = { 0, check, &data };
	uint32 n = INDEX_PER_BLOCK, i;
	error_t e = e_none;

	/* superblock 0 (block 3) has index block 0 (block 4), which has anode block 0 (block 5) */
	root.options = MODE_SUPERINDEX;
	rextdata.superindex[0] = 3;
	disk[3].indexblock.index[0] = 4;
	disk[4].indexblock.index[0] = 5;
	disk[5].id = ABLKID;

	for (i = 0; i < 5; i++)
		e = GetResBlock(&b, ABLKID, n + i, true);
	CHECK(e == e_not_found && indexes == 1 && !anodes, "5 anode blocks of a lost index block: %d searches for it", indexes);
	for (i = 0; i < 5; i++)
		e = GetResBlock(&b, ABLKID, n * n + i, true);
	CHECK(e == e_not_found && supers == 1, "5 anode blocks of a lost superblock: %d searches for it", supers);
	for (i = 0; i < 5; i++)
		e = GetResBlock(&b, ABLKID, 1, true);
	CHECK(e == e_not_found && anodes == 1, "a lost anode block asked for 5 times: %d searches for it", anodes);
	indexes = 0;
	e = GetResBlock(&b, IBLKID, 1, true);
	CHECK(e == e_not_found && indexes == 1, "index block 1 is not anode block 1: searched (%d)", indexes);

	disk[3].indexblock.index[1] = 6;
	disk[6].indexblock.index[0] = 7;
	disk[7].id = ABLKID; disk[7].indexblock.seqnr = n;
	e = GetResBlock(&b, ABLKID, n, true);
	CHECK(!e && b.blocknr == 7 && data.indexblock.seqnr == n, "the index block got its place: its anode block is read (error %d, block %u)", e, b.blocknr);

	if (fails) { printf("pfsdoctor_resblock_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor searches a lost block once\n");
	return 0;
}
