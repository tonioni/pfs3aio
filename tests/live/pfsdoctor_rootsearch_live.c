/* LIVE @src pfsdoctor/fullscan.c @func SearchFileSystem @func Repartition @func FormatResblocksize @src pfsdoctor/standardscan.c @func vol_SearchFileSystem @func IsRootBlock @func SizeFits @func CheckRootBlock @func BitmapBehind @func RepairRootType @func GetRootBlock @func RepairBootBlock @src pfsdoctor/console.c @func SetBlocksize
 *
 * A rootblock pfsdoctor does not recognise starts a search for a misplaced
 * one, 1024 blocks either side of the partition start. It runs before any
 * rootblock is accepted, when the reserved cluster size is still 0: as its
 * step it would read the same block for ever, so it reads each block once
 * and ends. Behind 1 TiB it stays around the partition too: at the start of the
 * drive REPAIR would change another partition. A rootblock at its place with a
 * PFS disktype but without the option bits format always sets gets them back
 * instead: the search, and the new
 * rootblock built after it, would lose the volume. One with the bits and the
 * reserved bitmap behind it but without a PFS disktype gets the disktype
 * format gives it. A volume over MAXSMALLDISK has a superindex; with the bit
 * cleared the small index is read in its place and REPAIR overwrites index
 * blocks, so the bit is set again. On a smaller one it goes: a superindex built
 * there would cost files. REPAIR writes the rootblock, CHECK
 * reports it. A volume name length no name can have is like no name, a size
 * that names another partition is returned with other fields fixed too, and a
 * rootblock that cannot be written is an error. INFO goes on with a usable
 * rootblock only: anything else gives block sizes that run over the buffers.
 *
 * A partition that has another size than the healthy volume in it (changed in
 * the RDB, or the mountlist of another disk): the volume keeps its size and
 * its small index, and the way to the disk is looked for again when it ends
 * behind the partition. Only a damaged size field, or a disk that does not
 * reach that far, gets the size of the partition, and nothing is written when
 * the reserved area ends behind the partition. The field is damaged when the size
 * of the partition fits: with one wrong bit the files behind a slightly smaller
 * size would go.
 *
 * A partition with another block size than the volume in it: the rootblock is
 * found with the size it fits, 512 bytes without an error (the handler mounts
 * that), a larger one with the message about the RDB. A misplaced volume with
 * blocks of another size is refused.
 *
 * One bad sector does not cost the volume: a rootblock that cannot be read, with
 * its reserved bitmap behind it, is built anew without a search. In a larger block
 * with both of them the rootblock stays when the bad sector is behind it. A bootblock
 * is written anew. Only the first of the two counts, and the write leaves the
 * rootblock behind them alone. CHECK ends with the error, and so does REPAIR of
 * an old disk that does not take the sector of the bootblock back.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"
#include "pfs3disk.h"

typedef uint8_t uint8; typedef uint16_t uint16; typedef uint32_t uint32; typedef int32_t int32; typedef int error_t;
enum { e_none, e_fatal_error, e_out_of_memory, e_repartition, e_options_error, e_write_error, e_rbl_not_found, e_aborted, e_syntax_error, e_read_error };
enum mode { check = 0, info, build, repair };	/* doctor.h */
#define BOOTBLOCK 0
#define ROOTBLOCK 2
#define MAXRESBLOCKSIZE 4096
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define FIRST 3000

