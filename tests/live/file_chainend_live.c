/* LIVE @src disk.c @func DataBlockNumber @func ReadFromFile @func WriteToFile @src anodes.c @func CorrectAnodeAC @func NextBlockAC
 *
 * A file whose size runs past the end of its anode chain: read and write end
 * with an error instead of looping for ever on a zero block count, or of using
 * the block behind the chain, which is that of another file. An anode
 * whose data block lies in the reserved area is refused before any I/O, and
 * a healthy file ending exactly at the end of its chain still reads whole.
 * A reader at the end of a file goes on in the anode the file gets meanwhile.
 * A file that grows into the last block below 4 GiB asks for that block (else
 * its end would go into the block of another file), a write inside such a file
 * for none.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

#define DELDIR 0
#define VERSION23 1
#define LARGE_FILE_SIZE 0
#define MAX_FILE_SIZE 0xffffffffUL
#define MAXFILESIZE32 0xffffffffUL
#define PFS_ERROR_INCONSISTENT ERROR_DISK_NOT_VALIDATED
#define DB(x)
#define min(a,b) ((a)<(b)?(a):(b))
#define max(a,b) ((a)>(b)?(a):(b))
#define BLOCKSIZE (g->blocksize)
#define BLOCKSIZEMASK (g->blocksize - 1)
#define BLOCKSHIFT (g->blockshift)
#define DIRECTSIZE (g->directsize)
#define MarkDataDirty(i) (g->dc.ref[i].dirty = 1)
typedef ULONG FSIZE;
typedef uintptr_t IPTR;
enum { freeanodes };

struct canode { ULONG clustersize, blocknr, next, nr; };
struct anodechainnode { struct canode an; struct anodechainnode *next; };
struct anodechain { struct anodechainnode head; };
struct cachedblock { int dummy; };
struct direntry;
typedef struct { struct { struct { struct direntry *direntry; struct cachedblock *dirblock; } file; } info; } listentry_t;
typedef struct {
	listentry_t le;
	struct anodechain *anodechain;
	struct anodechainnode *currnode;
	ULONG anodeoffset, blockoffset;
	FSIZE offset;
	BOOL sizechanged;
} fileentry_t;
struct dosenvec { ULONG de_Mask; };
struct volumedata { BOOL metadata_error; };
typedef struct globaldata {
	ULONG blocksize; int blockshift, directsize, largefile;
	struct dosenvec *dosenvec;
	struct rootblock *rootblock;
	struct volumedata *currentvolume;
	struct { struct { int dirty; } ref[1]; UBYTE data[512]; } dc;
} globaldata;

static FSIZE fsize;
static int reads, writes, zero;
static UBYTE cache[512];
static BOOL CheckReadAccess(fileentry_t *f, SIPTR *e, globaldata *g) { (void)f; (void)e; (void)g; return TRUE; }
static FSIZE GetDEFileSize(struct direntry *d, globaldata *g) { (void)d; (void)g; return fsize; }
static void SetDEFileSize(struct direntry *d, FSIZE s, globaldata *g) { (void)d; (void)g; fsize = s; }
static BOOL PrepareFileSize(fileentry_t *f, FSIZE s, SIPTR *e, globaldata *g) { (void)f; (void)s; (void)e; (void)g; return TRUE; }
static ULONG asked;	/* blocks, there are none */
static BOOL AllocateBlocksAC(struct anodechain *c, ULONG n, void *i, globaldata *g) { (void)c; (void)i; (void)g; asked = n; return FALSE; }
static BOOL FreeBlocksAC(struct anodechain *c, ULONG n, int m, globaldata *g) { (void)c; (void)n; (void)m; (void)g; return TRUE; }
static UBYTE *AllocBufmem(ULONG n, globaldata *g) { (void)g; return malloc(n); }
static void FreeBufmem(void *p, globaldata *g) { (void)g; free(p); }
static int parts;	/* blocks used for a part of one */
static ULONG block;	/* the last one read */
static UBYTE *CachedReadD(ULONG b, SIPTR *e, globaldata *g) { (void)e; (void)g; block = b; parts++; return cache; }
static int CachedRead(ULONG b, SIPTR *e, BOOL f, globaldata *g) { (void)b; (void)e; (void)f; (void)g; parts++; return 0; }
static BOOL ReadAhead(ULONG b, ULONG n, SIPTR *e, globaldata *g) { (void)b; (void)n; (void)e; (void)g; return TRUE; }
static BOOL ReadJustNow(ULONG b, globaldata *g) { (void)b; (void)g; return FALSE; }
static void MakeBlockDirty(struct cachedblock *b, globaldata *g) { (void)b; (void)g; }
/* the real DiskRead/DiskWrite return 0 at once for a count of 0 */
static ULONG io(ULONG n)
{
	if (!n && ++zero > 1000) { printf("  FAIL: endless loop of 0-block transfers\n"); exit(1); }
	return 0;
}
static ULONG DiskRead(UBYTE *p, ULONG n, ULONG b, globaldata *g) { (void)p; (void)g; block = b; reads++; return io(n); }
static ULONG DiskWrite(UBYTE *p, ULONG n, ULONG b, globaldata *g) { (void)p; (void)b; (void)g; writes++; return io(n); }

