/* $Id: device.c 49096 2014-07-01 18:48:17Z twilen $
 * $Log: device.c $
 * Revision 2.5  1999/09/10  22:14:49  Michiel
 * Bugfixes etc (1.4)
 *
 * Revision 2.4  1999/05/07  16:49:00  Michiel
 * bugfixes etc
 *
 * Revision 2.3  1999/05/04  17:59:09  Michiel
 * check mode, logfile, search rootblock implemented
 * bugfixes
 *
 * Revision 2.2  1999/05/04  04:27:13  Michiel
 * debugged upto buildrext
 *
 * Revision 2.1  1999/04/30  12:17:58  Michiel
 * Accepts OK disks, bitmapfix and hardlink fix works
 *
 * Revision 1.2  1999/04/22  15:26:05  Michiel
 * compiled
 *
 * Revision 1.1  1999/04/19  22:16:53  Michiel
 * Initial revision
 *
 * Device Access functies, inclusief cache etc.
 */

#define __USE_SYSBASE
#include <string.h>
#include <math.h>

#include <exec/memory.h>
#include <exec/errors.h>
#include <devices/trackdisk.h>
#include <devices/scsidisk.h>
#include <dos/filehandler.h>
#include <proto/exec.h>
#include <clib/alib_protos.h>
#include <stdio.h>
#include <stdlib.h>
#include "pfs3.h"
#include "doctor.h"

#define BLOCKSHIFT (volume.blockshift)
#define BLOCKNATIVESHIFT (volume.blockshift-volume.blocklogshift)

/**************************************
 * Proto
 **************************************/

static struct cacheline *c_GetCacheLine(uint32 bloknr);

/**************************************
 * Globals
 **************************************/

struct cache cache;

/**************************************
 * Cache
 *
 * Cache module. Implemented as proxy on device. This module has a problem
 * at the end of the disk: it does not take partial cachelines into
 * account. This is no real problem since it is only used for the reserved
 * area which is located at the start of the partition.
 **************************************/

/* create cache, 0 keeps a setting
 * size = linesize * nolines * blocksize
 */
error_t InitCache(uint32 linesize, uint32 nolines, uint32 blocksize)
{
	void *reserve;
	int i;

	FreeCache();
	if (linesize)
		cache.linesize = linesize;
	if (nolines)
		cache.nolines = nolines;
	if (blocksize) {
		cache.blocksize = blocksize;
	}
	/* empty also when the lines get no memory: the old lines are freed */
	NewList((struct List *)&cache.LRUqueue);
	NewList((struct List *)&cache.LRUpool);
	cache.good = CL_UNUSED;		/* another place with another block size */
	/* allocate memory for the cache. The lines take what there is: first put
	 * aside what the scan needs, the bitmap of the data blocks and the rest.
	 * Without memory for that bitmap INFO still works, and the scan of a volume
	 * for a machine with 1 MB takes about 64 KB
	 */
	if (!(cache.cachelines = AllocBufMem(cache.nolines * sizeof(struct cacheline))))
		return e_out_of_memory;
	if (!(reserve = AllocVec(0x40000 + volume.disksize / 8, 0)) && !(reserve = AllocVec(0x40000, 0)) &&
		!(reserve = AllocVec(0x20000, 0)))
		return e_out_of_memory;
	for (i=0; i<cache.nolines; i++)
	{
		cache.cachelines[i].blocknr = CL_UNUSED;	/* a bloknr that is never used */
		cache.cachelines[i].data = AllocBufMem(cache.linesize * cache.blocksize);
		if (cache.cachelines[i].data)
		{
			MinAddHead(&cache.LRUpool, &cache.cachelines[i]);
		}
	}
	FreeVec(reserve);
	/* nothing was left for a line: one gets its part of what was put aside */
	if (IsMinListEmpty(&cache.LRUpool) && (cache.cachelines[0].data = AllocBufMem(cache.linesize * cache.blocksize)))
		MinAddHead(&cache.LRUpool, &cache.cachelines[0]);
	/* without a single line the cache would take the list header for one */
	return IsMinListEmpty(&cache.LRUpool) ? e_out_of_memory : e_none;
}

