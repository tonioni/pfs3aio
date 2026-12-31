/* LIVE @src disk.c @func ChangeFileSize
 *
 * A file made smaller moves every open handle behind the new end to it, also
 * when the blocks could not be freed completely: the part of the anode chain
 * the handle points into may be gone. The failure is still returned. Handles
 * in front of the new end and of other files stay, a longer file moves none.
 * The blocks of a file that ends in the last block below 4 GiB are counted
 * right: with too few the cut file would keep them all and get more, and one that grows
 * into that block would get none for it.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

#define DB(x)
#define LARGE_FILE_SIZE 1
#define MAX_FILE_SIZE 0x7fffffffffffffffLL
#define MAXFILESIZE32 0xffffffff
#define BLOCKSHIFT 9
#define BLOCKSIZEMASK 511
#define OFFSET_BEGINNING (-1)
#define OFFSET_CURRENT 0
#define OFFSET_END 1
#define PFS_ERROR_INCONSISTENT 999
typedef long long SFSIZE;
typedef unsigned long long FSIZE;
enum freeblocktype { freeanodes, keepanodes };
struct direntry { ULONG size; };
struct fileinfo { struct direntry *direntry; void *dirblock; };
typedef struct listentry { struct listentry *next, *prev; ULONG anodenr; struct { struct fileinfo file; } info; int isfile; } listentry_t;
typedef struct fileentry { listentry_t le; void *anodechain; FSIZE offset; int checknotify; BOOL sizechanged; } fileentry_t;
struct cachedblock;
struct list { listentry_t *head; };
typedef struct globaldata { struct { struct list fileentries; BOOL metadata_error; } *currentvolume; BOOL largefile; } globaldata;
#define HeadOf(l) ((l)->head)
#define IsFileEntry(e) ((e)->isfile)
#define GetDEFileSize(de, g) ((de)->size)
#define SetDEFileSize(de, n, g) ((de)->size = (n))

static BOOL freeok, allocok;
static BOOL CheckChangeAccess(fileentry_t *f, SIPTR *e, globaldata *g) { (void)f; (void)e; (void)g; return TRUE; }
static BOOL PrepareFileSize(fileentry_t *f, SFSIZE n, SIPTR *e, globaldata *g) { (void)f; (void)n; (void)e; (void)g; return TRUE; }
static ULONG allocated, freed_blocks;
static BOOL AllocateBlocksAC(void *c, ULONG n, struct fileinfo *f, globaldata *g) { (void)c; (void)f; (void)g; allocated = n; return allocok; }
static BOOL FreeBlocksAC(void *c, ULONG n, enum freeblocktype t, globaldata *g) { (void)c; (void)t; (void)g; freed_blocks = n; return freeok; }
static BOOL MakeBlockDirty(struct cachedblock *b, globaldata *g) { (void)b; (void)g; return TRUE; }
static SFSIZE SeekInFile(fileentry_t *f, SFSIZE n, LONG mode, SIPTR *e, globaldata *g) { (void)mode; (void)g; *e = 0; f->offset = n; return 0; }

#include "gen/ChangeFileSize.c"

static struct direntry de;
static fileentry_t own, behind, before, other;
static listentry_t lock, end;

static ULONG oldsize = 10240;
static SFSIZE run(globaldata *g, SFSIZE size, SIPTR *error)
{
	listentry_t *l[] = { &own.le, &lock, &behind.le, &before.le, &other.le, &end };
	int i;

	memset(&own, 0, sizeof(own)); memset(&lock, 0, sizeof(lock)); memset(&end, 0, sizeof(end));
	behind = before = other = own;
	for (i = 0; i < 5; i++)
	{
		l[i]->next = l[i + 1];
		l[i]->anodenr = 5;
		l[i]->isfile = l[i] != &lock;
	}
	other.le.anodenr = 6;
	de.size = oldsize;
	own.le.info.file.direntry = &de;
	own.offset = behind.offset = other.offset = 9000;
	before.offset = 100;
	g->currentvolume->fileentries.head = &own.le;
	return ChangeFileSize(&own, size, OFFSET_BEGINNING, error, g);
}

int main(void)
{
	typeof(*((globaldata *)0)->currentvolume) vol = { { NULL }, FALSE };
	globaldata g = { .currentvolume = &vol };
	SIPTR error;
	SFSIZE r;

	freeok = TRUE;
	r = run(&g, 1024, &error);
	CHECK(r == 1024 && !error && de.size == 1024 && own.offset == 1024 && behind.offset == 1024 && before.offset == 100 && other.offset == 9000,
		  "smaller: size %lld, handles at %llu %llu %llu %llu", r, own.offset, behind.offset, before.offset, other.offset);

	freeok = FALSE;
	r = run(&g, 1024, &error);
	CHECK(r == -1 && error == ERROR_DISK_FULL && own.offset == 1024 && behind.offset == 1024 && before.offset == 100 && other.offset == 9000,
		  "blocks not freed: result %lld, error %ld, handles at %llu %llu %llu %llu", r, (long)error, own.offset, behind.offset, before.offset, other.offset);
	vol.metadata_error = TRUE;
	r = run(&g, 1024, &error);
	CHECK(r == -1 && error == PFS_ERROR_INCONSISTENT && own.offset == 1024 && behind.offset == 1024,
		  "anodes not saved: result %lld, error %ld, handles at %llu %llu", r, (long)error, own.offset, behind.offset);
	vol.metadata_error = FALSE;

	allocok = TRUE;
	r = run(&g, 20480, &error);
	CHECK(r == 20480 && !error && de.size == 20480 && own.offset == 9000 && behind.offset == 9000, "longer: size %lld, handles at %llu %llu", r, own.offset, behind.offset);
	allocok = FALSE;
	r = run(&g, 20480, &error);
	CHECK(r == -1 && error == ERROR_DISK_FULL && de.size == 10240 && own.offset == 9000, "no room for it: result %lld, error %ld, size %u", r, (long)error, de.size);

	freeok = TRUE; allocated = freed_blocks = 0; oldsize = 0xffffffff;
	r = run(&g, 1000, &error);
	CHECK(r == 1000 && !error && de.size == 1000 && !allocated && freed_blocks == (1 << 23) - 2,
		  "4 GiB - 1 cut to 1000: result %lld, %u blocks taken, %u freed", r, allocated, freed_blocks);

	oldsize = 0xfffffe00; allocated = 0; allocok = TRUE;
	r = run(&g, 0xffffffff, &error);
	CHECK(r == 0xffffffff && !error && de.size == 0xffffffff && allocated == 1, "grown into the last block below 4 GiB: result %lld, %u blocks taken", r, allocated);

	if (fails) { printf("changefilesize_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: ChangeFileSize leaves no handle behind the new end of the file\n");
	return 0;
}