/* GetRootBlock() allocates MAXRESBLOCKSIZE for the rootblock */
static union { rootblock_t r; uint8 b[MAXRESBLOCKSIZE]; } buf;
#define root buf.r
static rootblock_t *rbl = &buf.r;
static enum mode mode = repair;
static char bericht[256];
static bool aborting;
static struct { bool verbose, info; } ss;
static int reads, writes, errors, fixes, namelen = 2;
static error_t writefails;
static uint32 rootat, rootattype = ID_PFS_DISK, bmat, rootopts;
static rootblock_t ondisk;		/* the rootblock on the disk, when it has a disktype */
static uint32 rootsector = ROOTBLOCK + FIRST;	/* and its sector */
static bool reaches, lastbad;	/* the disk reaches the end of the volume; its last block cannot be read */
static uint32 asked;			/* the end a way to the disk was looked for */
static void showmsg(char *t, ...) { (void)t; }
static void status(int l, char *t, long m) { (void)l; (void)t; (void)m; }
static void progress(int l, long p) { (void)l; (void)p; }
static int askuser(char *t, char *o, char *c) { (void)t; (void)o; (void)c; return 0; }
typedef struct {
	uint32 blocksize, blocklogshift, rescluster, disksize, fulldisksizenative, firstblock, oldsize;
	char diskname[34], behind[256];
	void (*showmsg)(char *, ...); void (*status)(int, char *, long); void (*progress)(int, long); int (*askuser)(char *, char *, char *);
	uint32 blockshift, firstblocknative, lastblocknative, lastblock, lastreserved, disksizenative;
	bool repartitioned;
	struct dosenvec { uint32 de_SizeBlock, de_Surfaces, de_BlocksPerTrack, de_LowCyl, de_HighCyl; } *dosenvec;
	error_t (*getrawblocks)(uint8 *, int32, uint32);
} volume_t;
static uint8 dma[MAXRESBLOCKSIZE], *detectbuf = dma;	/* the only memory the device can read into */
static error_t getraw(uint8 *data, int32 n, uint32 nr) { (void)n; (void)nr; return lastbad || data != dma ? e_read_error : e_none; }
static struct dosenvec env = { 128, 1, 1, FIRST, FIRST + 999 };
static volume_t volume = { 512, 0, 0, 0, 0, FIRST, 0, "", "", showmsg, status, progress, askuser, .dosenvec = &env, .getrawblocks = getraw };
static void enterblock(uint32 nr) { (void)nr; }
static void exitblock(void) { }
#define CACHELINESIZE(n) (n)
#define InitCache(l, n, b) e_none
static BOOL SetAccessmode(uint8 *buffer) { memset(buffer, 0xEE, MAXRESBLOCKSIZE); asked = volume.lastblocknative; return reaches && buffer == dma; }
#define RequestMountFile()
static int builds;
static error_t BuildRootBlock_hub(void) { builds++; return e_none; }
#define pfscalloc calloc
#define pfsfree free
static uint32 badsector = ~0u, wblock, wbytes, wtype;	/* one that cannot be read; the last write */
static error_t c_GetBlock(uint8 *data, uint32 nr, uint32 bytes)
{
	rootblock_t *r = (rootblock_t *)data;

	if (++reads > 4096)
		return e_fatal_error;	/* the search does not end */
	if (nr == badsector)
		return e_read_error;
	memset(data, 0, bytes);
	if (nr << volume.blocklogshift == rootsector && ondisk.disktype)
		*r = ondisk;
	if (nr == rootat)
	{
		r->disktype = rootattype;
		r->options = MODE_HARDDISK | MODE_SPLITTED_ANODES | MODE_DIR_EXTENSION | rootopts;
	}
	if (nr == bmat)
		((bitmapblock_t *)data)->id = BMBLKID;
	return e_none;
}
static error_t c_WriteBlock(uint8 *data, uint32 nr, uint32 bytes) { wblock = nr; wbytes = bytes; wtype = *(uint32 *)data; writes++; return writefails; }
static bool staysbad;			/* an old disk: a bad sector does not come back */
static bool c_ClearBlock(uint32 nr, uint32 bytes) { return nr != badsector || (bytes == volume.blocksize && !staysbad); }
/* a block of 1024 bytes has the rootblock and the reserved bitmap; front: the bitmap cannot be read, else the rootblock */
static uint32 front;
static uint32 c_GetFront(uint8 *data, uint32 nr)
{
	memset(data, 0, volume.blocksize);
	if (volume.blocksize > 512 && front)
		*(rootblock_t *)data = ondisk;
	if (volume.blocksize > 512 && !front)
		((bitmapblock_t *)(data + 512))->id = BMBLKID;
	return front;
}
static void adderror(char *t, ...) { (void)t; errors++; }
static bool silent;				/* the last one had no text: CHECK would end with "All errors repaired" */
static void fixederror(char *t, ...) { silent = !t; fixes++; }
bool IsRootBlock(rootblock_t *r);

