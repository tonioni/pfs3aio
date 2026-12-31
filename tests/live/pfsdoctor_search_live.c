/* LIVE @src pfsdoctor/fullscan.c @func SearchBlock @func SearchFileSystem
 *
 * SearchBlock finds a reserved block in any place, also with more than two
 * blocks per reserved block: those start at the rootblock (block 2), not at
 * multiples of their size. It reads every place at most once.
 *
 * SearchFileSystem finds a rootblock while the size of a reserved block is not
 * known yet (0).
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "live.h"

typedef int32_t int32; typedef uint32_t uint32; typedef uint16_t uint16; typedef uint8_t uint8;
#define ROOTBLOCK 2
#define BLOCK 7
#define EXTENSIONID 9
#define SIZEOF_RESBLOCK sizeof(union res)
#define MAXRESBLOCKSIZE 4096
#define min(a,b) ((a) < (b) ? (a) : (b))
#define max(a,b) ((a) > (b) ? (a) : (b))
#define pfscalloc calloc
#define pfsfree free
#define AllocBufMem malloc
#define FreeBufMem free
#define e_out_of_memory 1
union res { uint16 id; struct { uint16 id; uint32 seqnr; } indexblock;
	struct { uint16 id; uint32 seqnr, datestamp, anodenr, parent; } dirblock; struct { uint16 id; uint32 seqnr, datestamp; } extensionblock; };
typedef struct { uint32 blocknr; int mode; union res *data; } cachedblock_t;
typedef struct { uint32 firstreserved, lastreserved, datestamp; } rootblock_t;
static rootblock_t root, *rbl = &root;
static int aborting;
static uint32 place, reads;

static int get(cachedblock_t *b, uint32 nr)
{
	if (++reads > 100000) { printf("  FAIL: the search does not end\n"); exit(1); }
	if (nr < root.firstreserved || nr > root.lastreserved) { CHECK(0, "read of block %u outside the reserved area", nr); return 1; }
	memset(b->data, 0, sizeof(*b->data));
	if (nr == place) { b->data->dirblock.id = BLOCK; b->data->dirblock.seqnr = 3; b->data->dirblock.datestamp = 50; }
	return 0;
}
static void status(int l, const char *t, int n) { (void)l; (void)t; (void)n; }
static void progress(int l, int n) { (void)l; (void)n; }
static struct { uint32 rescluster, blocksize; void (*status)(int, const char *, int); void (*progress)(int, int);
	void (*showmsg)(const char *, ...); int (*getblock)(cachedblock_t *, uint32); } volume;
static int c_GetBlock(uint8 *d, uint32 nr, uint32 size)
{
	(void)size;
	if (++reads > 100000) { printf("  FAIL: the search for a rootblock does not end\n"); exit(1); }
	*d = nr == place; return 0;
}
static int IsRootBlock(rootblock_t *r) { return *(uint8 *)r; }

#include "gen/SearchBlock.c"			/* the REAL functions from ../../pfsdoctor/fullscan.c */
#include "gen/SearchFileSystem.c"

int main(void)
{
	uint32 rc, n, p, last;

	volume.status = status; volume.progress = progress; volume.getblock = get; volume.blocksize = 512;
	root.firstreserved = 2; root.datestamp = 100;
	for (rc = 1; rc <= 8; rc *= 2)
	{
		volume.rescluster = rc;
		for (n = 1; n <= 200; n += 33)
		{
			root.lastreserved = 2 + n * rc - 1;
			for (p = 0; p < n; p++)
				for (last = 0; last <= root.lastreserved; last += n * rc / 3 + 1)
				{
					place = 2 + p * rc; reads = 0;
					CHECK(SearchBlock(BLOCK, 3, last, 0, 0, 0) == place && reads <= n,
						"cluster %u, %u blocks, from %u: block at %u not found (%u reads)", rc, n, last, place, reads);
				}
			place = 1; reads = 0;
			CHECK(!SearchBlock(BLOCK, 3, 0, 0, 0, 0) && reads == n, "cluster %u, no such block: %u of %u read", rc, reads, n);
		}
	}
	volume.rescluster = 0; place = 77; reads = 0;
	CHECK(SearchFileSystem(0, 1024) == 77, "rootblock not found at 77");
	place = 5000; reads = 0;
	CHECK(SearchFileSystem(0, 1024) == 0 && reads == 1024, "no rootblock: %u reads", reads);
	if (fails) return 1;
	printf("  PASS: pfsdoctor_search_live: every reserved block is found, and the search ends\n");
	return 0;
}