#include "gen/CorrectAnodeAC.c"
#include "gen/NextBlockAC.c"
#include "gen/DataBlockNumber.c"
#include "gen/ReadFromFile.c"
#include "gen/WriteToFile.c"

static struct anodechain chain;
static fileentry_t file;
static struct rootblock root;
static struct dosenvec env = { 0xffffffff };
static struct volumedata vol;
static globaldata gd = { 512, 9, 2, 0, &env, &root, &vol };
static UBYTE buf[16 * 512];

/* a file of len blocks on one anode of 4 blocks at block nr */
static void setup(ULONG nr, ULONG len)
{
	memset(&file, 0, sizeof(file));
	chain.head.an.clustersize = 4; chain.head.an.blocknr = nr; chain.head.an.next = 0; chain.head.next = NULL;
	file.anodechain = &chain; file.currnode = &chain.head;
	fsize = len * 512;
	reads = writes = zero = parts = 0;
}

int main(void)
{
	SIPTR error = 0;
	ULONG r;
	int i;

	root.lastreserved = 1000;

	setup(2000, 4);
	r = ReadFromFile(&file, buf, 4 * 512, &error, &gd);
	CHECK(r == 4 * 512 && !error, "healthy file ending at the chain end reads whole (r=%u error=%ld)", r, (long)error);

	setup(2000, 10);
	r = ReadFromFile(&file, buf, 10 * 512, &error, &gd);
	CHECK(r == (ULONG)-1 && error == PFS_ERROR_INCONSISTENT && reads == 1, "read past the chain: error (r=%u reads=%d)", r, reads);

	setup(2000, 10); error = 0;
	r = WriteToFile(&file, buf, 10 * 512, &error, &gd);
	CHECK(r == (ULONG)-1 && error == PFS_ERROR_INCONSISTENT && writes == 1, "write past the chain: error (r=%u writes=%d)", r, writes);

	/* the blocks behind the chain are those of other files: 100 bytes there, and four blocks with 100 bytes there */
	for (i = 0; i < 4; i++)
	{
		setup(2000, 10); error = 0;
		if (i < 2) { file.anodeoffset = 4; file.blockoffset = 10; file.offset = 4 * 512 + 10; }
		r = (i & 1 ? WriteToFile : ReadFromFile)(&file, buf, i < 2 ? 100 : 4 * 512 + 100, &error, &gd);
		CHECK(r == (ULONG)-1 && error == PFS_ERROR_INCONSISTENT && !parts, "%s %s: error, no block of another file (r=%u error=%ld, %d)",
			i & 1 ? "write" : "read", i < 2 ? "behind the chain" : "that ends behind it", r, (long)error, parts);
	}
	setup(2000, 4); error = 0;
	file.anodeoffset = 3; file.blockoffset = 10; file.offset = 3 * 512 + 10;
	r = ReadFromFile(&file, buf, 502, &error, &gd);
	CHECK(r == 502 && !error && parts == 1, "the last bytes of the chain are read (r=%u error=%ld)", r, (long)error);

	/* read to its end, then it got two more blocks elsewhere: 100 bytes of them, one, both */
	for (i = 0; i < 3; i++)
	{
		struct anodechainnode more = { { 2, 3000, 0, 1 }, NULL };

		setup(2000, 6); error = 0;
		chain.head.next = &more;
		file.anodeoffset = 4; file.offset = 4 * 512;
		r = ReadFromFile(&file, buf, i ? i * 512 : 100, &error, &gd);
		CHECK(r == (i ? i * 512 : 100) && !error && block == 3000 && file.currnode == &more && file.anodeoffset == i,
			"file grown behind the reader: r=%u error=%ld, block %u, then block %u of the anode", r, (long)error, block, file.anodeoffset);
	}

	setup(1000, 4); error = 0;
	r = ReadFromFile(&file, buf, 4 * 512, &error, &gd);
	CHECK(r == (ULONG)-1 && error == PFS_ERROR_INCONSISTENT && !reads, "data block in the reserved area: refused (reads=%d)", reads);

	setup(1000, 4); error = 0;
	r = WriteToFile(&file, buf, 4 * 512, &error, &gd);
	CHECK(r == (ULONG)-1 && error == PFS_ERROR_INCONSISTENT && !writes, "write into the reserved area: refused (writes=%d)", writes);

	setup(1001, 4); error = 0;
	r = WriteToFile(&file, buf, 4 * 512, &error, &gd);
	CHECK(r == 4 * 512 && !error && writes == 1, "first block behind the reserved area: written (r=%u)", r);

	setup(2000, 0); error = 0;
	fsize = file.offset = 0xfffffe00;
	r = WriteToFile(&file, buf, 511, &error, &gd);
	CHECK(r == (ULONG)-1 && error == ERROR_DISK_FULL && asked == 1 && !writes, "the last 511 bytes below 4 GiB: %u blocks asked for, %d writes", asked, writes);

	setup(2000, 0); error = 0; asked = 0;
	fsize = 0xffffffff;
	r = WriteToFile(&file, buf, 4 * 512, &error, &gd);
	CHECK(r == 4 * 512 && !error && !asked && fsize == 0xffffffff, "a write inside a file of 4 GiB - 1: r=%u, %u blocks asked for", r, asked);

	if (fails) { printf("file_chainend_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: file I/O ends at the end of the anode chain and stays out of the reserved area\n");
	return 0;
}
