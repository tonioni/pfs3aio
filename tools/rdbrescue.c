/* rdbrescue: on a Windows PC, shows and repairs the Rigid Disk Block of the
 * Amiga partitions of a card that no longer boots. It goes back to an earlier
 * filesystem that pfsupdate left in the RDB, or keeps a partition from being
 * mounted at boot. Each repair is one write of one block, read back; undo puts
 * the block back.
 */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>

typedef unsigned short UWORD;
#define BLK 512
#define LONGS (BLK / 4)
#define SEGLONGS 123		/* load data longs in one LSEG block */
#define NONE 0xffffffff
#define CMD_READ 2
#define CMD_WRITE 3
#define RDB_LOCATION_LIMIT 16
#define IDNAME_RIGIDDISK 0x5244534B
#define IDNAME_PARTITION 0x50415254
#define IDNAME_FILESYSHEADER 0x46534844
#define IDNAME_LOADSEG 0x4C534547
#define HUNK_CODE 1001
#define HUNK_RELOC32 1004
#define HUNK_END 1010
#define HUNK_HEADER 1011
#define PBFF_BOOTABLE 1
#define PBFF_NOMOUNT 2
/* longs of the RDSK, FSHD and PART blocks */
#define RDB_BLOCKBYTES 4
#define RDB_PARTS 7
#define RDB_FSHD 8
#define RDB_HIGH 38
#define FHB_NEXT 4
#define FHB_DOSTYPE 8
#define FHB_VERSION 9
#define FHB_SEGS 18
#define PB_NEXT 4
#define PB_FLAGS 5
#define PB_NAME 36		/* byte offset of the BSTR */
#define MAXFS 32
#define MAXPART 16

enum { FS_DONE, FS_IOERR, FS_BADRDB, FS_NORDB, FS_ALREADY, FS_NOFS, FS_TWOFS };

static HANDLE disk;
static ULONGLONG base, count;	/* the partition, in blocks */

/* one block at byte offset off as it is on the disk */
static BOOL Raw(int write, ULONGLONG off, ULONG *buf)
{
	LARGE_INTEGER o;
	DWORD n = 0;

	o.QuadPart = off;
	return SetFilePointerEx(disk, o, NULL, FILE_BEGIN) &&
		(write ? WriteFile(disk, buf, BLK, &n, NULL) && FlushFileBuffers(disk) : ReadFile(disk, buf, BLK, &n, NULL)) &&
		n == BLK;
}

/* a block of the partition, in host order longs */
static BOOL DoBlk(UWORD cmd, ULONG blk, ULONG *buf)
{
	static ULONG t[LONGS] __attribute__((aligned(4096)));
	int i;

	if (blk >= count)
		return FALSE;
	for (i = 0; cmd == CMD_WRITE && i < LONGS; i++)
		t[i] = __builtin_bswap32(buf[i]);
	if (!Raw(cmd == CMD_WRITE, (base + blk) * BLK, t))
		return FALSE;
	for (i = 0; cmd == CMD_READ && i < LONGS; i++)
		buf[i] = __builtin_bswap32(t[i]);
	return TRUE;
}

#include "rdbblk.c"

static ULONG rdsk[LONGS], at, high, *data;
static struct fs { ULONG blk, dostype, ver, next, prev; int chain, loads; } fs[MAXFS];
static struct part { ULONG blk, flags; char name[32]; } part[MAXPART];
static int nfs, npart, whole;
static LONG partr;
static ULONGLONG disksize;	/* blocks of the open disk */
static char undopath[MAX_PATH];	/* rdbrescue.undo next to rdbrescue.exe */
static FILE *undo;		/* open from the first write of a repair on */
#define UNDOREC (8 + 2 * BLK)	/* sector, the block before and after the write */

/* The sector and the block before and after the write go to the undo file
 * first, so that undo can put the block back after a power cut */