/* get block (of size 'bytes') from cache. Cache is per >device<.
 */
error_t c_GetBlock(uint8 *data, uint32 bloknr, uint32 bytes)
{
	uint32 lineblnr, offset, total;
	struct cacheline *cl = NULL;
	error_t error = e_none;

	__chkabort();
	for (total=0; total<bytes; total+=volume.blocksize, bloknr++, data+=volume.blocksize)
	{
		lineblnr = (bloknr / cache.linesize) * cache.linesize;
		offset = (bloknr % cache.linesize);
		cl = c_GetCacheLine(lineblnr);
		if (cl->bad[offset])
			return e_read_error;

		memcpy(data, cl->data + offset*volume.blocksize, volume.blocksize);
	}
	return error;
}

/* Of a block that could not be read: its good sectors, zeros for the others. Returns the
 * number of bytes in front of the first bad one.
 */
uint32 c_GetFront(uint8 *data, uint32 bloknr)
{
	uint32 offset = bloknr % cache.linesize;
	struct cacheline *cl = c_GetCacheLine(bloknr - offset);

	memcpy(data, cl->data + offset*volume.blocksize, volume.blocksize);
	return cl->bad[offset] - 1;
}

/* write block (of size 'bytes') to cache
 */
error_t c_WriteBlock(uint8 *data, uint32 bloknr, uint32 bytes)
{
	uint32 lineblnr, offset, total;
	struct cacheline *cl = NULL;
	error_t error = e_none;

	__chkabort();
	for (total=0; total<bytes; total+=volume.blocksize, bloknr++, data+=volume.blocksize)
	{
		lineblnr = (bloknr / cache.linesize) * cache.linesize;
		offset = (bloknr % cache.linesize);
		cl = c_GetCacheLine(lineblnr);
		memcpy(cl->data + offset*volume.blocksize, data, volume.blocksize);
		cl->bad[offset] = false;
		cl->dirty = true;
	}
	return error;
}

/* write a line to the disk, without the blocks of the partition before this
 * one that the first line can start with: that one can be in use. Blocks that
 * could not be read are left out too. One that cannot be written fails the whole
 * line: the others go one by one then, until a second one fails.
 */
static error_t WriteLine(struct cacheline *cl)
{
	uint32 n, most = cache.linesize, i = cl->blocknr < volume.firstblock ? volume.firstblock - cl->blocknr : 0;
	error_t error = e_none;

	while (i < cache.linesize)
	{
		for (n = 0; n < most && i + n < cache.linesize && !cl->bad[i + n]; n++);
		if (n && volume.writerawblocks(cl->data + i*cache.blocksize, n, cl->blocknr + i))
		{
			if (error)
				return error;
			if (n > 1)
			{
				most = 1;
				continue;
			}
			error = e_write_error;
		}
		i += n ? n : 1;
	}
	return error;
}

/* Read a bad block one sector of the device at a time, zeros for a sector that cannot be read.
 * Returns 1 + the number of bytes in front of the first of those, 0 without one.
 */
static uint16 BadSectors(uint8 *data, uint32 bloknr)
{
	int i, shift = volume.blocklogshift;
	uint16 bad = 0;

	/* a sector is the block of the device functions meanwhile */
	volume.blocksize >>= shift;
	volume.blockshift -= shift;
	volume.blocklogshift = 0;
	for (i = 0; i < 1 << shift; i++, data += volume.blocksize)
		if (!shift || volume.getrawblocks(data, 1, (bloknr << shift) + i))
		{
			memset(data, 0, volume.blocksize);
			if (!bad)
				bad = 1 + i * volume.blocksize;
		}
	volume.blocksize <<= shift;
	volume.blockshift += shift;
	volume.blocklogshift = shift;
	return bad;
}

/* Read a block that failed with its line. Returns 0 or what BadSectors does. It is bad
 * only when one read before can still be read: a disk that does not answer any more
 * ends the scan. REPAIR would remove what it cannot read, and write that when the disk
 * is back.
 */
