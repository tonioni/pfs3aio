/* pfsupdate: writes the PFS3 handler FILE into the Rigid Disk Block of each
 * drive as the filesystem of its partition. The new blocks go above the used
 * part of the RDB and are read back; only then one write of the block that
 * points to the filesystem switches to them. The old handler stays where it
 * was, so a power cut leaves the old or the new one complete.
 */
#define __USE_SYSBASE
#include <exec/types.h>
#include <exec/errors.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/io.h>
#include <devices/hardblocks.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/doshunks.h>
#include <dos/filehandler.h>
#include <dos/rdargs.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <string.h>
#include "versions.h"

#define TEMPLATE "FILE/A,DRIVES/A/M,FORCE/S,CHECK/S"
#define BLK 512
#define LONGS (BLK / 4)
#define SEGLONGS 123		/* load data longs in one LSEG block */
#define STACK 8192
#define PF_STACKSIZE 0x10	/* fhb_PatchFlags bit of fhb_StackSize */
#define NONE 0xffffffff
#define FSNAME "Professional-File-System-III "
#define LARGEFILE "PFS3AIO-LARGEFILE"	/* in the version string of the handlers for files of 4 GB and more (boot.c) */

enum { FS_DONE, FS_ALREADY, FS_NORDB, FS_NOFS, FS_NOROOM, FS_IOERR, FS_NODRIVE, FS_NODEV, FS_NOMEM, FS_BADRDB, FS_TWOFS, FS_OTHER, FS_LARGE, FS_CUSTOM };

UBYTE *version = "$VER: pfsupdate " PFSUPDATE_REVISION " (" PFSUPDATE_DATE ")";

static struct IOStdReq *io;

static BOOL DoBlk(UWORD cmd, ULONG blk, ULONG *buf)
{
	io->io_Command = cmd;
	io->io_Data = buf;
	io->io_Length = BLK;
	io->io_Offset = blk * BLK;
	io->io_Actual = 0;
	/* the card drivers of Emu68 tell a transfer that failed only with -1 there */
	return !DoIO((struct IORequest *)io) && io->io_Actual != (ULONG)-1;
}

#include "rdbblk.c"

/* A chain of LoadSeg blocks from blk */
static LONG Segs(ULONG blk, ULONG high, ULONG *b)
{
	ULONG k;
	LONG r = FS_DONE;

	for (k = 0; blk != NONE && !(r = Get(blk, k, high, IDNAME_LOADSEG, b)); blk = b[4], k++)
		;
	return r;
}

/* a device without CMD_UPDATE has nothing to flush */
static BOOL Put(ULONG blk, ULONG *b, ULONG *chk)
{
	return DoBlk(CMD_WRITE, blk, b) && (DoBlk(CMD_UPDATE, blk, chk) || io->io_Error == IOERR_NOCMD) &&
		DoBlk(CMD_READ, blk, chk) && !memcmp(b, chk, BLK);
}

/* The chain from blk, checked before, holds just the n longs of data */
static BOOL Same(ULONG blk, ULONG *data, ULONG n, ULONG *b)
{
	ULONG k;

	for (; blk != NONE && !Get(blk, 0, blk, IDNAME_LOADSEG, b) && (k = b[1] - 5) <= n &&
		!memcmp(b + 5, data, k * 4); blk = b[4], data += k, n -= k)
		;
	return blk == NONE && !n;
}

/* What is left to find of LARGEFILE behind the n bytes from p, m was in front of them */
static const char *Mark(const char *m, const UBYTE *p, ULONG n)
{
	for (; *m && n; p++, n--)
		m = *p == *m ? m + 1 : LARGEFILE + (*p == *LARGEFILE);
	return m;
}

/* Is this the start of a -custom handler, n longs? It has another one whole in its code (custom.S) */
static BOOL Custom(const ULONG *p, ULONG n)
{
	ULONG i;

	for (i = 1; i < n && i < 64; i++)
		if (p[i] == HUNK_HEADER)
			return TRUE;
	return FALSE;
}