static BOOL Put(ULONG blk, ULONG *b, ULONG *chk)
{
	static ULONG old[LONGS];
	ULONGLONG sec = base + blk;

	if (!undo && (undo = fopen(undopath, "wb")) && fwrite(&disksize, 8, 1, undo) != 1)
	{
		fclose(undo);
		undo = NULL;
	}
	return undo && DoBlk(CMD_READ, blk, old) && fwrite(&sec, 8, 1, undo) && fwrite(old, BLK, 1, undo) &&
		fwrite(b, BLK, 1, undo) && !fflush(undo) && !_commit(_fileno(undo)) &&
		DoBlk(CMD_WRITE, blk, b) && DoBlk(CMD_READ, blk, chk) && !memcmp(b, chk, BLK);
}

static int Byte(ULONG *b, int i)
{
	return b[i >> 2] >> (24 - 8 * (i & 3)) & 0xff;
}

/* 2: the handler from blk loads in every RDB loader, 1: its LSEG chain is
 * whole but it has another form, 0: the chain is damaged or has a block
 * shorter than 123 longs before its last (brcm-sdhc copies 123 of each) */
static int Loads(ULONG blk, ULONG *b)
{
	ULONG n = 0, k, *p;

	for (k = 0; blk != NONE; blk = b[4], k++)
	{
		if (Get(blk, k, high, IDNAME_LOADSEG, b) || b[1] < 5 || (b[4] != NONE && b[1] != LONGS) ||
			!(p = realloc(data, (n + SEGLONGS) * 4)))
			return 0;
		data = p;
		memcpy(data + n, b + 5, (b[1] - 5) * 4);
		n += b[1] - 5;
	}
	return Form(data, n) ? 2 : 1;
}

static void Add(ULONG blk, ULONG *b, ULONG prev, int chain)
{
	struct fs *f = &fs[nfs++];

	f->blk = blk;
	f->dostype = b[FHB_DOSTYPE];
	f->ver = b[FHB_VERSION];
	f->next = b[FHB_NEXT];
	f->prev = prev;
	f->chain = chain;
	f->loads = Loads(b[FHB_SEGS], b);
}

static int Known(ULONG blk)
{
	int i;

	for (i = 0; i < nfs && fs[i].blk != blk; i++)
		;
	return i < nfs;
}

/* The RDB of the partition: RDSK, the filesystems of its chain, the other
 * FSHD blocks up to the high block (where pfsupdate leaves the earlier ones)
 * and the PART blocks, whose state goes to partr */
static LONG Scan(ULONG *b)
{
	ULONG cur, p, k;
	LONG r;

	nfs = npart = 0;
	for (at = 0; ; at++)
	{
		if (at == RDB_LOCATION_LIMIT)
			return FS_NORDB;
		if (!DoBlk(CMD_READ, at, rdsk))
			return FS_IOERR;
		if (Valid(rdsk, IDNAME_RIGIDDISK))
			break;
	}
	high = rdsk[RDB_HIGH];
	if (rdsk[RDB_BLOCKBYTES] != BLK || high < at || high >= count)
		return FS_NORDB;
	for (cur = rdsk[RDB_FSHD], p = NONE, k = 0; cur != NONE; p = cur, cur = fs[nfs - 1].next, k++)
	{
		if (nfs == MAXFS)
			return FS_BADRDB;
		if ((r = Get(cur, k, high, IDNAME_FILESYSHEADER, b)))
			return r;
		Add(cur, b, p, 1);
	}
	for (cur = at + 1; cur <= high && nfs < MAXFS; cur++)
		if (!Known(cur) && DoBlk(CMD_READ, cur, b) && Valid(b, IDNAME_FILESYSHEADER))
			Add(cur, b, NONE, 0);
	for (cur = rdsk[RDB_PARTS], k = 0, partr = FS_DONE; cur != NONE; cur = b[PB_NEXT], k++)
	{
		if ((partr = Get(cur, k, high, IDNAME_PARTITION, b)) || (npart == MAXPART && (partr = FS_BADRDB)))
			break;
		part[npart].blk = cur;
		part[npart].flags = b[PB_FLAGS];
		for (p = 0; p < Byte(b, PB_NAME) && p < sizeof(part->name) - 1; p++)
			part[npart].name[p] = Byte(b, PB_NAME + 1 + p);
		part[npart++].name[p] = 0;
	}
	return FS_DONE;
}