static uint16 BadBlock(uint8 *data, uint32 bloknr)
{
	if (volume.getrawblocks(data, 1, bloknr))
	{
		if (cache.good == CL_UNUSED)
			return BadSectors(data, bloknr);
		if (volume.getrawblocks(data, 1, cache.good))
			longjmp(giveup, e_read_error);
		if (volume.getrawblocks(data, 1, bloknr))
			return BadSectors(data, bloknr);
	}
	cache.good = bloknr;
	return 0;
}

/* (private) locale function to search a cacheline
 */
static struct cacheline *c_GetCacheLine(uint32 bloknr)
{
	uint32 i;
	struct cacheline *cl = NULL;
	error_t error;

	for (i=0; i<cache.nolines; i++)
	{
		if (cache.cachelines[i].blocknr == bloknr)
		{
			cl = &cache.cachelines[i];
			break;
		}
	}

	if (!cl)
	{
		uint32 tries;

		/* Find a line to reuse. A dirty line must be written out first;
		 * if that write fails the line is the only copy of its contents,
		 * so it is kept cached and dirty (moved to the head, to be
		 * retried by UpdateCache) and another line is tried instead.
		 */
		for (tries = cache.nolines; tries > 0; tries--)
		{
			if (!IsMinListEmpty(&cache.LRUpool))
			{
				cl = HeadOf(&cache.LRUpool);
				break;
			}

			cl = (struct cacheline *)cache.LRUqueue.mlh_TailPred;
			if (!cl->dirty)
				break;

			error = WriteLine(cl);
			if (!error)
			{
				cl->dirty = false;
				break;
			}

			MinRemove(cl);
			MinAddHead(&cache.LRUqueue, cl);
			cl = NULL;
		}

		/* no line can be written: without one no block can be read any more */
		if (!cl)
			longjmp(giveup, e_write_error);

		/* one bad sector fails the whole line: the blocks around it are good,
		 * and REPAIR must not take them for lost
		 */
		memset(cl->bad, 0, sizeof(cl->bad));
		if (!volume.getrawblocks(cl->data, cache.linesize, bloknr))
			cache.good = bloknr;
		else
		{
			bool late = cache.good == CL_UNUSED;

			for (i=0; i<cache.linesize; i++)
				cl->bad[i] = BadBlock(cl->data + i*cache.blocksize, bloknr + i);

			/* a drive that has just started did not answer yet for the first ones: now they can be told */
			if (late && cache.good != CL_UNUSED)
				for (i=0; i<cache.linesize; i++)
					if (cl->bad[i])
						cl->bad[i] = BadBlock(cl->data + i*cache.blocksize, bloknr + i);
		}
		cl->blocknr = bloknr;
		cl->dirty = false;
	}

	MinRemove(cl);
	MinAddHead(&cache.LRUqueue, cl);
	return cl;
}

/* Write zeros in the place of bad blocks, at once; what is in front of the bad sector of one
 * stays. False when one is bad all the same: an old disk may have no spare sector left for it.
 */
bool c_ClearBlock(uint32 bloknr, uint32 bytes)
{
	struct cacheline *cl;
	uint32 offset, total, front;
	uint8 *data;

	for (total=0; total<bytes; total+=volume.blocksize, bloknr++)
	{
		offset = bloknr % cache.linesize;
		cl = c_GetCacheLine(bloknr - offset);
		data = cl->data + offset*volume.blocksize;
		front = cl->bad[offset] ? cl->bad[offset] - 1 : 0;
		memset(data + front, 0, volume.blocksize - front);
		volume.writerawblocks(data, 1, bloknr);
		if ((cl->bad[offset] = BadBlock(data, bloknr)))
			return false;
	}
	return true;
}

/* update alle dirty blocks in the cache, and what the drive still holds in its own:
 * trackdisk.device keeps the last track, and the handler drops that at the end of Inhibit
 */
void UpdateCache(void)
{
	struct cacheline *cl;

	for (cl = HeadOf(&cache.LRUqueue); cl->next; cl=cl->next)
	{
		if (cl->dirty)
		{
			if (WriteLine(cl))
				adderror("write error");
			else
				cl->dirty = false;
		}
	}
	volume.request->iotd_Req.io_Command = CMD_UPDATE;
	DoIO((struct IORequest *)volume.request);	/* not every device knows it */
}