static void ShowDiskOptions(void) { }
#include "gen/SetBlocksize.c"
#include "gen/SearchFileSystem.c"
#include "gen/vol_SearchFileSystem.c"
#include "gen/IsRootBlock.c"
#include "gen/SizeFits.c"
#include "gen/FormatResblocksize.c"
#include "gen/Repartition.c"
#include "gen/CheckRootBlock.c"
#include "gen/BitmapBehind.c"
#include "gen/RepairRootType.c"
#include "gen/GetRootBlock.c"
#include "gen/RepairBootBlock.c"

/* INFO of a partition, with a PFS rootblock or without one */
static error_t getinfo(bool pfs, uint32 options)
{
	rbl = NULL;		/* GetRootBlock() frees the one before */
	ondisk.disktype = 0;
	rootat = pfs ? ROOTBLOCK + FIRST : 0;
	rootopts = options;
	volume.disksize = volume.rescluster = 0;
	ss.info = true;
	mode = info;
	reads = 0;
	return GetRootBlock();
}

/* the rootblock at its place, a reserved bitmap in the block behind it if bm */
static void roottype(enum mode m, uint32 disktype, uint32 options, uint16 resblksize, bool bm)
{
	memset(&buf, 0, sizeof(buf));
	root.disktype = disktype;
	root.options = options;
	root.reserved_blksize = resblksize;
	rootat = 0;
	bmat = bm ? ROOTBLOCK + 1 + FIRST : 0;
	mode = m;
	reads = writes = errors = fixes = 0;
	RepairRootType();
}

static uint32 search(uint32 at)
{
	rootat = at;
	reads = 0;
	volume.rescluster = 0;	/* as OpenVolume() leaves it */
	return vol_SearchFileSystem();
}

/* a 512 byte block volume of the given size as format leaves it */
static void format(uint32 size, uint32 options)
{
	memset(&buf, 0, sizeof(buf));
	root.disktype = ID_PFS_DISK;
	root.options = options | MODE_SIZEFIELD;
	root.diskname[0] = namelen; memset(&root.diskname[1], 'n', DNSIZE - 1);
	root.reserved_blksize = 1024;
	root.disksize = size;
	root.lastreserved = size / 25;
	root.alwaysfree = (size - root.lastreserved - 1) / 20;
}

/* it lies in a partition of 'part' blocks */
static void partition(enum mode m, uint32 part)
{
	volume.firstblocknative = volume.firstblock;
	volume.disksize = volume.fulldisksizenative = part;
	volume.lastblock = volume.lastblocknative = volume.firstblock + part - 1;
	volume.repartitioned = false;
	env.de_LowCyl = volume.firstblock;
	env.de_HighCyl = volume.lastblock;
	rootsector = ROOTBLOCK + volume.firstblock;
	ondisk = root;
	mode = m;
	writes = errors = fixes = asked = reads = 0;
}

static error_t inpart(enum mode m, uint32 part)
{
	partition(m, part);
	return CheckRootBlock();
}

static error_t rootcheck(enum mode m, uint32 size, uint32 options)
{
	format(size, options);
	return inpart(m, size);
}

