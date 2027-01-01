/* pfstrim: TRIM of the free blocks of a PFS3 volume on nvme.device.
 *
 * standardscan.c includes this file at its end when PFSTRIM is defined:
 * TrimFree runs when a check without errors has finished, on the bitmap
 * of the used blocks the check computed from the directory tree.
 */

#include <proto/dos.h>	/* FilePart */

/* nvme.device's own TRIM: a private command number, so it goes only to a
 * device of that name that lists it. io_Data holds 1 to 256 ranges of
 * sectors of the drive.
 */
#define NSCMD_NVME_TRIM 0x8022
#define TRIM_MAXRANGES 256

struct trimrange
{
	ULONG sectorhi, sectorlo, count;
};

struct trimstate trim;
static struct trimrange ranges[TRIM_MAXRANGES];
static uint32 nranges;

#define FREEBIT(map, i) ((map)[(i) >> 5] & (0x80000000UL >> ((i) & 31)))

/* Before the check, without TEST: can nvme.device trim this partition? */
BOOL TrimDevice(void)
{
	struct IOExtTD *io = volume.request;
	struct DosEnvec *de = volume.dosenvec;
	struct NSDeviceQueryResult nsdqr;
	struct DriveGeometry dg;
	ULONG cylsectors = de->de_Surfaces * de->de_BlocksPerTrack;
	UWORD *cmd = NULL;

	if (stricmp(FilePart(volume.execdevice), "nvme.device"))
	{
		trim.refused = "TRIM needs nvme.device";
		return FALSE;
	}

	nsdqr.SizeAvailable = 0;
	nsdqr.DevQueryFormat = 0;
	io->iotd_Req.io_Command = NSCMD_DEVICEQUERY;
	io->iotd_Req.io_Length = sizeof(nsdqr);
	io->iotd_Req.io_Data = (APTR)&nsdqr;
	if (!DoIO((struct IORequest *)io) && io->iotd_Req.io_Actual >= 16 &&
		io->iotd_Req.io_Actual <= sizeof(nsdqr) && nsdqr.SizeAvailable == io->iotd_Req.io_Actual)
		for (cmd = nsdqr.SupportedCommands; *cmd && *cmd != NSCMD_NVME_TRIM; cmd++)
			;
	if (!cmd || !*cmd)
	{
		trim.refused = "this nvme.device has no TRIM";
		return FALSE;
	}

	io->iotd_Req.io_Command = TD_GETGEOMETRY;
	io->iotd_Req.io_Length = sizeof(dg);
	io->iotd_Req.io_Data = (APTR)&dg;
	if (DoIO((struct IORequest *)io) || dg.dg_SectorSize != de->de_SizeBlock << 2)
	{
		trim.refused = "BlockSize of the partition is not the drive's sector size";
		return FALSE;
	}

	/* the ranges carry 32 bit sector numbers, and OpenVolume cuts such a
	 * partition at sector 2^32
	 */
	if (de->de_HighCyl + 1 > 0xFFFFFFFFUL / cylsectors)
	{
		trim.refused = "the partition ends past sector 2^32 of the drive";
		return FALSE;
	}
	return TRUE;
}

/* The files in .DELDIR can still be restored, but their blocks are free
 * in the bitmap: they are marked used here, so they are not trimmed.
 */
static BOOL KeepDeldir(void)
{
	c_deldirblock_t ddblk;
	canode_t an;
	uint32 i, n, e, anr, guard, b, blk;
	BOOL ok = TRUE;

	if (!(rbl->options & MODE_DELDIR))
		return TRUE;
	n = rbl->options & MODE_SUPERDELDIR ? min(rext.data->deldirsize, MAXDELDIRSEQNR + 1) : 1;
	if (!(ddblk.data = pfscalloc(1, SIZEOF_RESBLOCK)))
		return FALSE;

	for (i = 0; ok && i < n; i++)
	{
		blk = rbl->options & MODE_SUPERDELDIR ? rext.data->deldir[i] : rbl->deldir;
		if (!blk)
			continue;
		ok = !volume.getblock((cachedblock_t *)&ddblk, blk);
		for (e = 0; ok && e < DELENTRIES_PER_BLOCK; e++)
			for (anr = ddblk.data->entries[e].anodenr, guard = MaxAnodeChain();
				anr && guard-- && GetAnode(&an, anr, false); anr = an.next)
				for (b = 0; b < an.clustersize; b++)
					bg_ItemUsed(volume.mainbitmap, an.blocknr + b);
	}

	pfsfree(ddblk.data);
	return ok;
}

/* Sends the collected ranges to the drive, with TEST only counts them.
 * CTRL-C stops between two requests.
 */
static BOOL TrimSend(void)
{
	struct IOExtTD *io = volume.request;
	uint32 i;

	if (!trim.test)
	{
		io->iotd_Req.io_Command = NSCMD_NVME_TRIM;
		io->iotd_Req.io_Length = nranges * sizeof(struct trimrange);
		io->iotd_Req.io_Data = (APTR)ranges;
		if ((trim.error = DoIO((struct IORequest *)io)))
			return FALSE;
	}

	for (i = 0; i < nranges; i++)
		trim.blocks += ranges[i].count >> volume.blocklogshift;
	trim.ranges += nranges;
	nranges = 0;
	__chkabort();
	return !aborting;
}

/* Each run of free blocks past the reserved area becomes one range of
 * sectors, except the blocks of the files in .DELDIR.
 */
void TrimFree(void)
{
	bitmap_t *bm = volume.mainbitmap;
	uint32 i, s, last = bm->stop - bm->start;

	if (stats.numerrors || !KeepDeldir())
		return;

	for (i = 0; i <= last; i++)
	{
		if (!FREEBIT(bm->map, i))
			continue;
		for (s = i; i < last && FREEBIT(bm->map, i + 1); i++)
			;
		ranges[nranges].sectorhi = 0;
		ranges[nranges].sectorlo = (volume.firstblock + bm->start + s) << volume.blocklogshift;
		ranges[nranges].count = (i - s + 1) << volume.blocklogshift;
		if (trim.test)
			volume.showmsg("Free blocks %lu to %lu\n", bm->start + s, bm->start + i);
		if (++nranges == TRIM_MAXRANGES && !TrimSend())
			return;
	}
	trim.done = !nranges || TrimSend();
}