/* destroy cache
 */
void FreeCache(void)
{
	int i;

	if (cache.cachelines)
	{
		UpdateCache();
		for (i = 0; i < cache.nolines; i++)
			FreeBufMem(cache.cachelines[i].data);

		FreeBufMem(cache.cachelines);
		cache.cachelines = NULL;
	}
}


/**************************************
 * Device functions
 **************************************/

/* OpenDiskDevice
 *
 * Open the diskdevice passed in 'startup' and generate the
 * messageport and request structure, returned in 'port'
 * and 'request' resp.
 *
 * in startup
 * out port, request, trackdisk
 */
BOOL OpenDiskDevice(struct FileSysStartupMsg *startup, struct MsgPort **port,
		struct IOExtTD **request, BOOL *trackdisk)
{
  UBYTE name[FNSIZE];

	*port = CreateMsgPort();
	if(*port)
	{
		*request = (struct IOExtTD *)CreateIORequest(*port, sizeof(struct IOExtTD));
		if(*request)
		{
			BCPLtoCString(name, (UBYTE *)BADDR(startup->fssm_Device));
			*trackdisk = (strcmp(name, "trackdisk.device") == 0) || (strcmp(name, "diskspare.device") == 0);
			if(OpenDevice(name, startup->fssm_Unit, (struct IORequest *)*request,
				startup->fssm_Flags) == 0)
				return TRUE;
		}
	}
	return FALSE;
}

/*
 * Get blocks from device. Blocknrs are disk (not partition!) based
 */
error_t dev_GetBlocks(uint8 *buffer, int32 blocks, uint32 blocknr)
{
	struct IOExtTD *request;
	uint32 io_length, io_transfer, io_offset, io_actual = 0, io_startblock = 0;
	uint8 *io_buffer;
	int retry = 4;

retry_read:
	if(blocknr == -1)   // blocknr of uninitialised anode
		return 1;

	io_length = blocks << volume.blockshift;
	io_offset = blocknr << volume.blockshift;
	io_buffer = buffer;
	if (volume.td64mode || volume.nsdmode) {
		// upper 32 bit of offset
		io_actual = blocknr >> (32-volume.blockshift);
		io_startblock = blocknr;
	}

	while (io_length > 0)
	{
		io_transfer = min(io_length, volume.dosenvec->de_MaxTransfer);
		io_transfer &= ~(volume.blocksize-1);
		if (!io_transfer)
		{
			return e_read_error;
		}
		request = volume.request;
		request->iotd_Req.io_Command = CMD_READ;
		request->iotd_Req.io_Length  = io_transfer;
		request->iotd_Req.io_Data    = io_buffer;       // bufmemtype ??
		request->iotd_Req.io_Offset  = io_offset;
		request->iotd_Req.io_Actual  = io_actual;	/* not every device sets it */
		if (volume.td64mode)
			request->iotd_Req.io_Command = TD_READ64;
		else if (volume.nsdmode)
			request->iotd_Req.io_Command = NSCMD_TD_READ64;

		/* the card drivers of Emu68 tell a transfer that failed only with -1 there */
		if (DoIO((struct IORequest*)request) || request->iotd_Req.io_Actual == (ULONG)-1)
		{
			volume.showmsg("READ ERROR\n");
			if (!retry--)
				return e_read_error;
			goto retry_read;
		}
		io_buffer += io_transfer;
		io_length -= io_transfer;
		if (volume.td64mode || volume.nsdmode) {
			io_startblock += (io_transfer >> volume.blockshift);
			io_offset = io_startblock << volume.blockshift;
			io_actual = io_startblock >> (32-volume.blockshift);
		} else {
			io_offset += io_transfer;
		}
	}

	return e_none;
}


