/* LIVE @src directory.c @func GetParent
 *
 * Lifts the real GetParent, which finds the entry of a directory in its
 * parent by the anode of the directory. Its parent here has two blocks:
 *  - the end mark of the first block holds the anode of an entry that moved
 *    to the second block, as a shifted entry leaves it: the entry in the
 *    second block is found, not the end mark;
 *  - an entry of the first block is found there;
 *  - an anode that no entry holds, only an end mark, is not found and gives
 *    PFS_ERROR_INCONSISTENT;
 *  - a child in the root directory gives the volume.
 */
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "live.h"
#include "pfs3disk.h"

#define DELDIR 1
#define DB(x)
#define PFS_ERROR_INCONSISTENT ERROR_DISK_NOT_VALIDATED
#define SPECIAL_DELDIR 1
#define SPECIAL_DELFILE 2
#define ST_USERDIR 2

struct volumedata { int dummy; };
struct cdirblock { ULONG blocknr, oldblocknr; UWORD used; UBYTE changeflag; struct volumedata *volume; struct dirblock blk; };
struct canode { ULONG clustersize, blocknr, next, nr; };
struct fileinfo { struct direntry *direntry; struct cdirblock *dirblock; };
struct volumeinfo { ULONG root; struct volumedata *volume; };
struct deldirinfo { ULONG special; struct volumedata *volume; };
struct delfileinfo { ULONG special; ULONG slotnr; };
union objectinfo { struct fileinfo file; struct volumeinfo volume; struct deldirinfo deldir; struct delfileinfo delfile; };
typedef struct globaldata { UWORD locknr; BOOL deldirenabled; struct volumedata *currentvolume; } globaldata;
struct anodewalk { ULONG mark, steps; };

#define IsVolume(oi) ((oi).volume.root == 0)
#define IsDelDir(oi) ((oi).deldir.special == SPECIAL_DELDIR)
#define IsDelFile(oi) ((oi).deldir.special == SPECIAL_DELFILE)
#define FIRSTENTRY(blok) ((struct direntry *)((blok)->blk.entries))
#define NEXTENTRY(de) ((struct direntry *)((UBYTE *)(de) + (de)->next))
#define LOCK(blk) ((blk)->used = g->locknr)

/* the parent directory: anode 10, blocks 100 and 101 */
#define PARENT 10
static struct { struct cdirblock b; UBYTE space[1024]; } dblks[2];
static struct volumedata vol;

static BOOL GetAnode(struct canode *a, ULONG nr, globaldata *g)
{
	(void)g;
	a->nr = nr; a->clustersize = 2; a->next = 0; a->blocknr = 100;
	return nr == PARENT;
}
static struct cdirblock *LoadDirBlock(ULONG blocknr, globaldata *g)
{
	(void)g;
	return blocknr >= 100 && blocknr < 102 ? &dblks[blocknr - 100].b : NULL;
}
static BOOL NextBlock(struct canode *a, ULONG *offset, struct anodewalk *w, globaldata *g)
{
	(void)a; (void)w; (void)g;
	if (*offset + 1 < 2) { (*offset)++; return TRUE; }
	return FALSE;
}
static BOOL GetRoot(union objectinfo *oi, globaldata *g) { (void)g; oi->volume.root = 0; return TRUE; }

#include "gen/GetParent.c"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* an entry for anode at p; returns the place behind it */
static UBYTE *put(UBYTE *p, ULONG anode, const char *name)
{
	struct direntry *de = (struct direntry *)p;
	size_t n = strlen(name), size = (offsetof(struct direntry, startofname) + n + 1 + 1) & ~(size_t)1;

	memset(p, 0, size);
	de->next = size; de->type = ST_USERDIR; de->anode = anode; de->nlength = n;
	memcpy(&de->startofname, name, n);
	return p + size;
}

int main(void)
{
	globaldata gd = { 7, FALSE, &vol };
	globaldata *g = &gd;
	struct { struct cdirblock b; UBYTE space[64]; } childblk;
	union objectinfo child, parent;
	struct direntry *mark;
	UBYTE *p;
	SIPTR error;
	BOOL r;

	/* block 100: entries of anodes 100 and 101, then an end mark that
	 * still holds anode 200; block 101: the entry of anode 200 */
	p = put((UBYTE *)FIRSTENTRY(&dblks[0].b), 100, "A");
	p = put(p, 101, "B");
	put(p, 200, "MOVED");
	mark = (struct direntry *)p;
	mark->next = 0;
	p = put((UBYTE *)FIRSTENTRY(&dblks[1].b), 200, "MOVED");
	*p = 0;

	/* the child: a block of directory 200, whose parent is 10 */
	memset(&childblk, 0, sizeof childblk);
	childblk.b.blk.anodenr = 200;
	childblk.b.blk.parent = PARENT;
	child.file.dirblock = &childblk.b;
	child.file.direntry = FIRSTENTRY(&childblk.b);
	r = GetParent(&child, &parent, &error, g);
	CHECK(r && parent.file.dirblock == &dblks[1].b && parent.file.direntry == FIRSTENTRY(&dblks[1].b),
		"moved entry: found %d in block %d at %s", r, parent.file.dirblock == &dblks[1].b ? 101 : 100,
		parent.file.direntry == mark ? "the end mark" : "an entry");

	childblk.b.blk.anodenr = 101;
	r = GetParent(&child, &parent, &error, g);
	CHECK(r && parent.file.dirblock == &dblks[0].b && parent.file.direntry->anode == 101,
		"entry of the first block: found %d", r);

	/* no entry holds anode 300; the end mark of block 101 does */
	put((UBYTE *)FIRSTENTRY(&dblks[1].b) + FIRSTENTRY(&dblks[1].b)->next, 300, "GONE");
	((struct direntry *)((UBYTE *)FIRSTENTRY(&dblks[1].b) + FIRSTENTRY(&dblks[1].b)->next))->next = 0;
	childblk.b.blk.anodenr = 300;
	error = 0;
	r = GetParent(&child, &parent, &error, g);
	CHECK(!r && error == PFS_ERROR_INCONSISTENT, "anode only in an end mark: found %d, error %ld", r, (long)error);

	childblk.b.blk.parent = 0;
	childblk.b.blk.anodenr = 200;
	r = GetParent(&child, &parent, &error, g);
	CHECK(r && IsVolume(parent), "child of the root: found %d", r);

	if (failures)
		return 1;
	printf("  PASS: GetParent finds a moved entry and never takes the end mark of a dirblock for it\n");
	return 0;
}