/* The filesystem to go back to from f of the chain, the only one of its
 * DosType there: the same DosType and next FSHD, loads everywhere, and
 * version ver or with 0 the nearest below f in the RDB of another version
 * (of the same one only when f does not load) */
static struct fs *Earlier(struct fs *f, ULONG ver)
{
	struct fs *c = NULL;
	int i;

	for (i = 0; i < nfs; i++)
		if (fs[i].dostype == f->dostype && fs[i].next == f->next && fs[i].loads == 2 &&
			(ver ? fs[i].ver == ver : fs[i].blk < f->blk && (fs[i].ver != f->ver || f->loads != 2)) &&
			(!c || fs[i].blk > c->blk))
			c = &fs[i];
	return c;
}

/* One write puts c into the chain instead of f: RDSK, or the FSHD before f */
static LONG Switch(struct fs *f, struct fs *c, ULONG *b, ULONG *chk)
{
	if (f->prev == NONE)
	{
		rdsk[RDB_FSHD] = c->blk;
		SetSum(rdsk);
		return Put(at, rdsk, chk) ? FS_DONE : FS_IOERR;
	}
	if (Get(f->prev, 0, high, IDNAME_FILESYSHEADER, b) || b[FHB_NEXT] != f->blk)
		return FS_BADRDB;
	b[FHB_NEXT] = c->blk;
	SetSum(b);
	return Put(f->prev, b, chk) ? FS_DONE : FS_IOERR;
}

/* Goes back from f of the chain to version ver, or with 0 to the earlier one
 * in the RDB, which goes to *c; not with two of its DosType in the chain */
static LONG Restore(struct fs *f, ULONG ver, struct fs **c, ULONG *b, ULONG *chk)
{
	int i, k;

	for (i = k = 0; i < nfs; i++)
		k += fs[i].chain && fs[i].dostype == f->dostype;
	if (k > 1)
		return FS_TWOFS;
	if (ver && ver == f->ver)
		return FS_ALREADY;
	if (!(*c = Earlier(f, ver)))
		return FS_NOFS;
	return Switch(f, *c, b, chk);
}

/* Sets or clears PBFF_NOMOUNT of a PART block: one write */
static LONG Mount(struct part *p, int on, ULONG *b, ULONG *chk)
{
	if (Get(p->blk, 0, high, IDNAME_PARTITION, b))
		return FS_BADRDB;
	if (((b[PB_FLAGS] & PBFF_NOMOUNT) == 0) == on)
		return FS_ALREADY;
	b[PB_FLAGS] ^= PBFF_NOMOUNT;
	SetSum(b);
	return Put(p->blk, b, chk) ? FS_DONE : FS_IOERR;
}

/* ---- Windows: disks, text ------------------------------------------------- */

static const char *const msg[] = {
	"done, active after the Amiga restarts",
	"read or write error",
	"the RDB is damaged",
	"no RDB",
	"already so",
	"no PFS filesystem in the RDB",
	"two active filesystems of this type",
};

static char *Type(ULONG d)
{
	static char s[16];

	sprintf(s, "%c%c%c\\%lu", (int)(d >> 24 & 0xff), (int)(d >> 16 & 0xff), (int)(d >> 8 & 0xff), d & 0xff);
	return s;
}

static int IsPFS(ULONG d)
{
	return (d >> 8) == 0x504653 || (d >> 8) == 0x504453;	/* 'PFS', 'PDS' */
}

static const char *Unopened(void)
{
	return GetLastError() == ERROR_ACCESS_DENIED ? "access denied, run rdbrescue as administrator" :
		"cannot open, or a sector is not 512 bytes";
}

/* Opens a disk number or an image file; its size in blocks, 0 on failure */
static ULONGLONG Open(const char *name, int write, char *path)
{
	DISK_GEOMETRY_EX g;
	LARGE_INTEGER s;
	DWORD n, flags = 0;
	int drive = *name && !name[strspn(name, "0123456789")];

	snprintf(path, MAX_PATH, drive ? "\\\\.\\PhysicalDrive%s" : "%s", name);
	if (drive)
		flags = FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH;
	disk = CreateFileA(path, GENERIC_READ | (write ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE,
		NULL, OPEN_EXISTING, flags, NULL);
	if (disk == INVALID_HANDLE_VALUE)
		return 0;
	if (drive ? DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, &g, sizeof(g), &n, NULL) &&
		g.Geometry.BytesPerSector == BLK && (s.QuadPart = g.DiskSize.QuadPart) : GetFileSizeEx(disk, &s))
		return s.QuadPart / BLK;
	CloseHandle(disk);
	SetLastError(ERROR_INVALID_DATA);
	return 0;
}

