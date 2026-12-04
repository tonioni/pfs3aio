#!/usr/bin/env python3
"""Read the directory structure of a PFS3 image, for the black-box tests.

    python3 tests/pfs3img.py IMAGE [PATH]

Finds the first partition of the RDB, reads the rootblock, the reserved
bitmap and the anodes, and lists the dirblock chain of PATH (default the root
directory): for each block its anode, its location and its number of entries.
On a PFS\\3 volume (MODE_INDEXING) it also checks the indexed directories:
check_index(PATH) lists every block whose place in the index is wrong.
"""

import struct
import sys

ROOTBLOCK = 2
ANODE_ROOTDIR = 5
MODE_SPLITTED_ANODES = 2
MODE_SUPERINDEX = 128
MODE_INDEXING = 8192
ID_DB = 0x4442
IXT_INDEX = 0xffff
IXT_ROOT = 0xfffe
IXT_LEAF = 0xfffd
IX_PLAIN = 0  # blocks with tag 0 behind the first block before the index is made


def u32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def u16(b, o):
    return struct.unpack_from(">H", b, o)[0]


def name_hash(name):
    """NameHash of directory.c: bytes uppercased as intltoupper does, h = h * 33 + c, 32 bits."""
    h = 0
    for c in name.encode("latin-1"):
        if 0x61 <= c <= 0x7a or 0xe0 <= c <= 0xf6 or 0xf8 <= c <= 0xfe:
            c -= 0x20
        h = (h * 33 + c) & 0xffffffff
    return h


def ixt_meta(tag):
    return tag >= IXT_ROOT