/* (version << 16) | revision from the $VER string of a PFS3 handler, 0 if none */
static ULONG HandlerVersion(UBYTE *p, UBYTE *end)
{
	ULONG v = 0, r = 0;

	for (; p + 5 < end; p++)
		if (!memcmp(p, "$VER:", 5))
			break;
	for (p += 5; p < end && *p == ' '; p++)
		;
	if (p + sizeof(FSNAME) > end || memcmp(p, FSNAME, sizeof(FSNAME) - 1))
		return 0;
	for (p += sizeof(FSNAME) - 1; p < end && *p >= '0' && *p <= '9'; p++)
		v = v * 10 + *p - '0';
	if (p < end && *p == '.')
		for (p++; p < end && *p >= '0' && *p <= '9'; p++)
			r = r * 10 + *p - '0';
	return v << 16 | r;
}

/* Puts the handler (n longs of data) with version ver into the RDB as the
 * filesystem for dostype, an older one only with force, the same version only
 * with other contents (a beta), one for large files or a -custom one by another
 * only with force; with check FS_OTHER instead of the first write;
 * b is a buffer of 4 blocks */
static LONG InstallFS(ULONG dostype, ULONG ver, ULONG *data, ULONG n, ULONG *b, LONG force, LONG check)
{
	struct RigidDiskBlock *rdb = (struct RigidDiskBlock *)b;
	struct FileSysHeaderBlock *fhb = (struct FileSysHeaderBlock *)(b + LONGS);
	ULONG *blk = b + 2 * LONGS, *chk = b + 3 * LONGS, *env;
	ULONG at, prev = NONE, p, cur, next, high, first, segs, i, k, found = 0;
	const char *m = LARGEFILE;
	LONG r;

	for (at = 0; ; at++)
	{
		if (at == RDB_LOCATION_LIMIT || !DoBlk(CMD_READ, at, b))
			return FS_NORDB;
		if (Valid(b, IDNAME_RIGIDDISK))
			break;
	}
	high = rdb->rdb_HighRDSKBlock;
	if (rdb->rdb_BlockBytes != BLK || rdb->rdb_BadBlockList != NONE || high < at)
		return FS_NORDB;
	if ((dostype >> 8) != 0x504653 && (dostype >> 8) != 0x504453)	/* 'PFS', 'PDS' */
		return FS_NOFS;

	/* the whole chain with the blocks of each handler; one FSHD for dostype,
	 * as brcm-sdhc 1.5 loads every one and keeps the last */
	for (cur = rdb->rdb_FileSysHeaderList, p = NONE, k = 0; cur != NONE; p = cur, cur = next, k++)
	{
		if ((r = Get(cur, k, high, IDNAME_FILESYSHEADER, chk)))
			return r;
		next = chk[4];
		if (((struct FileSysHeaderBlock *)chk)->fhb_DosType == dostype)
		{
			if (found++)
				return FS_TWOFS;
			prev = p;
			memcpy(fhb, chk, BLK);
		}
		if ((r = Segs(((struct FileSysHeaderBlock *)chk)->fhb_SegListBlocks, high, chk)))
			return r;
	}
	if (!found)
		return FS_NOFS;
	if (fhb->fhb_Version == ver ? Same(fhb->fhb_SegListBlocks, data, n, chk) : fhb->fhb_Version > ver && !force)
		return FS_ALREADY;
	/* volumes switched to large files do not mount with a handler without them */
	if (!force && *Mark(m, (UBYTE *)data, n * 4))
	{
		for (cur = fhb->fhb_SegListBlocks; cur != NONE; cur = chk[4])
		{
			if ((r = Get(cur, 0, high, IDNAME_LOADSEG, chk)))
				return r;
			m = Mark(m, (UBYTE *)(chk + 5), (chk[1] - 5) * 4);
		}
		if (!*m)
			return FS_LARGE;
	}
	/* a controller that needs a -custom one loads no other at boot */
	cur = fhb->fhb_SegListBlocks;
	if (!force && cur != NONE && !Custom(data, n))
	{
		if ((r = Get(cur, 0, high, IDNAME_LOADSEG, chk)))
			return r;
		if (Custom(chk + 5, chk[1] - 5))
			return FS_CUSTOM;
	}

	segs = (n + SEGLONGS - 1) / SEGLONGS;
	first = high + 1;
	if (high >= rdb->rdb_RDBBlocksHi || segs >= rdb->rdb_RDBBlocksHi - high ||
		first + segs >= rdb->rdb_LoCylinder * rdb->rdb_CylBlocks)
		return FS_NOROOM;
	/* no partition starts before the end of the new blocks */
	for (cur = rdb->rdb_PartitionList, k = 0; cur != NONE; cur = chk[4], k++)
	{
		if ((r = Get(cur, k, high, IDNAME_PARTITION, chk)))
			return r;
		env = ((struct PartitionBlock *)chk)->pb_Environment;
		if (!env[DE_SIZEBLOCK] || env[DE_LOWCYL] * env[DE_NUMHEADS] * env[DE_BLKSPERTRACK] <
			((first + segs + 1) * LONGS + env[DE_SIZEBLOCK] - 1) / env[DE_SIZEBLOCK])
			return FS_NOROOM;
	}
	if ((r = Segs(rdb->rdb_DriveInit, high, chk)))
		return r;
	if (check)
		return FS_OTHER;

	memcpy(blk, fhb, BLK);
	((struct FileSysHeaderBlock *)blk)->fhb_Version = ver;
	((struct FileSysHeaderBlock *)blk)->fhb_PatchFlags |= PF_STACKSIZE;
	((struct FileSysHeaderBlock *)blk)->fhb_StackSize = STACK;
	((struct FileSysHeaderBlock *)blk)->fhb_SegListBlocks = first + 1;
	SetSum(blk);
	if (!Put(first, blk, chk))
		return FS_IOERR;

	for (i = 0; i < segs; i++)
	{
		k = n - i * SEGLONGS < SEGLONGS ? n - i * SEGLONGS : SEGLONGS;
		memset(blk, 0, BLK);
		blk[0] = IDNAME_LOADSEG;
		blk[1] = 5 + k;
		blk[3] = fhb->fhb_HostID;
		blk[4] = i + 1 < segs ? first + 2 + i : NONE;
		memcpy(blk + 5, data + i * SEGLONGS, k * 4);
		SetSum(blk);
		if (!Put(first + 1 + i, blk, chk))
			return FS_IOERR;
	}

	/* the switch: one write of RDSK, or RDSK with the new high block and
	 * then the FSHD before ours */
	rdb->rdb_HighRDSKBlock = first + segs;
	if (prev == NONE)
		rdb->rdb_FileSysHeaderList = first;
	SetSum(b);
	if (!Put(at, b, chk))
		return FS_IOERR;
	if (prev != NONE)
	{
		if (!DoBlk(CMD_READ, prev, blk) || !Valid(blk, IDNAME_FILESYSHEADER))
			return FS_IOERR;
		((struct FileSysHeaderBlock *)blk)->fhb_Next = first;
		SetSum(blk);
		if (!Put(prev, blk, chk))
			return FS_IOERR;
	}
	return FS_DONE;
}

