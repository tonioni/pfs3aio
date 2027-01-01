/* LIVE @src pfsdoctor/fullscan.c @func AllocBuildBlocks
 *
 * A block that REPAIR built gets its place at the end of a pass: it is written
 * there, and only then the block above it in the tree names it. When that one
 * cannot be read any more nothing is written for it: its place is not known, and
 * a nearly empty block would go over any other one.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int error_t;
enum { e_none, e_alloc_fail, e_read_error };
enum mode { check = 0, info, build, repair, unformat, done };	/* doctor.h */
#define SIZEOF_RESBLOCK 1024
#define INDEX_PER_BLOCK 253
#define ROOTBLOCK 2
typedef union { UWORD id; indexblock_t indexblock; extensionblock_t extensionblock; } reservedblock_t;
typedef struct { uint32 blocknr; enum mode mode; reservedblock_t *data; } cachedblock_t;
typedef struct { uint32 blocknr; enum mode mode; extensionblock_t *data; } c_extensionblock_t;
typedef struct buildblock { struct buildblock *next, *prev; cachedblock_t b; } buildblock_t;
struct MinList { void *mlh_Head, *mlh_Tail, *mlh_TailPred; };
#define HeadOf(l) ((void *)(l)->mlh_Head)
#define MinRemove(n) ((n)->prev->next = (n)->next, (n)->next->prev = (n)->prev)

static rootblock_t root, *rbl = &root;
static extensionblock_t rextdata;
static c_extensionblock_t rext = { 90, check, &rextdata };

enum { NEW = 300, PARENT = 40, JUNK = 55 };
static struct { uint32 nr; uint16 id; uint32 slot3; } wrote[8];	/* what was written, in this order */
static int writes, flushed;	/* flushed: the writes that were on the disk when the block above was asked for */
static error_t parenterr;
static uint16 parentid;		/* the block above that was asked for, and its number */
static uint32 parentseq;
static error_t writeblock(cachedblock_t *b)
{
	wrote[writes].nr = b->blocknr; wrote[writes].id = b->data->id;
	wrote[writes++].slot3 = b->data->id == EXTENSIONID ? b->data->extensionblock.superindex[3] : b->data->indexblock.index[3];
	return e_none;
}
static int ondisk;
static void UpdateCache(void) { ondisk = writes; }
static error_t c_WriteBlock(uint8 *d, uint32 b, uint32 n) { (void)d; (void)b; (void)n; return e_none; }
static error_t GetResBlock(cachedblock_t *b, uint16 t, uint32 s, bool fix)
{
	(void)fix;
	parentid = t; parentseq = s; flushed = ondisk;
	b->blocknr = JUNK;		/* what the stack has: a read that fails leaves it */
	if (parenterr)
		return parenterr;
	b->blocknr = PARENT; b->mode = check;
	b->data->id = t;
	return e_none;
}
static uint32 fs_AllocResBlock(void) { return NEW; }
static void adderror(char *t) { (void)t; }
static void progress(int l, long n) { (void)l; (void)n; }
static struct {
	struct MinList buildblocks; error_t (*writeblock)(cachedblock_t *); void (*progress)(int, long); uint32 firstblock, blocksize;
} volume = { { 0 }, writeblock, progress, 0, 512 };
#define pfscalloc calloc
#define pfsfree free

#include "gen/AllocBuildBlocks.c"

/* one built block of this type with number 253 + 3 gets its place */
static error_t place(uint16 id, uint32 options, error_t err)
{
	struct buildblock *bbl = calloc(1, sizeof(*bbl));

	root.options = options;
	parenterr = err;
	writes = ondisk = parentid = 0;
	memset(wrote, 0, sizeof(wrote));
	bbl->b.mode = build;
	bbl->b.data = calloc(1, SIZEOF_RESBLOCK);
	bbl->b.data->id = id;
	bbl->b.data->indexblock.seqnr = INDEX_PER_BLOCK + 3;
	volume.buildblocks.mlh_Head = bbl;
	volume.buildblocks.mlh_Tail = NULL;
	volume.buildblocks.mlh_TailPred = bbl;
	bbl->next = (struct buildblock *)&volume.buildblocks.mlh_Tail;
	bbl->prev = (struct buildblock *)&volume.buildblocks.mlh_Head;
	return AllocBuildBlocks();
}

int main(void)
{
	static const struct { uint16 id, above; uint32 options; const char *name; } kinds[] = {
		{ BMBLKID, BMIBLKID, 0, "bitmap block" }, { IBLKID, SBLKID, MODE_SUPERINDEX, "index block" } };
	unsigned i;

	for (i = 0; i < 2; i++)
	{
		CHECK(!place(kinds[i].id, kinds[i].options, e_none) && writes == 2 && wrote[0].nr == NEW && wrote[0].id == kinds[i].id &&
			  wrote[1].nr == PARENT && wrote[1].slot3 == NEW && parentid == kinds[i].above && parentseq == 1 && flushed == 1,
			  "%s: written, then named by the block above (%d writes, the second to %u)", kinds[i].name, writes, wrote[1].nr);
		CHECK(!place(kinds[i].id, kinds[i].options, e_read_error) && writes == 1 && wrote[0].nr == NEW,
			  "%s: the block above cannot be read, nothing is written for it (%d writes, the second to %u)", kinds[i].name, writes, wrote[1].nr);
		CHECK(volume.buildblocks.mlh_Head == &volume.buildblocks.mlh_Tail, "%s: it leaves the list", kinds[i].name);
	}

	if (fails)
		printf("pfsdoctor_buildblocks_live: %d FAILED\n", fails);
	return fails != 0;
}
