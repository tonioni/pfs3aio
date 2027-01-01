/* RDB blocks and the handler form, shared by pfsupdate (Amiga) and rdbrescue
 * (Windows). The includer defines the types, CMD_READ, HUNK_*, FS_DONE,
 * FS_IOERR, FS_BADRDB, LONGS and DoBlk(cmd, blk, buf) on host order longs.
 */
static void SetSum(ULONG *b)
{
	ULONG i, s = 0;

	b[2] = 0;
	for (i = 0; i < b[1]; i++)
		s += b[i];
	b[2] = -s;
}

static BOOL Valid(ULONG *b, ULONG id)
{
	ULONG i, s = 0;

	/* the longs up to the next block, b[4], are used */
	if (b[0] != id || b[1] < 5 || b[1] > LONGS)
		return FALSE;
	for (i = 0; i < b[1]; i++)
		s += b[i];
	return s == 0;
}

/* Reads blk, the k-th block of an RDB chain, into b. Every block of the RDB
 * must lie at most at its high block: the new blocks go above it. */
static LONG Get(ULONG blk, ULONG k, ULONG high, ULONG id, ULONG *b)
{
	if (blk > high || k > high)
		return FS_BADRDB;
	if (!DoBlk(CMD_READ, blk, b))
		return FS_IOERR;
	return Valid(b, id) ? FS_DONE : FS_BADRDB;
}

/* The form every RDB loader reads, also brcm-sdhc 1.5 of Emu68 1.0, whose boot
 * hangs on an odd hunk size or another hunk type: one CODE hunk of an even
 * number of longs, RELOC32 into it, END as the last long. A cut file fails. */
static BOOL Form(ULONG *d, ULONG n)
{
	ULONG i, c;

	if (n < 9 || d[0] != HUNK_HEADER || d[1] || d[2] != 1 || d[3] || d[4] || !d[5] || d[5] & 1 ||
		d[5] > n - 9 || d[6] != HUNK_CODE || d[7] != d[5])
		return FALSE;
	i = 8 + d[5];
	if (d[i] == HUNK_RELOC32)
	{
		for (i++; i < n && (c = d[i]); i += c + 2)
			if (c >= n - i - 1 || d[i + 1])
				return FALSE;
		i++;
	}
	return i + 1 == n && d[i] == HUNK_END;
}