class Image:
    def __init__(self, path, write=False):
        # kept open for the life of the object, close() closes it
        self.f = open(path, "r+b" if write else "rb")  # noqa: SIM115
        self.part = self._partition()
        self.base, self.secsize, self.devsize = self.part
        rb = self.sectors(ROOTBLOCK, 1)
        self.options = u32(rb, 4)
        self.lastreserved = u32(rb, 52)
        self.firstreserved = u32(rb, 56)
        self.reserved_free = u32(rb, 60)
        self.resblksize = u16(rb, 64)
        self.disktype = u32(rb, 0)
        self.blocksfree = u32(rb, 68)
        self.alwaysfree = u32(rb, 72)
        self.disksize = u32(rb, 84)
        self.indexblocks = [u32(rb, 116 + 4 * i) for i in range(99)]
        self.extension = u32(rb, 88)
        self.super = bool(self.options & MODE_SUPERINDEX)
        self.split = bool(self.options & MODE_SPLITTED_ANODES)
        self.rescluster = self.resblksize // self.secsize
        # index_epoch: index and root blocks written before it are not valid
        self.epoch = u32(self.reserved(self.extension), 340) if self.extension else 0
        self.anodesperblock = (self.resblksize - 16) // 12
        self.indexperblock = (self.resblksize - 12) // 4
        if self.super:
            ext = self.reserved(self.extension)
            self.superindex = [u32(ext, 64 + 4 * i) for i in range(16)]

    def close(self):
        self.f.close()

    def _partition(self):
        """(byte offset, block size, device sector size) of the first partition."""
        for blk in range(16):
            self.f.seek(blk * 512)
            b = self.f.read(512)
            if b[:4] == b"RDSK":
                break
        else:
            raise ValueError("no RDB")
        part = u32(b, 28)
        self.f.seek(part * 512)
        p = self.f.read(512)
        if p[:4] != b"PART":
            raise ValueError("no PART block")
        env = [u32(p, 128 + 4 * i) for i in range(17)]
        sizeblock, surfaces, perblock, bpt, lowcyl = (
            env[1],
            env[3],
            env[4] or 1,
            env[5],
            env[9],
        )
        # a cylinder counts sectors, a filesystem block is SectorPerBlock of them
        return (
            lowcyl * surfaces * bpt * sizeblock * 4,
            sizeblock * 4 * perblock,
            sizeblock * 4,
        )

    def sectors(self, nr, n):
        self.f.seek(self.base + nr * self.secsize)
        return self.f.read(n * self.secsize)

    def reserved(self, nr):
        return self.sectors(nr, self.rescluster)

    def _anode_pos(self, nr):
        """File offset of anode nr."""
        if self.split:
            seqnr, offset = nr >> 16, nr & 0xFFFF
        else:
            seqnr, offset = divmod(nr, self.anodesperblock)
        idx, pos = divmod(seqnr, self.indexperblock)
        if self.super:
            sup, spos = divmod(idx, self.indexperblock)
            ib = self.reserved(u32(self.reserved(self.superindex[sup]), 12 + 4 * spos))
        else:
            ib = self.reserved(self.indexblocks[idx])
        ab = self.reserved(u32(ib, 12 + 4 * pos))
        if u32(ab, 8) != seqnr:
            raise ValueError(f"anode block {seqnr} has seqnr {u32(ab, 8)}")
        return self.base + u32(ib, 12 + 4 * pos) * self.secsize + 16 + 12 * offset

    def anode(self, nr):
        """(clustersize, blocknr, next) of anode nr."""
        self.f.seek(self._anode_pos(nr))
        return struct.unpack(">III", self.f.read(12))

    def set_next(self, nr, nxt):
        """Links anode nr to anode nxt (opened with write=True)."""
        self.f.seek(self._anode_pos(nr) + 8)
        self.f.write(struct.pack(">I", nxt))

    def entries(self, blk):
        """(name, type, anode) of the entries of a dirblock."""
        out, o = [], 20
        while o < len(blk) and blk[o]:
            size, typ = blk[o], struct.unpack_from(">b", blk, o + 1)[0]
            an = u32(blk, o + 2)
            nl = blk[o + 17]
            out.append((blk[o + 18 : o + 18 + nl].decode("latin-1"), typ, an))
            o += size
        return out

    def chain(self, head):
        """[(anode, blocknr, entries)] of the dirblocks of directory head."""
        out, nr, seen = [], head, set()
        while nr:
            if nr in seen:
                raise ValueError(f"anode chain loops at {nr}")
            seen.add(nr)
            _, blocknr, nxt = self.anode(nr)
            blk = self.reserved(blocknr)
            if u16(blk, 0) != ID_DB or u32(blk, 12) != head:
                raise ValueError(
                    f"block {blocknr} of directory {head} is not its dirblock"
                )
            out.append((nr, blocknr, self.entries(blk)))
            nr = nxt
        return out

    def is_index(self, blocknr):
        """Block blocknr is an index or root block of an indexed directory (PFS\\3)."""
        blk = self.reserved(blocknr)
        return bool(self.options & MODE_INDEXING) and ixt_meta(u16(blk, 2)) and not u16(blk, 20)

    def node(self, an):
        """(tag, [(key, anode)]) of the index or root block at anode an."""
        blk = self.reserved(self.anode(an)[1])
        return u16(blk, 2), [(u32(blk, 24 + 8 * i), u32(blk, 28 + 8 * i)) for i in range(u16(blk, 22))]

    def dirindex(self, path):
        """Shape of the index of a directory: (root items or None, index blocks), None without one."""
        first = self.reserved(self.chain(self.lookup(path))[0][1])
        ptr = u32(first, 8)
        if not ptr:
            return None
        tag, items = self.node(ptr)
        if tag != IXT_ROOT:
            return (None, 1)
        return (len(items), len({an for _, an in items}))

    def check_index(self, path):
        """Problems of the indexed directory path (MODE_INDEXING): [] if none."""
        head = self.lookup(path)
        ch = self.chain(head)
        bad = []
        first = self.reserved(ch[0][1])
        if u16(first, 2):
            bad.append("first block has tag %04x" % u16(first, 2))
        ptr = u32(first, 8)
        tags = {an: u16(self.reserved(bn), 2) for an, bn, _ in ch}
        # an index or root block has no entries; another handler may have written any tag
        meta = {an for an, _, ents in ch if ixt_meta(tags[an]) and not ents}
        stale = {an for an, bn, _ in ch if an in meta and u32(self.reserved(bn), 4) < self.epoch}
        if not ptr:
            # a directory of one block has no index yet
            if len(ch) > 1 + IX_PLAIN or any(tags[an] for an, _, _ in ch[1:]):
                bad.append("no index, the chain is scanned")
            return bad
        if ptr in stale or ptr not in meta:
            return bad + ["no index, the chain is scanned"]
        tag, items = self.node(ptr)
        if tag == IXT_ROOT:
            parts = items
        elif tag == IXT_INDEX:
            parts = [(0, ptr)]
        else:
            return bad + ["no index, the chain is scanned"]
        if stale & {an for _, an in parts}:
            return bad + ["no index, the chain is scanned"]
        if not parts:
            return bad + ["root block without items"]
        entries = {an: ents for an, _, ents in ch}
        leaves = {}
        for j, (rkey, ian) in enumerate(parts):
            rnext = parts[j + 1][0] if j + 1 < len(parts) else None
            # the key of a first item is not used
            if j > 1 and rkey <= parts[j - 1][0]:
                bad.append("root item %d key %08x not above the one before" % (j, rkey))
            if ian not in meta or tags[ian] != IXT_INDEX:
                bad.append("root item %d: anode %d is not an index block of the directory" % (j, ian))
                continue
            _, litems = self.node(ian)
            if not litems and len(parts) > 1:
                bad.append("index block %d without items" % ian)
            for i, (key, lan) in enumerate(litems):
                # an item takes from its key, the first one of an index block from its root item on
                lo = (None if j == 0 else rkey) if i == 0 else key
                hi = litems[i + 1][0] if i + 1 < len(litems) else rnext
                if i > 1 and key <= litems[i - 1][0]:
                    bad.append("index block %d item %d key %08x not above the one before" % (ian, i, key))
                if j and (i == 0 and key < rkey or i == 1 and key <= rkey):
                    bad.append("index block %d starts below its root item" % ian)
                if lan in leaves:
                    bad.append("leaf %d in the index twice" % lan)
                leaves[lan] = (lo, hi)
                if lan not in tags or tags[lan] != IXT_LEAF:
                    bad.append("item %08x: anode %d is not a leaf of the directory" % (key, lan))
                    continue
                keys = [name_hash(name) for name, _, _ in entries[lan]]
                if keys != sorted(keys):
                    bad.append("leaf %d not sorted by hash" % lan)
                for name, k in zip([n for n, _, _ in entries[lan]], keys):
                    if (lo is not None and k < lo) or (hi is not None and k >= hi):
                        bad.append("%r (%08x) in leaf %d outside %s..%s" % (name, k, lan, lo, hi))
        for an, _, ents in ch[1:]:
            # an empty block with tag 0 that the handler could not free yet
            if an in meta or (not tags[an] and not ents):
                continue
            if an not in leaves:
                bad.append("block %d tag %04x is no leaf of the index" % (an, tags[an]))
        return bad

    def lookup(self, path):
        """Head anode of the directory path."""
        head = ANODE_ROOTDIR
        for part in [p for p in path.split("/") if p]:
            for _, _, ents in self.chain(head):
                hit = [
                    an
                    for name, typ, an in ents
                    if name.lower() == part.lower() and typ > 0
                ]
                if hit:
                    head = hit[0]
                    break
            else:
                raise KeyError(path)
        return head

    def is_free(self, blocknr):
        """Reserved block blocknr is free in the reserved bitmap."""
        t = (blocknr - self.firstreserved) // self.rescluster
        bm = self.sectors(
            ROOTBLOCK, (512 + 12 + t // 32 * 4 + 4 + self.secsize - 1) // self.secsize
        )
        return bool(u32(bm, 512 + 12 + t // 32 * 4) >> (31 - t % 32) & 1)

    def bitmap_free(self):
        """Free reserved blocks counted in the reserved bitmap (bit set = free)."""
        n = (self.lastreserved - self.firstreserved) // self.rescluster + 1
        bm = self.sectors(
            ROOTBLOCK,
            (512 + 12 + (n + 31) // 32 * 4 + self.secsize - 1) // self.secsize + 1,
        )
        words = struct.unpack_from(f">{(n + 31) // 32}I", bm, 512 + 12)
        free = sum((w).bit_count() for w in words)
        extra = (n + 31) // 32 * 32 - n
        return free - (words[-1] & ((1 << extra) - 1)).bit_count() if extra else free


def main():
    img = Image(sys.argv[1])
    path = sys.argv[2] if len(sys.argv) > 2 else "/"
    ch = img.chain(img.lookup(path))
    for an, blocknr, ents in ch:
        print(f"anode {an:6d} block {blocknr:8d} entries {len(ents):3d}")
    empty = sum(1 for c in ch if not c[2])
    print(
        f"{len(ch)} blocks, {empty} empty; reserved free {img.reserved_free} (bitmap {img.bitmap_free()})"
    )
    if img.options & MODE_INDEXING:
        print(f"index: {img.check_index(path) or 'ok'}")


if __name__ == "__main__":
    main()