error_t dev_GetBlocksDS(uint8 *buffer, int32 blocks, uint32 blocknr)
{
	uint8  cmdbuf[10];
	uint32 transfer, maxtransfer;
	uint8  *io_buffer;
	uint32 io_blocks, io_blocknr;
	int retry = 4;

	if(blocknr == -1)   // blocknr of uninitialised anode
		return 1;

	/* chop in maxtransfer chunks. maxtransfer is in NATIVE sectors,
	 * like the transfer loop below: computing it in logical blocks made
	 * every transfer fail when MaxTransfer < 8 logical blocks (e.g.
	 * 0x4000 with 4K blocks), and needlessly limited chunks to
	 * 1/2^blocklogshift of MaxTransfer. Chunks are a multiple of the
	 * logical block size.
	 */
	maxtransfer = volume.dosenvec->de_MaxTransfer >> BLOCKNATIVESHIFT;
	maxtransfer = min(65535, maxtransfer);	// SCSI READ/WRITE(10) max transfer
	maxtransfer &= ~((1UL << volume.blocklogshift) - 1);
	if (!maxtransfer)
	{
		return e_read_error;
	}

retry_read:
	/* Convert to native blocks in work variables only, so that a retry
	 * restarts from the unmodified arguments. Retrying with the loop
	 * variables would apply blocklogshift twice and resume from a
	 * half-advanced position.
	 */
	io_buffer = buffer;
	io_blocks = blocks << volume.blocklogshift;
	io_blocknr = blocknr << volume.blocklogshift;
	while (io_blocks > 0)
	{
		transfer = min(io_blocks,maxtransfer);
		*((UWORD *)&cmdbuf[0]) = 0x2800;
		*((ULONG *)&cmdbuf[2]) = io_blocknr;
		*((ULONG *)&cmdbuf[6]) = transfer<<8;
		if (!DoSCSICommand(io_buffer,transfer<<BLOCKNATIVESHIFT,cmdbuf,10,SCSIF_READ))
		{
			volume.showmsg("READ ERROR\n");
			if (!retry--)
				return e_read_error;

			goto retry_read;
		}
		io_buffer += transfer<<BLOCKNATIVESHIFT;
		io_blocks -= transfer;
		io_blocknr += transfer;
	}

	return e_none;
}

error_t dev_WriteBlocksDummy(uint8 *buffer, int32 blocks, uint32 blocknr)
{
	return e_none;
}

error_t dev_WriteBlocksDS(uint8 *buffer, int32 blocks, uint32 blocknr)
{
	UBYTE cmdbuf[10];
	ULONG transfer, maxtransfer;
	uint8 *io_buffer;
	uint32 io_blocks, io_blocknr;
	int retry = 4;

	if(blocknr == -1)
		return 1;

	/* chop in maxtransfer chunks, in NATIVE sectors (see dev_GetBlocksDS) */
	maxtransfer = volume.dosenvec->de_MaxTransfer >> BLOCKNATIVESHIFT;
	maxtransfer = min(65535, maxtransfer);	// SCSI READ/WRITE(10) max transfer
	maxtransfer &= ~((1UL << volume.blocklogshift) - 1);
	if (!maxtransfer)
	{
		return e_write_error;
	}

retry_write:
	/* The CDB addresses native sectors and asks for 'transfer' of them:
	 * passing the logical blocknr and the length of the whole request
	 * sent every write of a large block size volume to blocklogshift
	 * times too low an LBA, over an unrelated part of the disk.
	 */
	io_buffer = buffer;
	io_blocks = blocks << volume.blocklogshift;
	io_blocknr = blocknr << volume.blocklogshift;
	while (io_blocks > 0)
	{
		transfer = min(io_blocks,maxtransfer);
		*((UWORD *)&cmdbuf[0]) = 0x2a00;
		*((ULONG *)&cmdbuf[2]) = io_blocknr;
		*((ULONG *)&cmdbuf[6]) = transfer<<8;
		if (!DoSCSICommand(io_buffer,transfer<<BLOCKNATIVESHIFT,cmdbuf,10,SCSIF_WRITE))
		{
			volume.showmsg("WRITE ERROR\n");
			if (!retry--)
				return e_write_error;

			goto retry_write;
		}
		io_buffer += transfer<<BLOCKNATIVESHIFT;
		io_blocks -= transfer;
		io_blocknr += transfer;
	}

	return e_none;
}