int main(void)
{
	uint32 big = MAXSMALLDISK + 1, opt = MODE_HARDDISK | MODE_SPLITTED_ANODES | MODE_DIR_EXTENSION;
	error_t e;

	CHECK(!search(0) && reads == 2048, "no rootblock: the search ends after 2048 blocks (reads %d)", reads);
	CHECK(search(FIRST + 3) == FIRST + 3 && reads == 1024 + 4, "misplaced rootblock on an odd block found (reads %d)", reads);
	volume.firstblock = 0x80000000UL + FIRST;
	CHECK(!search(ROOTBLOCK) && reads == 2048, "a partition behind 1 TiB: not the rootblock of the first one (reads %d)", reads);
	CHECK(search(volume.firstblock + 3) == volume.firstblock + 3, "but its own (reads %d)", reads);
	volume.firstblock = FIRST;

	e = rootcheck(repair, big, opt);
	CHECK(!e && (root.options & MODE_SUPERINDEX) && writes == 1 && fixes == 1,
		  "REPAIR sets superindex mode over MAXSMALLDISK and writes the rootblock (e %d, options %x, writes %d, fixes %d)",
		  e, root.options, writes, fixes);

	e = rootcheck(check, big, opt);
	CHECK(!e && (root.options & MODE_SUPERINDEX) && !writes && errors == 1,
		  "CHECK reports it, the bit set only in memory (e %d, options %x, writes %d, errors %d)",
		  e, root.options, writes, errors);

	e = rootcheck(repair, MAXSMALLDISK, opt);
	CHECK(!e && !(root.options & MODE_SUPERINDEX) && !writes && !fixes && !errors,
		  "MAXSMALLDISK without superindex kept (options %x, writes %d)", root.options, writes);

	e = rootcheck(repair, big, opt | MODE_SUPERINDEX);
	CHECK(!e && !writes && !fixes && !errors, "superindex mode set: nothing to do (writes %d)", writes);

	/* the bit set on a volume with the small index goes (0). Not on a larger one (1), one of PFS\2 (2), or without a number where that index begins (3). One without the bit is right (4) */
	for (int i = 0; i < 5; i++)
	{
		uint32 size = MAXSMALLDISK + (i == 1);

		format(size, opt | (i < 4 ? MODE_SUPERINDEX : 0));
		root.idx.small.indexblocks[0] = i == 3 ? 0 : 100;
		if (i == 2)
			root.disktype = ID_PFS2_DISK;
		e = inpart(repair, size);
		CHECK(!e && !(root.options & MODE_SUPERINDEX) == (i % 4 == 0) && writes == !i && fixes == !i && !errors && !silent, "superindex mode of a small volume (%d): error %d, options %x, writes %d, fixes %d", i, e, root.options, writes, fixes);
	}

	/* blocks of two sectors: the reserved blocks have the size for the sectors of the partition, so a new volume is right */
	for (int i = 0; i < 2; i++)
	{
		format(MAXDISKSIZE1K / 2 + 4, opt | MODE_SUPERINDEX);
		root.disktype = ID_PFS2_DISK; root.disksize = MAXDISKSIZE1K + 8;
		root.reserved_blksize = i ? 1024 : 2048;
		volume.blocklogshift = 1; volume.blocksize = 1024;
		partition(repair, MAXDISKSIZE1K / 2 + 4);
		volume.fulldisksizenative = MAXDISKSIZE1K + 8;
		e = CheckRootBlock();
		CHECK(e == (i ? e_options_error : e_none) && errors == i && !writes && (i || volume.rescluster == 2), "a volume of %u sectors with blocks of 1024 bytes, reserved blocks of %d: error %d, %d errors, %d writes",
			  volume.fulldisksizenative, root.reserved_blksize, e, errors, writes);
	}
	volume.blocklogshift = 0; volume.blocksize = 512;

	/* the name is a length byte and up to 31 characters */
	namelen = 31;
	e = rootcheck(check, MAXSMALLDISK, opt);
	CHECK(!e && !errors && strlen(volume.diskname) == 31, "name of 31 characters: taken whole (%u, errors %d)", (unsigned)strlen(volume.diskname), errors);
	namelen = 200; memset(volume.behind, 0x55, sizeof(volume.behind));
	e = rootcheck(check, MAXSMALLDISK, opt);
	CHECK(!e && errors == 1 && !writes && volume.behind[0] == 0x55 && volume.behind[180] == 0x55,
		  "name length of 200: CHECK reports it and stays inside its buffer (errors %d)", errors);
	e = rootcheck(repair, MAXSMALLDISK, opt);
	CHECK(!e && fixes == 1 && writes == 1 && root.diskname[0] == 6 && !strcmp(volume.diskname, "doctor"), "REPAIR gives the volume a name (%s, writes %d)", volume.diskname, writes);

	/* a fixed field does not hide that the size names another partition; a failed write ends the check */
	format(MAXSMALLDISK, opt);
	e = inpart(repair, MAXSMALLDISK + 1000);
	CHECK(e == e_repartition && writes == 1, "wrong size and a field to fix: both are handled (error %d, writes %d)", e, writes);
	writefails = e_fatal_error;
	e = rootcheck(repair, MAXSMALLDISK, opt);
	CHECK(e == e_write_error, "rootblock that cannot be written: the error is returned (%d)", e);
	writefails = e_none; namelen = 2;

	/* a reserved area over half of the volume leaves a small free twentieth: right as it is, a damaged one is told */
	for (int i = 0; i < 2; i++)
	{
		format(100000, opt);
		root.lastreserved = 60001;
		root.alwaysfree = i ? 100 : (100000 - 60001 - 1) / 20;
		e = inpart(check, 100000);
		CHECK(!e && fixes == i && !errors, "reserved area over half of the volume (%d): error %d, %d fixes", i, e, fixes);
	}

	/* the partition got another size than the healthy volume in it */
	reaches = true;
	format(100000, opt);
	e = inpart(check, 60000);
	CHECK(e == e_repartition && !writes && errors == 1 && volume.disksize == 100000, "smaller partition: CHECK goes on with the volume (error %d, size %u)", e, volume.disksize);
	e = inpart(repair, 60000);
	CHECK(e == e_repartition && !writes && root.disksize == 100000 && volume.disksize == 100000 && volume.fulldisksizenative == 100000 &&
		  volume.lastblock == FIRST + 99999 && volume.repartitioned && asked == FIRST + 99999,
		  "smaller partition: REPAIR leaves the volume its size and looks for a way to its end (error %d, size %u, end %u)", e, root.disksize, asked);
	for (int i = 0; i < 2; i++)
	{
		reaches = i; lastbad = i;
		format(100000, opt);
		e = inpart(repair, 60000);
		CHECK(!e && writes == 1 && root.disksize == 60000 && volume.disksize == 60000 && volume.lastblock == FIRST + 59999 && !volume.repartitioned && volume.oldsize == 100000,
			  "a disk that ends before the volume (%d): it gets the size of the partition (error %d, size %u, last block %u, before %u)", i, e, root.disksize, volume.lastblock, volume.oldsize);
		volume.oldsize = 0;
	}
	reaches = lastbad = false;
	/* the same with blocks of two sectors: the size from before is in blocks */
	format(100000, opt);
	root.disksize = 2 * 100000;
	partition(repair, 60000);
	volume.fulldisksizenative = 2 * 60000;
	volume.blocklogshift = 1;
	e = CheckRootBlock();
	CHECK(!e && root.disksize == 2 * 60000 && volume.disksize == 60000 && volume.oldsize == 100000, "blocks of two sectors: error %d, size %u, before %u", e, root.disksize, volume.oldsize);
	volume.blocklogshift = volume.oldsize = 0;
	format(MAXSMALLDISK, opt);
	e = inpart(repair, 2 * MAXSMALLDISK);
	CHECK(e == e_repartition && !writes && !fixes && !(root.options & MODE_SUPERINDEX) && root.disksize == MAXSMALLDISK && !asked,
		  "partition larger than 5 GB: a volume with the small index keeps it (error %d, options %x, size %u)", e, root.options, root.disksize);
	format(100000, opt);
	root.disksize ^= 1 << 20;
	e = inpart(repair, 100000);
	CHECK(!e && writes == 1 && root.disksize == 100000 && !volume.oldsize, "damaged size field: REPAIR sets it (error %d, size %u)", e, root.disksize);
	/* any one bit of it, on a disk that reaches further; also of a volume whose free twentieth pfsdoctor set. With the lowest bits both sizes fit: the volume does not get smaller */
	reaches = true;
	for (int i = 0; i < 96; i++)
	{
		uint32 size = i < 48 ? 100000 : 100031;

		format(size, opt);
		if (i % 48 > 23)
			root.alwaysfree = size / 20;
		root.disksize ^= 1 << i % 24;
		e = inpart(repair, size);
		CHECK(!e ? root.disksize == size && volume.disksize == size : i % 24 < 6 && root.disksize > size, "bit %d of the size field %u damaged: error %d, size %u", i % 24, size, e, root.disksize);
	}
	/* the partition ends behind sector 2^32, only 100000 blocks of it are usable: its whole size is right (0), one bit damaged (1) or cut (2) it gets that */
	for (int i = 0; i < 3; i++)
	{
		format(100000, opt);
		root.disksize = i == 2 ? 100000 : 130000 ^ i << 12;
		partition(repair, 100000);
		volume.fulldisksizenative = 130000;
		e = CheckRootBlock();
		CHECK(!e && writes == !!i && root.disksize == 130000 && volume.disksize == 100000, "end behind 2^32 (%d): error %d, size %u, %u blocks, %d writes", i, e, root.disksize, volume.disksize, writes);
	}
	/* a volume 100 blocks smaller than its partition keeps its size, also when neither fits. So does one 10 blocks larger, where both do */
	for (int i = 0; i < 3; i++)
	{
		format(100000, opt);
		root.alwaysfree += i % 2 * 200;
		e = inpart(repair, i < 2 ? 100100 : 99990);
		CHECK(e == e_repartition && !writes && volume.disksize == 100000, "partition of another size (%d): error %d, size %u", i, e, volume.disksize);
	}
	/* the same for a volume of 130000 blocks that ends behind sector 2^32, 100000 are usable: partitions of 60000 and of 128000 */
	volume.firstblock = 0xFFFFFFFFU - 100000;
	for (int i = 0; i < 2; i++)
	{
		format(100000, opt);
		root.disksize = 130000;
		partition(repair, i ? 100000 : 60000);
		volume.fulldisksizenative = i ? 128000 : 60000;
		e = CheckRootBlock();
		CHECK(e == e_repartition && !writes && root.disksize == 130000 && volume.fulldisksizenative == 130000 && volume.disksize == 100000 && volume.lastblock == 0xFFFFFFFEU,
			  "a volume over sector 2^32 in another partition (%d): error %d, %d writes, %u of %u blocks, last %u", i, e, writes, volume.disksize, volume.fulldisksizenative, volume.lastblock);
	}
	/* and with blocks of 1024 bytes: the sectors in front of 2^32 count, two in a block */
	volume.firstblocknative = 0xFFFFFFFFU - 200000; volume.firstblock = volume.firstblocknative / 2;
	format(100000, opt);
	CHECK(SizeFits(&root, 260000, 1), "a volume of 130000 blocks of 1024 bytes over sector 2^32: 100000 are usable");
	volume.firstblock = FIRST;
	reaches = false;

	/* behind the end of the partition is another one, on a disk without RDB nothing */
	reaches = true;
	format(100000, opt);
	e = inpart(repair, root.lastreserved);
	CHECK(e == e_options_error && !writes, "reserved area behind the end of the partition: nothing is written (error %d, writes %d)", e, writes);
	volume.firstblock = 0;
	e = inpart(repair, root.lastreserved);
	CHECK(e == e_repartition && !writes && volume.disksize == 100000, "the same from block 0 on, no RDB: the volume is taken (error %d, size %u)", e, volume.disksize);
	volume.firstblock = FIRST;
	partition(repair, 1000);

	roottype(repair, ID_PFS2_DISK, 0x7fd, 1024, false);
	CHECK(root.options == 0x7ff && !reads && writes == 1 && fixes == 1 && IsRootBlock(rbl),
		  "REPAIR completes the option bits of a PFS rootblock and writes it (options %x, writes %d)", root.options, writes);
	roottype(check, ID_PFS_DISK, 0x7f8, 1024, true);
	CHECK(root.options == 0x7ff && !writes && errors == 1,
		  "CHECK reports missing option bits, set only in memory (options %x, writes %d, errors %d)", root.options, writes, errors);
	roottype(repair, 0, 0x7f8, 1024, true);
	CHECK(!root.disktype && root.options == 0x7f8 && !reads && !writes && !fixes && !errors,
		  "neither a PFS disktype nor the option bits: left alone, nothing read (options %x, reads %d)", root.options, reads);
	roottype(repair, ID_PFS_DISK, 0x7ff, 1024, true);
	CHECK(!reads && !writes && !fixes && !errors, "disktype and option bits there: nothing to do (reads %d, writes %d)", reads, writes);

	roottype(repair, 0, 0x7ff, 1024, true);
	CHECK(root.disktype == ID_PFS_DISK && reads == 1 && writes == 1 && fixes == 1 && IsRootBlock(rbl),
		  "REPAIR gives a rootblock with the option bits and the reserved bitmap behind it PFS\\1 (disktype %x, reads %d, writes %d)",
		  root.disktype, reads, writes);
	roottype(check, 0x41465301, 0x7ff, 1024, true);
	CHECK(root.disktype == ID_PFS_DISK && !writes && errors == 1,
		  "CHECK reports a foreign disktype, restored only in memory (disktype %x, writes %d, errors %d)", root.disktype, writes, errors);
	roottype(repair, 0, 0x7ff, 2048, true);
	CHECK(root.disktype == ID_PFS2_DISK, "reserved blocks over 1024 bytes: PFS\\2 (disktype %x)", root.disktype);
	roottype(repair, 0, 0x7ff | MODE_LARGEFILE, 1024, true);
	CHECK(root.disktype == ID_PFS2_DISK, "large file mode: PFS\\2 (disktype %x)", root.disktype);
	roottype(repair, 0, 0x7ff, 1024, false);
	CHECK(!root.disktype && reads == 1 && !writes && !fixes && !errors,
		  "no reserved bitmap behind it: left alone (disktype %x, writes %d)", root.disktype, writes);

	volume.blocksize = 1024; volume.blocklogshift = 1;
	roottype(repair, 0, 0x7ff, 1024, false);
	((bitmapblock_t *)(rbl + 1))->id = BMBLKID;
	reads = writes = fixes = 0;
	RepairRootType();
	CHECK(root.disktype == ID_PFS2_DISK && !reads && writes == 1,
		  "1024 byte blocks: PFS\\2, the bitmap read with the rootblock (disktype %x, reads %d)", root.disktype, reads);
	volume.blocksize = 512; volume.blocklogshift = 0;

	e = getinfo(false, 0);
	CHECK(e == e_rbl_not_found && reads == 4 && !volume.blocklogshift && volume.blocksize == 512 && volume.firstblock == FIRST,
		  "INFO of a partition without PFS: each block size tried, the end (error %d, reads %d, blocks of %u)", e, reads, volume.blocksize);
	e = getinfo(true, 0);
	CHECK(!e && volume.rescluster == 2 && rbl->reserved_blksize == 1024, "INFO goes on with a wrong field (error %d, reserved blocks of %d)", e, rbl->reserved_blksize);
	e = getinfo(true, 0x40000000);
	CHECK(e == e_options_error, "INFO of a rootblock with unknown options: the end (error %d)", e);

	/* the whole way: read, redefined, read again */
	ss.info = false; rootat = 0; rbl = NULL;
	format(100000, opt);
	partition(repair, 60000);
	e = GetRootBlock();
	CHECK(!e && volume.disksize == 100000 && !writes && reads < 20, "smaller partition: GetRootBlock ends with the volume redefined (error %d, size %u, reads %d)", e, volume.disksize, reads);

	/* the partition has another block size than the volume */
	rbl = NULL;
	format(100000, opt);
	root.disksize <<= 1;		/* blocks of 1024 bytes */
	partition(repair, 200000);
	rootsector = FIRST + (ROOTBLOCK << 1);
	e = GetRootBlock();
	CHECK(!e && !writes && errors == 1 && volume.blocksize == 1024 && volume.blocklogshift == 1 && volume.blockshift == 10 &&
		  volume.firstblock == FIRST / 2 && volume.disksize == 100000 && volume.rescluster == 1,
		  "blocks of 1024 bytes, the RDB says 512: found, reported (error %d, blocks of %u, size %u, writes %d)", e, volume.blocksize, volume.disksize, writes);
	SetBlocksize(0);
	rootsector = FIRST + 100;
	CHECK(Repartition(FIRST + 100) == e_syntax_error && volume.firstblock == FIRST, "the same misplaced: refused, the volume as before (first %u)", volume.firstblock);

	rbl = NULL;
	format(100000, opt);
	partition(repair, 100000);
	SetBlocksize(1);
	e = GetRootBlock();
	CHECK(!e && !writes && !errors && volume.blocksize == 512 && !volume.blocklogshift && volume.firstblock == FIRST && volume.disksize == 100000,
		  "blocks of 512 bytes, the RDB says 1024: found, no error (error %d, errors %d, blocks of %u)", e, errors, volume.blocksize);

	/* one sector cannot be read: the rootblock, with the reserved bitmap behind it or without one */
	badsector = FIRST + ROOTBLOCK;
	for (int i = 0; i < 3; i++)
	{
		mode = i == 2 ? check : repair;
		bmat = i == 1 ? 0 : FIRST + ROOTBLOCK + 1;
		builds = reads = 0;
		rbl = NULL;
		e = GetRootBlock();
		CHECK(i ? e == e_read_error && !builds : !e && builds == 1 && reads == 2, "rootblock unreadable (%s): %s (error %d, %d reads)",
			  i == 2 ? "CHECK" : i ? "no bitmap behind it" : "its bitmap behind it", builds ? "built" : "not built", e, reads);
	}

	/* blocks of 1024 bytes */
	for (int i = 0; i < 5; i++)
	{
		static const struct { const char *what; enum mode m; uint32 front; bool stays; uint32 type; error_t e; int builds; } b[] = {
			{ "the bitmap behind the rootblock", repair, 512, false, ID_PFS_DISK, e_none, 0 },
			{ "the bitmap, CHECK", check, 512, false, ID_PFS_DISK, e_read_error, 0 },
			{ "the bitmap, on an old disk", repair, 512, true, ID_PFS_DISK, e_write_error, 0 },
			{ "what is behind another block", repair, 512, false, 0, e_read_error, 0 },
			{ "the rootblock in front of its bitmap", repair, 0, false, ID_PFS_DISK, e_none, 1 },
		};

		badsector = ~0u;
		SetBlocksize(0);
		rbl = NULL;
		format(100000, opt);
		root.disksize <<= 1;
		partition(b[i].m, 200000);
		ondisk.disktype = b[i].type;
		SetBlocksize(1);
		badsector = volume.firstblock + ROOTBLOCK; front = b[i].front; staysbad = b[i].stays; bmat = builds = 0;
		e = GetRootBlock();
		CHECK(e == b[i].e && builds == b[i].builds && fixes == (i == 0) && (i || (IsRootBlock(rbl) && volume.disksize == 100000)),
			"blocks of 1024 bytes, unreadable is %s: error %d, built %d, fixes %d", b[i].what, e, builds, fixes);
	}
	SetBlocksize(0);

	/* a bootblock: rootat gives a block the disktype boot, rtype is that of the rootblock */
	rbl = &buf.r;
	for (int i = 0; i < 12; i++)
	{
		static const struct { const char *what; enum mode m; uint32 bad, pfs; bool ok; int writes; bool stays; uint32 rtype, boot; } b[] = {
			{ "the first unreadable, REPAIR", repair, FIRST, 0, true, 1 },
			{ "the first unreadable, CHECK", check, FIRST, 0, false, 0 },
			{ "the first unreadable, REPAIR of an old disk", repair, FIRST, 0, false, 0, true },
			{ "the second unreadable", repair, FIRST + 1, FIRST, true, 0 },
			{ "wrong ID, REPAIR", repair, ~0u, 0, true, 1 },
			{ "wrong ID, CHECK", check, ~0u, 0, true, 0 },
			{ "PFS\\1 with indexed directories, REPAIR", repair, ~0u, FIRST, true, 0, false, ID_PFS3_DISK, ID_PFS_DISK },
			{ "PFS\\1 with indexed directories, CHECK", check, ~0u, FIRST, true, 0, false, ID_PFS3_DISK, ID_PFS_DISK },
			{ "PFS\\3 with indexed directories", repair, ~0u, FIRST, true, 0, false, ID_PFS3_DISK, ID_PFS3_DISK },
			{ "PFS\\3 without them, REPAIR", repair, ~0u, FIRST, true, 1, false, ID_PFS2_DISK, ID_PFS3_DISK },
			{ "wrong ID with indexed directories, REPAIR", repair, ~0u, FIRST, true, 1, false, ID_PFS3_DISK, 0x444F5301 },
			{ "wrong ID with indexed directories, CHECK", check, ~0u, FIRST, true, 0, false, ID_PFS3_DISK, 0x444F5301 },
		};

		mode = b[i].m; badsector = b[i].bad; rootat = b[i].pfs; bmat = 0; staysbad = b[i].stays;
		root.disktype = b[i].rtype ? b[i].rtype : ID_PFS_DISK; rootattype = b[i].boot ? b[i].boot : ID_PFS_DISK;
		writes = errors = 0; wblock = wbytes = wtype = 0;
		e = RepairBootBlock();
		CHECK(!e == b[i].ok && writes == b[i].writes && (!writes || (wblock == FIRST && wbytes == 512 && wtype == ID_PFS_DISK)) &&
			  (errors > 0) == ((b[i].m == check && b[i].boot != ID_PFS_DISK) || b[i].bad == FIRST),
			  "bootblock, %s: error %d, %d errors told, %d writes (block %u, %u bytes, type %x)", b[i].what, e, errors, writes, wblock, wbytes, wtype);
	}

	if (fails) { printf("pfsdoctor_rootsearch_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor ends the rootblock search, restores rootblock disktype and options and superindex mode\n");
	return 0;
}