/* The Amiga partitions: MBR entries of type 0x76, else the whole disk (whole) */
static int Partitions(ULONGLONG size, ULONGLONG *start, ULONGLONG *len)
{
	static UCHAR m[BLK] __attribute__((aligned(4096)));
	ULONG lba, cnt;
	int i, n = 0;

	if (!Raw(0, 0, (ULONG *)m))
		return 0;
	for (i = 0; i < 4 && m[510] == 0x55 && m[511] == 0xaa; i++)
	{
		memcpy(&lba, m + 454 + 16 * i, 4);
		memcpy(&cnt, m + 458 + 16 * i, 4);
		if (m[450 + 16 * i] == 0x76 && cnt && lba + (ULONGLONG)cnt <= size)
		{
			start[n] = lba;
			len[n++] = cnt;
		}
	}
	if ((whole = !n))
	{
		start[0] = 0;
		len[0] = size;
		n = 1;
	}
	return n;
}

static void Show(const char *name)
{
	int i, j, twice;
	struct fs *c;

	for (i = 0; i < npart; i++)
		printf("    %-6s %s, %s\n", part[i].name, part[i].flags & PBFF_BOOTABLE ? "bootable" : "not bootable",
			part[i].flags & PBFF_NOMOUNT ? "NOT MOUNTED at boot" : "mounted at boot");
	if (partr)
		printf("    ! The partition list is damaged: the Amiga stops at boot.\n");
	for (i = 0; i < nfs; i++)
		printf("    %-6s %3lu.%-4lu block %-5lu %s%s\n", Type(fs[i].dostype), fs[i].ver >> 16, fs[i].ver & 0xffff,
			fs[i].blk, fs[i].loads == 2 ? "loads" : fs[i].loads ? "other form" : "DAMAGED", fs[i].chain ? ", active" : "");
	for (i = 0; i < nfs; i++)
	{
		if (!fs[i].chain)
			continue;
		for (j = twice = 0; j < nfs; j++)
			twice += fs[j].chain && fs[j].dostype == fs[i].dostype;
		if (!fs[i].loads)
			printf("    ! %s %lu.%lu is damaged: the Amiga hangs at boot.\n", Type(fs[i].dostype), fs[i].ver >> 16,
				fs[i].ver & 0xffff);
		if (twice > 1)
			printf("    ! Two active filesystems %s: an Amiga with Emu68 1.0 uses the last one.\n", Type(fs[i].dostype));
		else if (IsPFS(fs[i].dostype) && (c = Earlier(&fs[i], 0)))
			printf("    Back to %lu.%lu: rdbrescue restore %s\n", c->ver >> 16, c->ver & 0xffff, name);
	}
}

/* Lists the Amiga partitions of one disk; when told, also that it has none
 * or cannot be opened */
static int List(const char *name, int quiet, ULONG *b)
{
	char path[MAX_PATH];
	ULONGLONG size, start[4], len[4];
	int i, n, shown = 0;
	LONG r;

	if (!(size = Open(name, 0, path)))
	{
		if (!quiet)
			printf("%s: %s\n", path, Unopened());
		return GetLastError() == ERROR_ACCESS_DENIED ? -1 : 0;
	}
	n = Partitions(size, start, len);
	for (i = 0; i < n; i++)
	{
		base = start[i];
		count = len[i];
		if ((r = Scan(b)) == FS_NORDB && whole)
			continue;
		if (!shown++)
		{
			if (strcmp(name, path))
				printf("Disk %s (%.1f GB)\n", name, size * BLK / 1e9);
			else
				printf("%s\n", name);
		}
		printf("  Amiga partition from sector %lu", (ULONG)base);
		if (r)
			printf(": %s\n", msg[r]);
		else
		{
			printf(", RDB in block %lu\n", at);
			Show(name);
		}
	}
	if (!shown && !quiet)
		printf("Disk %s: no Amiga RDB\n", name);
	CloseHandle(disk);
	return shown;
}