error_t dev_WriteBlocks(uint8 *buffer, int32 blocks, uint32 blocknr)
{
	struct IOExtTD *request;
	uint32 io_length, io_transfer, io_offset, io_actual = 0, io_startblock = 0;
	uint8 *io_buffer;
	int	retry = 4;

retry_write:
	if(blocknr == -1)   // blocknr of uninitialised anode
		return e_write_error;

	io_length = blocks << volume.blockshift;
	io_offset = blocknr << volume.blockshift;
	io_buffer = buffer;
	if (volume.td64mode || volume.nsdmode) {
		// upper 32 bit of offset
		io_actual = blocknr >> (32 - BLOCKSHIFT);
		io_startblock = blocknr;
	}

	while(io_length > 0)
	{
		io_transfer = min(io_length, volume.dosenvec->de_MaxTransfer);
		io_transfer &= ~(volume.blocksize-1);
		if (!io_transfer)
			return e_write_error;
		request = volume.request;
		request->iotd_Req.io_Command = CMD_WRITE;
		request->iotd_Req.io_Length  = io_transfer;
		request->iotd_Req.io_Data    = io_buffer;       // bufmemtype ??
		request->iotd_Req.io_Offset  = io_offset;
		request->iotd_Req.io_Actual  = io_actual;
		if (volume.td64mode)
			request->iotd_Req.io_Command = TD_WRITE64;
		else if (volume.nsdmode)
			request->iotd_Req.io_Command = NSCMD_TD_WRITE64;

		if (DoIO((struct IORequest*)request) || request->iotd_Req.io_Actual == (ULONG)-1)
		{
			volume.showmsg("WRITE ERROR\n");
			if (!retry--)
				return e_write_error;
			goto retry_write;
		}
		io_buffer += io_transfer;
		io_length -= io_transfer;
		if (volume.td64mode || volume.nsdmode) {
			io_startblock += (io_transfer >> volume.blockshift);
			io_offset = io_startblock << volume.blockshift;
			io_actual = io_startblock >> (32-volume.blockshift);
		} else {
			io_offset += io_transfer;
		}
	}

	return e_none;
}

/*
 * Allocation of memory for buffers
 */

void *AllocBufMem(uint32 size)
{
	void *buffer;

	buffer = AllocVec(size, volume.dosenvec->de_BufMemType|MEMF_CLEAR);

	if (((uint32)buffer) & ~volume.dosenvec->de_Mask)
	{
		volume.showmsg ("Memory mask fails - aborting\n");
		FreeVec(buffer);
		return NULL;
	}

	return buffer;
}

void FreeBufMem (void *mem)
{
	FreeVec (mem);
}

/*
 * Do direct scsi command
 */

static uint8 sense[20];
static struct SCSICmd scsicmd;

int DoSCSICommand(UBYTE *data, ULONG datalen, UBYTE *command,
	UWORD commandlen, UBYTE direction)
{
	scsicmd.scsi_Data = (UWORD *)data;
	scsicmd.scsi_Length = datalen;
	scsicmd.scsi_Command = command;
	scsicmd.scsi_CmdLength = commandlen;
	scsicmd.scsi_Flags = SCSIF_AUTOSENSE | direction; /* SCSIF_READ or SCSIF_WRITE */
	scsicmd.scsi_SenseData = sense;
	scsicmd.scsi_SenseLength = 18;
	scsicmd.scsi_SenseActual = 0;

	volume.request->iotd_Req.io_Length = sizeof(struct SCSICmd);
	volume.request->iotd_Req.io_Data = (APTR)&scsicmd;
	volume.request->iotd_Req.io_Command = HD_SCSICMD;
	scsicmd.scsi_Status = 0;
	scsicmd.scsi_Actual = 0;
	/* a driver error comes in io_Error, a target error in scsi_Status, -1 as in dev_GetBlocks */
	if (DoIO((struct IORequest *)volume.request) || scsicmd.scsi_Status || scsicmd.scsi_Actual == (ULONG)-1)
		return 0;
	return 1;
}