/* Opens the device of the partition name (without ':') and installs there */
static LONG Drive(STRPTR name, ULONG ver, ULONG *data, ULONG n, LONG force, LONG check)
{
	struct DosList *dl;
	struct FileSysStartupMsg *fssm;
	struct DosEnvec *de;
	UBYTE dev[64], *s;
	ULONG unit = 0, flags = 0, dostype = 0, memtype = 0, mask = 0, *b;
	LONG r = FS_NODEV;

	dl = LockDosList(LDF_DEVICES | LDF_READ);
	if ((dl = FindDosEntry(dl, name, LDF_DEVICES)) &&
		TypeOfMem(fssm = BADDR(dl->dol_misc.dol_handler.dol_Startup)) &&
		TypeOfMem(s = BADDR(fssm->fssm_Device)) && s[0] < sizeof(dev) &&
		TypeOfMem(de = BADDR(fssm->fssm_Environ)) && de->de_TableSize >= DE_DOSTYPE)
	{
		CopyMem(s + 1, dev, s[0]);
		dev[s[0]] = 0;
		unit = fssm->fssm_Unit;
		flags = fssm->fssm_Flags;
		memtype = de->de_BufMemType;
		mask = de->de_Mask;
		dostype = de->de_DosType;
	}
	UnLockDosList(LDF_DEVICES | LDF_READ);
	if (!dostype)
		return FS_NODRIVE;
	/* the block buffers where the device can transfer, as the filesystem has them */
	if (!(b = AllocVec(4 * BLK, memtype)) || (ULONG)b & ~mask)
		r = FS_NOMEM;
	else if (!OpenDevice(dev, unit, (struct IORequest *)io, flags))
	{
		r = InstallFS(dostype, ver, data, n, b, force, check);
		CloseDevice((struct IORequest *)io);
	}
	FreeVec(b);
	return r;
}