/* restore, nomount or mount on every Amiga partition of a disk */
static int Repair(int cmd, const char *name, const char *arg, ULONG *b, ULONG *chk)
{
	char path[MAX_PATH], where[48];
	ULONGLONG size, start[4], len[4];
	ULONG ver = 0, v, m, done[MAXFS];
	int i, j, k, n, ndone, rc = 0, found = 0, hit = 0;
	struct fs *f, *c;
	FILE *t;
	LONG r;

	if (cmd == 'r' && arg && (sscanf(arg, "%lu.%lu", &v, &m) != 2 || !(ver = v << 16 | m)))
	{
		printf("%s: not a version like 19.2\n", arg);
		return 1;
	}
	if (!(t = fopen(undopath, "ab")))
	{
		printf("%s: cannot be written, so nothing is written\n", undopath);
		return 1;
	}
	fclose(t);
	if (!(disksize = size = Open(name, 1, path)))
	{
		printf("%s: %s\n", path, Unopened());
		return 1;
	}
	n = Partitions(size, start, len);
	for (i = 0; i < n; i++)
	{
		base = start[i];
		count = len[i];
		if ((r = Scan(b)) == FS_NORDB && whole)
			continue;
		found = 1;
		sprintf(where, "Amiga partition from sector %lu:", (ULONG)base);
		if (r)
		{
			printf("%s %s\n", where, msg[r]);
			rc = 1;
			continue;
		}
		if (cmd != 'r')
		{
			for (j = 0; j < npart && _stricmp(part[j].name, arg); j++)
				;
			if (j == npart)
				continue;
			hit = 1;
			r = Mount(&part[j], cmd == 'm', b, chk);
			printf("%s %s %s: %s\n", where, part[j].name, cmd == 'm' ? "mounted at boot" : "not mounted at boot", msg[r]);
			rc |= r && r != FS_ALREADY;
			continue;
		}
		/* each PFS DosType of the chain; the chain is read again after a switch */
		for (ndone = 0; ; )
		{
			for (j = 0, f = NULL; j < nfs && !f; j++)
				if (fs[j].chain && IsPFS(fs[j].dostype))
				{
					for (k = 0; k < ndone && done[k] != fs[j].dostype; k++)
						;
					if (k == ndone)
						f = &fs[j];
				}
			if (!f)
				break;
			done[ndone++] = f->dostype;
			printf("%s %s %lu.%lu", ndone == 1 ? where : ",", Type(f->dostype), f->ver >> 16, f->ver & 0xffff);
			c = NULL;
			r = Restore(f, ver, &c, b, chk);
			if (c)
				printf(" -> %lu.%lu", c->ver >> 16, c->ver & 0xffff);
			printf(": %s", r == FS_NOFS ? (ver ? "that version is not in the RDB or does not load" :
				"no earlier one in the RDB that loads") : msg[r]);
			rc |= r && r != FS_ALREADY;
			if (r == FS_IOERR || r == FS_BADRDB || (!r && Scan(b)))
				break;
		}
		if (!ndone)
		{
			printf("%s %s", where, msg[FS_NOFS]);
			rc = 1;
		}
		printf("\n");
	}
	if (!found || (cmd != 'r' && !hit))
	{
		printf(found ? "%s: no partition %s\n" : "%s: no Amiga RDB\n", path, arg);
		rc = 1;
	}
	if (undo)
	{
		fclose(undo);
		undo = NULL;
	}
	CloseHandle(disk);
	return rc;
}

/* undo DISK: puts back the blocks the last repair wrote, the last first, where
 * a block is still as written or was cut short by a power cut during the write;
 * a record cut short was written before its block, so it is left out */