/* Convert BCPL/Pascal string to a CString. 
 * dest: resulting c string
 * src: source pascal string (no BPTR!)
 */
UBYTE *BCPLtoCString(STRPTR dest, UBYTE *src)
{
  UBYTE len, *to;

	len  = *(src++);
	len	 = min (len, PATHSIZE);
	to	 = dest;

	while (len--)
		*(dest++) = *(src++);
	*dest = 0x0;

	return to;
}

/* The table of a partition. The fields behind the end of a short one are not part of it: *env has
 * the defaults of the handler there, and no DosType
 */
void PartitionEnv(struct FileSysStartupMsg *fssm, struct DosEnvec *env)
{
	struct DosEnvec *de = (struct DosEnvec *)BADDR(fssm->fssm_Environ);

	memset(env, 0, sizeof(*env));
	env->de_BufMemType = MEMF_PUBLIC;
	env->de_Mask = 0xfffffffe;
	CopyMem(de, env, (min(de->de_TableSize, DE_DOSTYPE) + 1) * 4);
	if (!env->de_MaxTransfer)
		env->de_MaxTransfer = 0x20000;
}

/* ACCESS MODE AUTODETECT */

#define BLOCKSHIFT (volume.blockshift)
#define BLOCKSIZE (volume.blocksize)

#ifndef ENVF_SCSIDIRECT		/* dos/filehandler.h before AmigaOS 3.1.4 */
#define ENVF_SCSIDIRECT (1L << 16)
#define ENVF_DISABLENSD (1L << 18)
#endif

static void fillbuffer(UBYTE *buffer, UBYTE data)
{
	memset (buffer, data + 1, BLOCKSIZE);
}
/* Check if at least one byte has changed */
static BOOL testbuffer(UBYTE *buffer, UBYTE data)
{
	ULONG cnt;
	
	for (cnt = 0; cnt < BLOCKSIZE; cnt++) {
		if (buffer[cnt] != data + 1)
			return TRUE;
	}
	return FALSE;
}

static BOOL testread_ds(UBYTE *buffer)
{
	UBYTE cmdbuf[10];
	UBYTE cnt;

	for (cnt = 0; cnt < 2; cnt++) {
		ULONG capacity;

		fillbuffer(buffer, 0xfe);
		/* Read Capacity */
		*((UWORD *)&cmdbuf[0]) = 0x2500;
		*((ULONG *)&cmdbuf[2]) = 0;
		*((ULONG *)&cmdbuf[6]) = 0;
		if (!DoSCSICommand(buffer, 8, cmdbuf, 10, SCSIF_READ)) {
			return FALSE;
		}
		capacity = *((ULONG*)buffer);

		if (volume.lastblocknative > capacity) {
			return FALSE;
		}
		fillbuffer(buffer, cnt);
		/* Read(10), in native sectors */
		*((UWORD *)&cmdbuf[0]) = 0x2800;
		*((ULONG *)&cmdbuf[2]) = volume.lastblock << volume.blocklogshift;
		*((ULONG *)&cmdbuf[6]) = 1 << (8 + volume.blocklogshift);
		if (!DoSCSICommand(buffer, 1 << BLOCKSHIFT, cmdbuf, 10, SCSIF_READ)) {
			return FALSE;
		}
		if (testbuffer(buffer, cnt)) {
			return TRUE;
		}
	}
	return FALSE;
}