int main(void)
{
	static const char *const msg[] = {
		"filesystem %lu.%lu written to the RDB, active after a reboot",
		"the RDB already has filesystem %lu.%lu or newer",
		"no RDB with 512 byte blocks and without bad blocks",
		"no PFS3 filesystem for this partition in the RDB",
		"not enough free blocks in the RDB",
		"read or write error",
		"not a partition of a disk",
		"cannot open its device",
		"no buffer memory within its Mask",
		"the RDB is not consistent",
		"two filesystems for this partition in the RDB",
		"the RDB has another filesystem, %lu.%lu can replace it",
		"the RDB has pfs3aio-largefile, FORCE replaces it",
		"the RDB has pfs3aio-custom, FORCE replaces it",
	};
	static const UBYTE rcs[] = { RETURN_OK, RETURN_OK, RETURN_WARN, RETURN_WARN, RETURN_WARN,
		RETURN_FAIL, RETURN_WARN, RETURN_WARN, RETURN_WARN, RETURN_WARN, RETURN_WARN, RETURN_WARN, RETURN_WARN, RETURN_WARN };
	LONG args[4] = { 0, 0, 0, 0 }, rc = RETURN_ERROR, r, size, n;
	struct RDArgs *ra;
	struct MsgPort *port = NULL;
	STRPTR *name, s;
	ULONG *data, ver;
	BPTR fh;

	SysBase = *((struct ExecBase **)4);
	if (SysBase->LibNode.lib_Version < 37)
		return RETURN_FAIL;
	if (!(ra = ReadArgs(TEMPLATE, args, NULL)))
	{
		PrintFault(IoErr(), "pfsupdate");
		return RETURN_ERROR;
	}

	if (!(fh = Open((STRPTR)args[0], MODE_OLDFILE)))
		PrintFault(IoErr(), (STRPTR)args[0]);
	else
	{
		Seek(fh, 0, OFFSET_END);
		size = Seek(fh, 0, OFFSET_BEGINNING);
		n = (size + 3) / 4;
		if (size <= 0 || !(data = AllocVec(n * 4, MEMF_PUBLIC | MEMF_CLEAR)))
			PrintFault(size <= 0 ? IoErr() : ERROR_NO_FREE_STORE, (STRPTR)args[0]);
		else
		{
			if (Read(fh, data, size) != size)
				PrintFault(IoErr(), (STRPTR)args[0]);
			else if (!Form(data, n) || !(ver = HandlerVersion((UBYTE *)data, (UBYTE *)data + size)))
				Printf("%s: not a PFS3 handler with a version string\n", args[0]);
			else if (!(port = CreateMsgPort()) || !(io = CreateIORequest(port, sizeof(*io))))
				PrintFault(ERROR_NO_FREE_STORE, "pfsupdate");
			else
			{
				rc = RETURN_OK;
				for (name = (STRPTR *)args[1]; *name; name++)
				{
					for (s = *name; *s && *s != ':'; s++)
						;
					*s = 0;
					r = Drive(*name, ver, data, n, args[2], args[3]);
					Printf("%s: ", (LONG)*name);
					Printf(msg[r], ver >> 16, ver & 0xffff);
					PutStr("\n");
					if (rcs[r] > rc)
						rc = rcs[r];
				}
			}
			DeleteIORequest(io);
			DeleteMsgPort(port);
			FreeVec(data);
		}
		Close(fh);
	}
	FreeArgs(ra);
	return rc;
}