static int Undo(const char *name, ULONG *b, ULONG *chk)
{
	static ULONG was[LONGS], now[LONGS];
	char path[MAX_PATH];
	const char *s;
	ULONGLONG size, sec;
	long n;
	int i, rc = 0;
	FILE *f = fopen(undopath, "rb");

	if (!f || fread(&size, 8, 1, f) != 1 || fseek(f, 0, SEEK_END) || (n = (ftell(f) - 8) / UNDOREC) < 1)
	{
		printf("%s: no repair to undo\n", undopath);
		if (f)
			fclose(f);
		return 1;
	}
	if ((disksize = Open(name, 1, path)) != size)
	{
		printf("%s: %s\n", path, disksize ? "not the disk of the last repair" : Unopened());
		if (disksize)
			CloseHandle(disk);
		fclose(f);
		return 1;
	}
	base = 0;
	count = size;
	while (n--)
	{
		if (fseek(f, 8 + n * UNDOREC, SEEK_SET) || fread(&sec, 8, 1, f) != 1 || fread(was, BLK, 1, f) != 1 ||
			fread(now, BLK, 1, f) != 1 || !DoBlk(CMD_READ, sec, b))
			s = msg[FS_IOERR];
		else if (!memcmp(b, was, BLK))
			s = "already as before";
		else
		{
			/* the write, whole or cut short, leaves each long as before or after it; anything else was
			 * changed since, or this is another disk of the same size */
			for (i = 0; i < LONGS && (b[i] == was[i] || b[i] == now[i]); i++)
				;
			if (i < LONGS)
				s = "changed since, left alone";
			else
				s = DoBlk(CMD_WRITE, sec, was) && DoBlk(CMD_READ, sec, chk) && !memcmp(was, chk, BLK) ?
					"put back" : msg[FS_IOERR];
		}
		printf("Sector %lu: %s\n", (ULONG)sec, s);
		rc |= s == msg[FS_IOERR] || *s == 'c';
	}
	fclose(f);
	CloseHandle(disk);
	return rc;
}

int main(int argc, char **argv)
{
	static ULONG b[LONGS], chk[LONGS];
	char name[16];
	DWORD l[2];
	int i, rc = 0, denied = 0, shown = 0;
	char *e;

	GetModuleFileNameA(NULL, undopath, MAX_PATH - 6);
	strcpy((e = strrchr(undopath, '.')) ? e : undopath + strlen(undopath), ".undo");
	if (argc == 1 || (argc == 2 && !strcmp(argv[1], "list")))
	{
		for (i = 0; i < 64; i++)
		{
			sprintf(name, "%d", i);
			rc = List(name, 1, b);
			denied |= rc < 0;
			shown |= rc > 0;
		}
		if (!shown)
			printf("No disk with an Amiga RDB found.%s\n",
				denied ? " Run rdbrescue in a Command Prompt started as administrator." : "");
		rc = !shown;
	}
	else if (argc == 3 && !strcmp(argv[1], "list"))
		rc = List(argv[2], 0, b) <= 0;
	else if ((argc == 3 || argc == 4) && !strcmp(argv[1], "restore"))
		rc = Repair('r', argv[2], argv[3], b, chk);
	else if (argc == 4 && (!strcmp(argv[1], "nomount") || !strcmp(argv[1], "mount")))
	{
		argv[3][strcspn(argv[3], ":")] = 0;
		rc = Repair(argv[1][0], argv[2], argv[3], b, chk);
	}
	else if (argc == 3 && !strcmp(argv[1], "undo"))
		rc = Undo(argv[2], b, chk);
	else
	{
		printf("rdbrescue                      the disks with an Amiga RDB\n"
			"rdbrescue list DISK\n"
			"rdbrescue restore DISK [N.M]   back to the filesystem before, or to N.M\n"
			"rdbrescue nomount DISK NAME    partition NAME (as DH1) not mounted at boot\n"
			"rdbrescue mount DISK NAME      partition NAME mounted at boot again\n"
			"rdbrescue undo DISK            puts back what the last repair wrote\n"
			"DISK is a disk number from the list or an image file.\n");
		rc = 1;
	}
	if (GetConsoleProcessList(l, 2) == 1)
	{
		printf("Press Enter to close.");
		getchar();
	}
	return rc;
}