static BOOL testread_td(UBYTE *buffer)
{
	struct IOExtTD *io = volume.request;
	UBYTE cnt;

	if (volume.accessmode == ACCESS_NSD) {
		struct NSDeviceQueryResult nsdqr;
		UWORD *cmdcheck;
		nsdqr.SizeAvailable  = 0;
		nsdqr.DevQueryFormat = 0;
		io->iotd_Req.io_Command = NSCMD_DEVICEQUERY;
		io->iotd_Req.io_Length  = sizeof(nsdqr);
		io->iotd_Req.io_Data    = (APTR)&nsdqr;
		if (DoIO((struct IORequest*)io) != 0)
			return FALSE;
		if (!((io->iotd_Req.io_Actual >= 16) && (io->iotd_Req.io_Actual <= sizeof(nsdqr)) && (nsdqr.SizeAvailable == io->iotd_Req.io_Actual)))
    		return FALSE;
		if(nsdqr.DeviceType != NSDEVTYPE_TRACKDISK)
			return FALSE;
		for(cmdcheck = nsdqr.SupportedCommands; *cmdcheck; cmdcheck++) {
			if(*cmdcheck == NSCMD_TD_READ64)
				break;
		}
		if (*cmdcheck == 0)
			return FALSE;
	}
	if (volume.accessmode == ACCESS_TD64) {
		BYTE err;
		io->iotd_Req.io_Command = TD_READ64;
		io->iotd_Req.io_Length = 0;
		io->iotd_Req.io_Data = 0;
		io->iotd_Req.io_Offset = 0;
		io->iotd_Req.io_Actual = 0;
		err = DoIO((struct IORequest*)io);
		if (err != 0 && err != IOERR_BADLENGTH && err != IOERR_BADADDRESS)
			return FALSE;
	}
	for (cnt = 0; cnt < 2; cnt++) {
		fillbuffer(buffer, cnt);
		io->iotd_Req.io_Command = CMD_READ;
		io->iotd_Req.io_Length  = BLOCKSIZE;
		io->iotd_Req.io_Data    = buffer;
		io->iotd_Req.io_Offset  = volume.lastblock << BLOCKSHIFT;
		if (volume.accessmode >= ACCESS_TD64) {
			io->iotd_Req.io_Actual  = volume.lastblock >> (32 - BLOCKSHIFT);
			io->iotd_Req.io_Command = volume.accessmode == ACCESS_NSD ? NSCMD_TD_READ64 : TD_READ64;
		}
		if (DoIO((struct IORequest*)io) != 0)
			return FALSE;
		if (io->iotd_Req.io_Actual != BLOCKSIZE)
			return FALSE;
		if (testbuffer(buffer, cnt))
			return TRUE;
	}
	return FALSE;
}

BOOL DetectAccessmode(UBYTE *buffer, BOOL scsidirectfirst)
{
	BOOL inside4G = volume.lastblocknative < (0x80000000ul >> (BLOCKSHIFT - volume.blocklogshift - 1));
	ULONG flags = volume.dosenvec->de_Interleave;

	/* The partition says which commands of its device not to use, as the handler takes it: they
	 * can reach another place on the disk than they should, and a test read does not tell that.
	 */
	if (flags & ENVF_SCSIDIRECT) {
		volume.accessmode = ACCESS_DS;
		return TRUE;
	}
	if (scsidirectfirst || volume.dosenvec->de_DosType >> 8 == 0x504453) {	/* 'PDS' */
		volume.accessmode = ACCESS_DS;
		if (testread_ds(buffer))
			return TRUE;
	}

	if (volume.lastblock < 262144) {
		/* Don't bother with tests if small enough (<128M with blocks of 512 bytes), as the handler */
		volume.accessmode = ACCESS_STD;
		return TRUE;
	}

	if (inside4G) {
		/* inside first 4G? Try standard CMD_READ first. */
		volume.accessmode = ACCESS_STD;
		if (testread_td(buffer))
			return TRUE;
		volume.accessmode = ACCESS_DS;
		/* It failed, we may have 1G limit A590 pre-7.0 ROM or CDTV SCSI, try DS */
		if (testread_ds(buffer))
			return TRUE;
	}
	/* outside of first 4G, must use TD64, NSD or DS */
	volume.accessmode = ACCESS_NSD;
	if (!(flags & ENVF_DISABLENSD) && testread_td(buffer))
		return TRUE;
	volume.accessmode = ACCESS_TD64;
	if (testread_td(buffer))
		return TRUE;
	volume.accessmode = ACCESS_DS;
	if (testread_ds(buffer))
		return TRUE;

	volume.accessmode = ACCESS_STD;
	return FALSE;
}

