#!/usr/bin/env python3
"""pfsdoctor on damaged PFS3 volumes in WinUAE.

    python3 tests/pfsdoctor_damage.py --handler pfs3aio --doctor pfsdoctor/pfsdoctor [--scenario NAME ...]
    python3 tests/pfsdoctor_damage.py --handler pfs3aio-largefile --doctor pfsdoctor/pfsdoctor \
        --largefile tools/setlargefile

Runs in an amiga-winuae OS image: AMIGA_SYSTEM is the system directory it
boots, AMIGA_KICKSTART the ROM and AMIGA_KICKSTART_EXT its second half, if
any. The first boot formats a volume with the handler from the RDB, fills it
and checks it. Each scenario damages a copy of that volume, then one boot runs
pfsdoctor CHECK, REPAIR and CHECK again and lists the files. A scenario passes
when the first CHECK reports the damage, REPAIR fixes it, the second CHECK is
clean and no file is lost but those of a damaged dirblock or entry. On an
undamaged volume both CHECKs are clean and REPAIR fixes nothing. The deldir
slots of the rootblock extension have to match the deldir size after every
scenario. With --largefile the volume has 4096 byte blocks, so it is PFS\\2,
and setlargefile turns on its large file mode. With --setindexing the index
scenarios switch indexing on in their copy with setindexing before the
damage. The scenarios with their own run function test a question of pfsdoctor
and indexed directories with few free reserved blocks.
"""

import argparse
import hashlib
import os
import queue
import shutil
import signal
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from pfs3img import IXT_LEAF, MODE_INDEXING, Image, u16, u32

DOSTYPE = "0x50465303"
ROOTBLOCK = 2
DELENTRIES = 31
ID_PFS2_DISK = 0x50465302
MODE_LARGEFILE = 2048

FILL = """\
SYS:System/Format DRIVE PFS0: NAME Test QUICK NOICONS <RAM:enter >OUT:format.txt
{largefile}Copy C: PFS0:c ALL QUIET
MakeDir PFS0:d
{many}
Copy C:List PFS0:gone
Delete PFS0:gone QUIET
OUT:pfsdoctor PFS0: CHECK NONINTERACTIVE >OUT:check.txt
"""

DOCTOR = """\
OUT:pfsdoctor PFS0: CHECK NONINTERACTIVE >OUT:check1.txt
If WARN
Echo failed >OUT:check1.failed
EndIf
OUT:pfsdoctor PFS0: REPAIR NONINTERACTIVE >OUT:repair.txt
OUT:pfsdoctor PFS0: CHECK NONINTERACTIVE >OUT:check2.txt
If WARN
Echo failed >OUT:check2.failed
EndIf
"""

LIST = 'List PFS0: ALL FILES LFORMAT "%p%n %l" >OUT:list.txt\n'


# Damage on the host: each takes the image and returns what it changed and,
# for a damaged dirblock, the paths of the files it held.


def reserved_leak(path):
    """A free reserved block marked used."""
    img = Image(path)
    n = (img.lastreserved - img.firstreserved) // img.rescluster + 1
    blk = next(
        b
        for b in (img.firstreserved + t * img.rescluster for t in range(n - 1, 0, -1))
        if img.is_free(b)
    )
    img.close()
    reserved_bit(path, blk, False)
    return f"reserved block {blk} marked used"


def reserved_unallocated(path):
    """The first dirblock of /c marked free."""
    img = Image(path)
    blk = img.chain(img.lookup("c"))[0][1]
    img.close()
    reserved_bit(path, blk, True)
    return f"dirblock {blk} of /c marked free"


def data_leak(path):
    """A free data block marked used."""
    blk = main_bit(path, None)
    main_bit(path, blk, False)
    return f"data block {blk} marked used"


def data_unallocated(path):
    """The first data block of a file in /c marked free."""
    img = Image(path)
    an = next(
        an
        for _, _, ents in img.chain(img.lookup("c"))
        for _, typ, an in ents
        if typ < 0
    )
    blk = img.anode(an)[1]
    img.close()
    main_bit(path, blk, True)
    return f"data block {blk} of anode {an} marked free"


class BootStalled(RuntimeError):
    """A boot that did not reach its Startup-Sequence."""


def bootblock_id(path):
    """The bootblock lost its disk type."""
    poke(path, 0, b"\0\0\0\0")
    return "bootblock id cleared"


def volume_name(path):
    """The rootblock lost the volume name."""
    img = Image(path)
    off = ROOTBLOCK * img.secsize + 20
    img.close()
    poke(path, off, b"\0")
    return "volume name length 0"


def deldir_block(path):
    """The first deldir block lost its id."""
    img = Image(path)
    blk = u32(img.reserved(img.extension), 144)
    off = blk * img.secsize
    img.close()
    poke(path, off, b"\0\0")
    return f"id of deldir block {blk} cleared"


def extension_id(path):
    """The rootblock extension lost its id."""
    img = Image(path)
    off = img.extension * img.secsize
    img.close()
    poke(path, off, b"\0\0")
    return "rootblock extension id cleared"


def dirblock_id(path, nr=1):
    """The second dirblock of /d lost its id."""
    img = Image(path)
    _, blk, ents = img.chain(img.lookup("d"))[nr]
    off = blk * img.secsize
    img.close()
    poke(path, off, b"\0\0")
    return f"id of dirblock {blk} of /d cleared", {
        "PFS0:d/" + name for name, _, _ in ents
    }


def dirblock_head(path):
    """The first dirblock of /d lost its id."""
    return dirblock_id(path, 0)


def index_leaf(path):
    """A leaf of the index of /d lost its tag, so the index no longer agrees
    with the blocks of the directory."""
    img = Image(path)
    head = img.lookup("d")
    if img.dirindex("d") is None:
        img.close()
        raise RuntimeError("/d has no index")
    blk = [
        b
        for _, b, ents in img.chain(head)
        if ents and u16(img.reserved(b), 2) == IXT_LEAF
    ][-1]
    off = blk * img.secsize + 2
    img.close()
    poke(path, off, b"\0\0")
    return f"tag of leaf {blk} of /d cleared"


def index_chain_cut(path):
    """The anode after the first leaf of /d has no next, so the index names
    leaves that are not in the chain of the directory."""
    img = Image(path, write=True)
    chain = img.chain(img.lookup("d"))
    leaves = [an for an, b, _ in chain if u16(img.reserved(b), 2) == IXT_LEAF]
    if img.dirindex("d") is None or len(leaves) < 2:
        img.close()
        raise RuntimeError("/d has no index with more than one leaf")
    img.set_next(leaves[0], 0)
    img.close()
    return f"next of anode {leaves[0]} of /d cleared, leaves {leaves[1:]} cut off"


def index_chain_loop(path):
    """The anode after the second leaf of /d links back to the first, so the
    index names leaves behind the loop."""
    img = Image(path, write=True)
    chain = img.chain(img.lookup("d"))
    leaves = [an for an, b, _ in chain if u16(img.reserved(b), 2) == IXT_LEAF]
    if img.dirindex("d") is None or len(leaves) < 3:
        img.close()
        raise RuntimeError("/d has no index with more than two leaves")
    img.set_next(leaves[1], leaves[0])
    img.close()
    return f"anode {leaves[1]} of /d links to {leaves[0]}, leaves {leaves[2:]} cut off"


def deldir_size(path):
    """The rootblock extension gives the deldir more blocks than it has, and
    its roving pointer points behind the real ones."""
    img = Image(path)
    off = img.extension * img.secsize + 52
    img.close()
    poke(path, off, struct.pack(">HH", 30 * DELENTRIES, 31))
    return f"deldirsize 31, roving {30 * DELENTRIES}"


def deldir_roving(path):
    """The roving pointer of the deldir points behind its blocks, the size
    is right."""
    img = Image(path)
    off = img.extension * img.secsize + 52
    size = u16(img.reserved(img.extension), 54)
    img.close()
    poke(path, off, struct.pack(">H", size * DELENTRIES))
    return f"roving {size * DELENTRIES}"


def extension_id_uncommitted(path, ahead=1):
    """The rootblock extension lost its id, and a free reserved block holds
    a superblock from an update that never committed: newer than the
    rootblock, with an empty index."""
    img = Image(path)
    rootds = u32(img.sectors(ROOTBLOCK, 1), 8)
    sup = img.superindex[0]
    blk = next(
        b
        for b in range(
            img.lastreserved - img.rescluster, img.firstreserved, -img.rescluster
        )
        if img.is_free(b)
    )
    data = bytearray(img.reserved(sup)[:12]) + bytes(img.resblksize - 12)
    struct.pack_into(">I", data, 4, rootds + ahead)
    ext, secsize = img.extension, img.secsize
    img.close()
    poke(path, blk * secsize, bytes(data))
    poke(path, ext * secsize, b"\0\0")
    return f"rootblock extension id cleared, uncommitted superblock {blk}"


def extension_id_lost_rext(path):
    """The rootblock extension lost its id, and the newest backup is the
    extension of an update that never committed: free blocks with the
    datestamp of the rootblock, its deldir block 0 empty."""
    img = Image(path)
    rootds = u32(img.sectors(ROOTBLOCK, 1), 8)
    ext = img.extension
    rext = bytearray(img.reserved(ext))
    dd = img.reserved(u32(rext, 144))
    free = [
        b
        for b in range(
            min(ext + 64, img.lastreserved), img.firstreserved, -img.rescluster
        )
        if img.is_free(b)
    ]
    newext, newdd = free[0], free[1]
    deldir = bytearray(dd[:32]) + bytes(img.resblksize - 32)
    struct.pack_into(">I", deldir, 4, rootds)
    struct.pack_into(">I", rext, 8, rootds)
    struct.pack_into(">I", rext, 144, newdd)
    secsize = img.secsize
    img.close()
    poke(path, newdd * secsize, bytes(deldir))
    poke(path, newext * secsize, bytes(rext))
    poke(path, ext * secsize, b"\0\0")
    return f"rootblock extension id cleared, uncommitted extension {newext} with deldir {newdd}"


def extension_id_lost_update(path):
    """As extension_id_uncommitted, but the update was lost before a
    remount, whose first commit wrote the rootblock with the datestamp of
    the lost update."""
    return extension_id_uncommitted(path, ahead=0)


def filesize_high(path):
    """A file in /c gets bits 32-47 of its size in the extra fields of its
    directory entry, which no longer match its blocks."""
    img = Image(path)
    for _, blk, _ in img.chain(img.lookup("c")):
        b = bytearray(img.reserved(blk))
        o, end, hit = 20, 20, None
        while end < len(b) and b[end]:
            end += b[end]
        while o < end:
            size, typ, nl = b[o], struct.unpack_from(">b", b, o + 1)[0], b[o + 17]
            bare = (20 + nl + b[o + 18 + nl]) & ~1
            # no extra fields, or only their flags word, which is then 0
            if (
                typ < 0
                and (size == bare or size == bare + 2 and not u16(b, o + bare))
                and end + 4 < len(b)
            ):
                hit = o
                break
            o += size
        if hit is not None:
            break
    else:
        raise RuntimeError("no file entry in /c with room for extra fields")
    name = b[hit + 18 : hit + 18 + b[hit + 17]].decode("latin-1")
    # fsizex is the eleventh word of the extra fields, the flags word ends the entry
    entry = b[hit : hit + bare] + struct.pack(">HH", 1, 1 << 10)
    entry[0] = len(entry)
    b[hit:end] = entry + b[hit + size : end]
    off = blk * img.secsize
    img.close()
    poke(path, off, bytes(b[: end + len(entry) - size + 1]))
    return f"fsizex of /c/{name} 1", {"PFS0:c/" + name}


def deldir_filesize_high(path):
    """The deleted file gets bits 32-47 of its size in its deldir entry,
    which no longer match its blocks."""
    img = Image(path)
    blk = u32(img.reserved(img.extension), 144)
    dd = img.reserved(blk)
    o = next(
        32 + 32 * i
        for i in range((len(dd) - 32) // 32)
        if u32(dd, 32 + 32 * i) and dd[46 + 32 * i] < 16
    )
    name = dd[o + 15 : o + 15 + dd[o + 14]].decode("latin-1")
    off = blk * img.secsize + o + 30
    img.close()
    poke(path, off, struct.pack(">H", 1))
    return f"fsizex of deleted {name} 1"


def deldir_slots(path):
    """What is wrong with the deldir slots of the rootblock extension: a
    slot of the deldir has to name a used block, a slot behind it none."""
    img = Image(path)
    ext = img.reserved(img.extension)
    size, errs = u16(ext, 54), []
    for i in range(32):
        blk = u32(ext, 144 + 4 * i)
        if i < size and (not blk or img.is_free(blk)):
            errs.append(
                f"deldir slot {i} of {size} names "
                + (f"free block {blk}" if blk else "no block")
            )
        elif i >= size and blk:
            errs.append(
                f"deldir slot {i} behind the deldir of {size} names block {blk}"
            )
    roving = u16(ext, 52)
    if roving and roving >= size * DELENTRIES:
        errs.append(f"deldir roving {roving} behind the deldir of {size}")
    img.close()
    return errs


def deldirsize(path):
    img = Image(path)
    n = u16(img.reserved(img.extension), 54)
    img.close()
    return n


def deleted(path):
    """Names of the files in the deldir."""
    img = Image(path)
    ext = img.reserved(img.extension)
    names = []
    for i in range(min(u16(ext, 54), 32)):
        dd = img.reserved(u32(ext, 144 + 4 * i))
        for o in range(32, len(dd) - 31, 32):
            if u32(dd, o):
                names.append(dd[o + 15 : o + 15 + dd[o + 14]].decode("latin-1"))
    img.close()
    return sorted(names)


def superindex(path):
    img = Image(path)
    n = [b for b in img.superindex if b]
    img.close()
    return n


def dir_loop(path):
    """The last anode of /d links back to its first."""
    img = Image(path, write=True)
    head = img.lookup("d")
    last = img.chain(head)[-1][0]
    img.set_next(last, head)
    img.close()
    return f"anode {last} of /d links to {head}"


def reserved_bit(path, blk, free):
    img = Image(path)
    t = (blk - img.firstreserved) // img.rescluster
    off = ROOTBLOCK * img.secsize + 512 + 12 + t // 32 * 4
    img.close()
    set_bit(path, off, t % 32, free)


def main_bit(path, blk, free=False):
    """Sets the main bitmap bit of blk (set is free); with blk None returns
    a free block."""
    img = Image(path)
    rb = img.sectors(ROOTBLOCK, 1)
    perblock = (img.resblksize - 12) // 4
    first = img.lastreserved + 1

    def word(n):
        seq, w = divmod(n, perblock)
        index = img.reserved(u32(rb, 96 + 4 * (seq // perblock)))
        return u32(index, 12 + 4 * (seq % perblock)) * img.secsize + 12 + 4 * w

    if blk is None:
        # disksize counts device sectors
        n = (u32(rb, 84) * img.devsize // img.secsize - first) // 64
        while True:
            img.f.seek(img.base + word(n))
            w = struct.unpack(">I", img.f.read(4))[0]
            if w:
                img.close()
                return first + n * 32 + next(b for b in range(32) if w >> (31 - b) & 1)
            n += 1
    n, bit = divmod(blk - first, 32)
    off = word(n)
    img.close()
    set_bit(path, off, bit, free)


def set_bit(path, off, bit, free):
    """Bit of the bitmap word at partition offset off: set is free."""
    img = Image(path)
    off += img.base
    img.close()
    with open(path, "r+b") as f:
        f.seek(off)
        w = struct.unpack(">I", f.read(4))[0]
        m = 1 << (31 - bit)
        f.seek(off)
        f.write(struct.pack(">I", w | m if free else w & ~m))


def poke(path, off, data):
    img = Image(path)
    off += img.base
    img.close()
    with open(path, "r+b") as f:
        f.seek(off)
        f.write(data)


# error: in the first CHECK; fixed: in REPAIR; same: a value of the image
# that REPAIR has to bring back to the one of the undamaged volume;
# largefile: only on a large file volume, the others never see fsizex;
# powercut: the emulator is killed right after a copy instead, as at a power cut,
# and nothing may need repair.
# Scenarios that are not CHECK, REPAIR and CHECK of a damaged copy: each takes
# the machine, the name, the image and the switch to indexing and returns what
# it did and what went wrong.


def ask(m, name, hdf, script, keys):
    """REPAIR without a rootblock asks whether to build one. It has to end as
    a cancel and leave the block alone."""
    img = Image(hdf)
    off = img.base + ROOTBLOCK * img.secsize
    img.close()
    with open(hdf, "r+b") as f:
        f.seek(off)
        f.write(b"XXXX")
        f.seek(off)
        before = f.read(512)
    out = m.boot(name, hdf, script, keys=keys)
    errs = []
    if not (m.pressed if keys else "Rootblock not found" in text(out / "ask.txt")):
        errs.append("pfsdoctor did not ask")
    with open(hdf, "rb") as f:
        f.seek(off)
        if f.read(512) != before:
            errs.append("the rootblock was written")
    if not (out / "failed.txt").exists():
        errs.append("a cancelled REPAIR returned no error")
    return errs


def question_no_input(m, name, hdf, indexing_on):
    # to RAM: first, a question without an end would fill the disk of the host
    script = (
        "OUT:pfsdoctor PFS0: REPAIR <NIL: >RAM:ask.txt\nIf ERROR\nEcho failed >OUT:failed.txt\nEndIf\n"
        "Type RAM:ask.txt >OUT:ask.txt\n"
    )
    return "a question with input from NIL:", ask(m, name, hdf, script, None)


def question_ctrl_c(m, name, hdf, indexing_on):
    # In a shell with a window of its own. The console sends Ctrl-C to the last
    # task that wrote to it, so the output is not redirected.
    script = (
        'Echo "FailAt 1000" >RAM:ask\nEcho "OUT:pfsdoctor PFS0: REPAIR" >>RAM:ask\n'
        'Echo "If ERROR" >>RAM:ask\nEcho "Echo failed >OUT:failed.txt" >>RAM:ask\nEcho "EndIf" >>RAM:ask\n'
        'Echo "Echo ended >RAM:ended" >>RAM:ask\nEcho "EndShell" >>RAM:ask\n'
        "NewShell CON:0/0/640/200/Shell FROM RAM:ask\n"
        "Lab wait\nWait 1\nIf NOT EXISTS RAM:ended\nSkip wait BACK\nEndIf\n"
    )
    # a key first: a read of the console alone waits for the end of the line then
    return "Ctrl-C at a question", ask(m, name, hdf, script, "x ctrl+c")


def low_reserve(m, name, hdf, indexing_on, share, script):
    """A directory with a large index on a volume with free reserved blocks
    for share of its leaves; script has to leave the volume writable."""
    m.boot(
        name + "-fill",
        hdf,
        indexing_on
        + "MakeDir PFS0:big\n"
        + "".join(
            f'Echo "" >PFS0:big/file-{k * 7919 % 10000:04}-abcdefghijk\n'
            for k in range(700)
        )
        + 'Filenote PFS0:big/#? "{}" QUIET\n'.format("x" * 78)
        + "OUT:pfsdoctor PFS0: CHECK NONINTERACTIVE >OUT:check.txt\n",
    )
    img = Image(hdf)
    leaves = len(img.chain(img.lookup("big")))
    keep = int(leaves * share)
    free = [
        b
        for b in range(img.firstreserved, img.lastreserved + 1, img.rescluster)
        if img.is_free(b)
    ]
    off = img.base + ROOTBLOCK * img.secsize + 60
    img.close()
    for b in free[keep:]:
        reserved_bit(hdf, b, False)
    with open(hdf, "r+b") as f:
        f.seek(off)
        f.write(struct.pack(">I", keep))
    out = m.boot(
        name,
        hdf,
        script
        + "Echo after >PFS0:after\nType PFS0:after >OUT:after.txt\n"
        + DOCTOR
        + 'List PFS0:big FILES LFORMAT "%n" >OUT:big.txt\n'
        + 'List PFS0:big DIRS LFORMAT "%n" >OUT:bigdirs.txt\n',
        keys="super+v",
    )
    errs = []
    if not 30 < keep < leaves:
        errs.append(f"{keep} free blocks do not test {leaves} blocks")
    if text(out / "after.txt").strip() != "after":
        errs.append("a file created afterwards is not there")
    errs += [
        "CHECK: " + ln
        for ln in lines(out / "check1.txt", "ERROR:")
        if "reserved blocks not used but allocated" not in ln
    ]
    errs += ["second CHECK: " + ln for ln in lines(out / "check2.txt", "ERROR:")]
    if "Checking rootblock" not in text(out / "check2.txt"):
        errs.append("pfsdoctor did not run for check2.txt")
    return f"{leaves} blocks in /big, {keep} reserved blocks free", out, errs


def index_off_low(m, name, hdf, indexing_on):
    """Every leaf is copied when the index goes, more than there are free blocks."""
    what, out, errs = low_reserve(
        m, name, hdf, indexing_on, 0.5, "OUT:setindexing PFS0: OFF >OUT:off.txt\n"
    )
    if "indexes removed" not in text(out / "off.txt"):
        errs.append("OFF: " + text(out / "off.txt").strip().split("\n")[-1])
    if len(text(out / "big.txt").split()) != 700:
        errs.append("files of /big lost")
    img = Image(hdf)
    if img.options & MODE_INDEXING:
        errs.append("indexing is still on")
    left = [bn for _, bn, _ in img.chain(img.lookup("big")) if u16(img.reserved(bn), 2)]
    if left:
        errs.append(f"{len(left)} blocks of /big still belong to an index")
    img.close()
    return what + ", OFF", errs


def index_disk_full(m, name, hdf, indexing_on):
    """New directories until the volume is full, then room by deletes."""
    what, out, errs = low_reserve(
        m,
        name,
        hdf,
        indexing_on,
        0.35,
        "".join(f"MakeDir PFS0:big/dir-{k} >OUT:full-{k}.txt\n" for k in range(30))
        + "Delete PFS0:big/file-#? QUIET >OUT:delete.txt\n",
    )
    said = [text(out / f"full-{k}.txt") for k in range(30)]
    if "full" not in said[-1].lower():
        errs.append(f"the volume did not get full: {said[-1].strip()!r}")
    if "dir-0" not in text(out / "bigdirs.txt").split():
        errs.append("the new directories are not listed")
    if text(out / "big.txt").split():
        errs.append("a delete failed: " + text(out / "delete.txt").strip())
    return what + ", new directories until it is full, deletes", errs


SCENARIOS = [
    {"name": "clean"},
    {"name": "powercut", "powercut": True},
    {
        "name": "reserved-leak",
        "damage": reserved_leak,
        "error": "reserved blocks not used but allocated",
        "fixed": "reserved blocks not used but allocated",
    },
    {
        "name": "reserved-unallocated",
        "damage": reserved_unallocated,
        "error": "reserved blocks used but not allocated",
        "fixed": "reserved blocks used but not allocated",
    },
    {
        "name": "data-leak",
        "damage": data_leak,
        "error": "data blocks not used but allocated",
        "fixed": "data blocks not used but allocated",
    },
    {
        "name": "data-unallocated",
        "damage": data_unallocated,
        "error": "data blocks used but not allocated",
        "fixed": "data blocks used but not allocated",
    },
    {
        "name": "bootblock-id",
        "damage": bootblock_id,
        "error": "Bootblock has wrong ID",
        "fixed": "Bootblock had wrong ID",
    },
    {
        "name": "volume-name",
        "damage": volume_name,
        "error": "Volume has no name",
        "fixed": "Volume had no name",
    },
    {
        "name": "extension-id",
        "damage": extension_id,
        "error": "Extension block has wrong id",
        "fixed": "with backup",
        "same": deleted,
        "keys": "super+v",
    },
    {
        "name": "extension-id-uncommitted",
        "damage": extension_id_uncommitted,
        "error": "Extension block has wrong id",
        "fixed": "with backup",
        "same": superindex,
        "keys": "super+v",
        "largefile": True,
    },
    {
        "name": "extension-id-lost-rext",
        "damage": extension_id_lost_rext,
        "error": "Extension block has wrong id",
        "fixed": "with backup",
        "same": deleted,
        "keys": "super+v",
    },
    {
        "name": "extension-id-lost-update",
        "damage": extension_id_lost_update,
        "error": "Extension block has wrong id",
        "fixed": "with backup",
        "same": superindex,
        "keys": "super+v",
        "largefile": True,
    },
    {
        "name": "deldir-block",
        "damage": deldir_block,
        "error": "Deldirblock error",
        "fixed": "Deldir block 0 removed",
    },
    {
        "name": "deldir-size",
        "damage": deldir_size,
        "error": "Deldir size incorrect",
        "fixed": "Deldir size incorrect",
        "same": deldirsize,
    },
    {
        "name": "deldir-roving",
        "damage": deldir_roving,
        "error": "Deldir roving pointer outside the deldir",
        "fixed": "Deldir roving pointer outside the deldir",
    },
    {
        "name": "dir-loop",
        "damage": dir_loop,
        "error": "Directory anode chain loops",
        "fixed": "chain loops, cut",
    },
    {
        "name": "index-leaf",
        "damage": index_leaf,
        "indexing": True,
        "error": "Directory index does not agree with the directory blocks",
        "fixed": "Directory index dropped, the directory is scanned",
    },
    {
        "name": "index-chain-cut",
        "damage": index_chain_cut,
        "indexing": True,
        "error": "Directory index does not agree with the directory blocks",
        "fixed": "Directory blocks of the index put back into the chain",
    },
    {
        "name": "index-chain-loop",
        "damage": index_chain_loop,
        "indexing": True,
        "error": "Directory anode chain loops",
        "fixed": "Directory blocks of the index put back into the chain",
    },
    {
        "name": "dirblock-id",
        "damage": dirblock_id,
        "error": "Corrupt directory block",
        "fixed": "Removing corrupt directory block",
    },
    {
        "name": "dirblock-head",
        "damage": dirblock_head,
        "error": "Corrupt directory block",
        "fixed": "Removing corrupt directory block",
    },
    {
        "name": "filesize-high",
        "damage": filesize_high,
        "error": "Invalid filesize",
        "fixed": "Removing corrupt directory entry",
        "largefile": True,
    },
    {
        "name": "deldir-filesize-high",
        "damage": deldir_filesize_high,
        "error": "Delfile anode",
        "fixed": "Delfile anode",
        "largefile": True,
    },
    {"name": "question-no-input", "run": question_no_input},
    {"name": "question-ctrl-c", "run": question_ctrl_c},
    {
        "name": "index-off-low",
        "run": index_off_low,
        "indexing": True,
        "normal": True,
    },
    {
        "name": "index-disk-full",
        "run": index_disk_full,
        "indexing": True,
        "normal": True,
    },
]


class Machine:
    def __init__(self, work, tools, limit, slot=0):
        """tools are copied to OUT: of every boot. Each slot has its own
        system copy, for its Startup-Sequence, and its own X displays: a boot
        killed at a power cut leaves the lock of its display behind."""
        self.work, self.tools, self.limit = work, tools, limit
        self.sys = work / f"sys-{slot}"
        self.displays = iter(range(100 + 100 * slot, 200 + 100 * slot))
        if not self.sys.exists():
            shutil.copytree(os.environ["AMIGA_SYSTEM"], self.sys, symlinks=True)
            subprocess.run(["chmod", "-R", "u+w", str(self.sys)], check=True)
        self.rom = ["kickstart_rom_file={}".format(os.environ["AMIGA_KICKSTART"])]
        if os.environ.get("AMIGA_KICKSTART_EXT"):
            self.rom.append(
                "kickstart_ext_rom_file={}".format(os.environ["AMIGA_KICKSTART_EXT"])
            )

    def boot(self, name, hdf, script, kill=False, keys=None):
        """Boots the system with hdf on ide0, runs script and returns OUT:.
        The emulator gets SIGTERM, with kill SIGKILL, as at a power cut. keys
        are pressed when OUT: does not change for a while.
        A boot that stops before its Startup-Sequence, as the emulator on a
        busy host at times does, runs once more."""
        try:
            return self.boot_once(name, hdf, script, kill, keys)
        except BootStalled as e:
            print(f"{e}, once more", flush=True)
            return self.boot_once(name, hdf, script, kill, keys)

    def boot_once(self, name, hdf, script, kill, keys):
        d = self.work / name
        shutil.rmtree(d, ignore_errors=True)
        out = d / "out"
        out.mkdir(parents=True)
        for tool in self.tools:
            shutil.copyfile(tool, out / tool.name)
        (self.sys / "S/Startup-Sequence").write_text(
            "FailAt 1000\nMakeDir RAM:T RAM:ENV\nAssign >NIL: ENV: RAM:ENV\nAssign >NIL: T: RAM:T\n"
            'Echo "" >RAM:enter\nEcho "start" >OUT:log.txt\n'
            + script
            + 'Echo "DONE" >OUT:done\n'
        )
        cfg = d / "run.uae"
        # a 68040 at full speed, neither cycle-exact nor tied to real time
        cfg.write_text(
            "\n".join(
                [
                    "use_gui=no",
                    "chipset=aga",
                    "chipset_compatible=A1200",
                    "cpu_model=68040",
                    "fpu_model=68040",
                    "cpu_24bit_addressing=false",
                    "cpu_compatible=false",
                    "cycle_exact=false",
                    "cpu_speed=max",
                    "warp=true",
                    "chipmem_size=4",
                    "fastmem_size=8",
                    *self.rom,
                    "nr_floppies=0",
                    "floppy0type=-1",
                    "joyport1=none",
                    f"filesystem2=rw,OUT:OUT:{out},-128",
                    f"hardfile2=rw,DH1:{hdf},0,0,0,512,0,,ide0",
                    f"filesystem2=rw,Boot:Boot:{self.sys},10",
                    "",
                ]
            )
        )
        for sub in ("home", "xdg"):
            (d / sub).mkdir()
        # HOME and WINUAE_INI keep the settings of the user out
        env = dict(
            os.environ,
            HOME=str(d / "home"),
            WINUAE_INI=str(d / "home/winuae.ini"),
            XDG_RUNTIME_DIR=str(d / "xdg"),
            SDL_VIDEODRIVER="x11",
            SDL_AUDIODRIVER="dummy",
        )
        env.pop("WAYLAND_DISPLAY", None)
        with open(d / "winuae.log", "wb") as log:
            p = subprocess.Popen(
                [
                    "xvfb-run",
                    "-n",
                    str(next(self.displays)),
                    "-f",
                    str(d / "xauth"),
                    "winuae",
                    "-f",
                    str(cfg),
                ],
                env=env,
                stdout=log,
                stderr=log,
                start_new_session=True,
            )
        t0 = time.time()
        seen, keyed, self.pressed = None, t0, 0
        while (
            not (out / "done").exists()
            and time.time() - t0 < self.limit
            and p.poll() is None
        ):
            time.sleep(0.2)
            now = sorted((f.name, f.stat().st_size) for f in out.iterdir())
            if now != seen:
                seen, keyed = now, time.time()
            elif keys and time.time() - keyed > 15:
                keyed = time.time()
                self.pressed += 1
                subprocess.run(["xdotool", "key", *keys.split()], env=self.x11(d), check=False)
                print(f"{name}: no output for a while, pressed {keys}", flush=True)
        took = time.time() - t0
        if not (out / "done").exists():
            self.screenshot(d, out / "screen.png")
        self.stop(p, signal.SIGKILL if kill else signal.SIGTERM)
        if not (out / "done").exists():
            log = text(out / "log.txt").split()
            where = (
                "after its Startup-Sequence started"
                if log
                else "before its Startup-Sequence"
            )
            raise (RuntimeError if log else BootStalled)(
                f"boot {name} did not finish in {took:.0f} s, {where}, screen in {out / 'screen.png'}"
            )
        return out

    @staticmethod
    def x11(d):
        """Environment for an X client on the display the emulator of boot d runs on."""
        auth = subprocess.run(
            ["xauth", "-f", str(d / "xauth"), "list"],
            capture_output=True,
            text=True,
            check=False,
        ).stdout
        display = auth.split()[0].split("/unix")[-1] if auth else ""
        return dict(os.environ, DISPLAY=display, XAUTHORITY=str(d / "xauth"))

    @staticmethod
    def screenshot(d, png):
        """The screen of a boot that did not finish."""
        from PIL import ImageGrab

        env = Machine.x11(d)
        os.environ["XAUTHORITY"] = env["XAUTHORITY"]
        try:
            ImageGrab.grab(xdisplay=env["DISPLAY"]).save(png)
        except OSError as e:
            print(f"{d.name}: no screenshot, {e}", flush=True)

    @staticmethod
    def emulators(pgid):
        """Live WinUAE processes in the process group of xvfb-run."""
        pids = []
        for d in Path("/proc").iterdir():
            try:
                stat = (d / "stat").read_text()
            except OSError:
                continue
            name = stat[stat.index("(") + 1 : stat.rindex(")")]
            f = stat[stat.rindex(")") + 2 :].split()
            if name == "winuae" and f[0] != "Z" and int(f[2]) == pgid:
                pids.append(int(d.name))
        return pids

    @staticmethod
    def stop(p, sig):
        """The emulator first, so it exits before Xvfb goes."""
        for pid in Machine.emulators(p.pid):
            try:
                os.kill(pid, sig)
            except ProcessLookupError:
                pass
        t0 = time.time()
        while Machine.emulators(p.pid) and time.time() - t0 < 30:
            time.sleep(0.5)
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        p.wait()


def cores():
    """Physical cores this process may use: an emulator keeps more than one
    hardware thread busy. Capped by a cgroup CPU quota."""
    allowed = os.sched_getaffinity(0)
    seen, cpu, phys = set(), None, "0"
    for ln in Path("/proc/cpuinfo").read_text().splitlines():
        key, _, val = (x.strip() for x in ln.partition(":"))
        if key == "processor":
            cpu, phys = int(val), "0"
        elif key == "physical id":
            phys = val
        elif key == "core id" and cpu in allowed:
            seen.add((phys, val))
    n = len(seen) or len(allowed)
    try:
        quota, period = Path("/sys/fs/cgroup/cpu.max").read_text().split()
        if quota != "max":
            n = min(n, -(-int(quota) // int(period)))
    except (OSError, ValueError):
        pass
    return max(1, n)


def text(path):
    return path.read_text(errors="replace").replace("\r", "\n") if path.exists() else ""


def lines(path, prefix):
    return [ln for ln in text(path).splitlines() if ln.startswith(prefix)]


def run(m, sc, base, work, indexing_on):
    """Runs one scenario; returns what was damaged and what went wrong."""
    hdf = work / (sc["name"] + ".hdf")
    shutil.copyfile(base, hdf)
    if sc.get("run"):
        return sc["run"](m, sc["name"], hdf, indexing_on)
    errs = []
    if sc.get("indexing"):
        on = m.boot(sc["name"] + "-on", hdf, indexing_on)
        errs += ["indexed, CHECK: " + ln for ln in lines(on / "check0.txt", "ERROR:")]
    if sc.get("powercut"):
        m.boot(
            sc["name"] + "-copy",
            hdf,
            "Copy C: PFS0:c.bak ALL QUIET\nWait 5\n",
            kill=True,
        )
        what = "killed after a copy and its update"
    else:
        what = sc["damage"](hdf) if sc.get("damage") else "nothing"
    what, lost = what if isinstance(what, tuple) else (what, set())
    out = m.boot(sc["name"], hdf, DOCTOR + LIST, keys=sc.get("keys"))
    check1, repair = (
        lines(out / "check1.txt", "ERROR:"),
        lines(out / "repair.txt", "FIXED:"),
    )
    errs += [
        f"pfsdoctor did not run for {f}"
        for f in ("check1.txt", "repair.txt", "check2.txt")
        if "Checking rootblock" not in text(out / f)
    ]
    errs += [
        f"{f}: {ln}"
        for f in ("check1.txt", "repair.txt", "check2.txt")
        for ln in lines(out / f, "DOCTOR ERROR")
    ]
    if "error" in sc:
        if not any(sc["error"] in ln for ln in check1):
            errs.append("CHECK did not report '{}'".format(sc["error"]))
        if not any(sc["fixed"] in ln for ln in repair):
            errs.append("REPAIR did not report '{}'".format(sc["fixed"]))
    else:
        errs += ["CHECK: " + ln for ln in check1] + ["REPAIR: " + ln for ln in repair]
    # an error only from a check that did not finish
    for check in ("check1", "check2"):
        stopped = any(s in text(out / (check + ".txt")) for s in ("ABORTED", "Scan not finished"))
        if (out / (check + ".failed")).exists() != stopped:
            errs.append("return code of " + check)
    errs += ["second CHECK: " + ln for ln in lines(out / "check2.txt", "ERROR:")]
    have = set(text(out / "list.txt").splitlines())
    if not have:
        errs.append("no files listed")
    gone = sorted(
        f
        for f in set(text(work / "base/out/list.txt").splitlines()) - have
        if f.rsplit(" ", 1)[0] not in lost
    )
    if gone:
        errs.append(f"{len(gone)} files lost, e.g. {gone[0]}")
    kept = {f.rsplit(" ", 1)[0] for f in have} & lost
    if kept:
        errs.append(
            f"{len(kept)} files of the damaged block still listed, e.g. {min(kept)}"
        )
    errs += deldir_slots(hdf)
    if "same" in sc and sc["same"](hdf) != sc["same"](base):
        errs.append(
            "{} is {} after REPAIR, {} before the damage".format(
                sc["same"].__name__, sc["same"](hdf), sc["same"](base)
            )
        )
    return what, errs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--handler", required=True)
    ap.add_argument("--doctor", required=True)
    ap.add_argument(
        "--largefile",
        metavar="SETLARGEFILE",
        help="4096 byte blocks and large file mode, set with this setlargefile",
    )
    ap.add_argument(
        "--setindexing",
        metavar="SETINDEXING",
        help="run the index scenarios, switching indexing on with this setindexing",
    )
    ap.add_argument(
        "--work", help="default build/tests/pfsdoctor/<system>-<normal or largefile>"
    )
    ap.add_argument(
        "--scenario", action="append", help="run only this scenario, repeatable"
    )
    ap.add_argument(
        "--reuse",
        action="store_true",
        help="keep the volume of an earlier run with the same handler",
    )
    ap.add_argument(
        "--limit", type=int, default=600, help="seconds per boot (default 600)"
    )
    ap.add_argument(
        "--jobs",
        type=int,
        default=cores(),
        help="scenarios run at the same time (default: physical cores)",
    )
    a = ap.parse_args()

    for var in ("AMIGA_SYSTEM", "AMIGA_KICKSTART"):
        if not os.environ.get(var):
            sys.exit(f"{var} is not set, run in an amiga-winuae OS image")
    scenarios = [
        sc
        for sc in SCENARIOS
        if not sc.get("normal" if a.largefile else "largefile")
        and (a.setindexing or not sc.get("indexing"))
    ]
    names = [sc["name"] for sc in scenarios]
    for n in a.scenario or []:
        if n not in names:
            sys.exit("unknown scenario {}, known: {}".format(n, " ".join(names)))
    variant = "largefile" if a.largefile else "normal"
    work = Path(
        a.work
        or "build/tests/pfsdoctor/{}-{}".format(
            Path(os.environ["AMIGA_SYSTEM"]).name.lstrip(".") or "system", variant
        )
    ).resolve()
    work.mkdir(parents=True, exist_ok=True)
    tools = (
        [Path(a.doctor).resolve()]
        + ([Path(a.largefile).resolve()] if a.largefile else [])
        + ([Path(a.setindexing).resolve()] if a.setindexing else [])
    )
    # the CHECK inhibits the volume, which writes what setindexing changed
    indexing_on = (
        f"OUT:{Path(a.setindexing).name} PFS0: ON >OUT:setindexing.txt\n"
        "OUT:pfsdoctor PFS0: CHECK NONINTERACTIVE >OUT:check0.txt\n"
        if a.setindexing
        else ""
    )
    m = Machine(work, tools, a.limit)

    base, key = work / "base.hdf", work / "base.key"
    # the handler lives in the RDB of the volume
    made = f"{hashlib.sha256(Path(a.handler).read_bytes()).hexdigest()} {variant}"
    if not (a.reuse and base.exists() and key.exists() and key.read_text() == made):
        base.unlink(missing_ok=True)
        key.unlink(missing_ok=True)
        subprocess.run(
            [
                "rdbtool",
                "-f",
                str(base),
                "create",
                "size=32Mi",
                "+",
                "init",
                "rdb_cyls=10",
                "+",
                "add",
                "name=PFS0",
                "size=95%",
                "dostype=" + DOSTYPE,
                f"bs={4096 if a.largefile else 512}",
                "+",
                "fsadd",
                str(Path(a.handler).resolve()),
                "dostype=" + DOSTYPE,
            ],
            check=True,
            capture_output=True,
        )
        # /d spans several leaves of its index, which are larger with larger blocks
        many = "\n".join(
            f"Copy C:List TO PFS0:d/file-with-a-long-name-{i}"
            for i in range(240 if a.largefile else 120)
        )
        largefile = (
            f"OUT:{Path(a.largefile).name} PFS0: ENABLE >OUT:setlargefile.txt\n"
            if a.largefile
            else ""
        )
        out = m.boot("base", base, FILL.format(many=many, largefile=largefile) + LIST)
        bad = lines(out / "check.txt", "ERROR:")
        if bad or not text(out / "list.txt"):
            sys.exit("the filled volume is not clean:\n" + "\n".join(bad))
        key.write_text(made)
    img = Image(base)
    disktype = u32(img.sectors(ROOTBLOCK, 1), 0)
    img.close()
    large = disktype == ID_PFS2_DISK and bool(img.options & MODE_LARGEFILE)
    if large != bool(a.largefile):
        sys.exit(
            f"the volume is PFS\\{disktype & 0xFF}, options 0x{img.options:x}, not a {variant} volume"
        )

    failed = 0
    rows = [
        "{}, {} volume".format(Path(os.environ["AMIGA_SYSTEM"]).name, variant),
        "",
        "| scenario | damage | result |",
        "|---|---|---|",
    ]
    todo = [sc for sc in scenarios if not a.scenario or sc["name"] in a.scenario]
    machines = queue.Queue()
    machines.put(m)
    for slot in range(1, max(1, min(a.jobs, len(todo)))):
        machines.put(Machine(work, tools, a.limit, slot))

    def one(sc):
        mm = machines.get()
        try:
            return run(mm, sc, base, work, indexing_on)
        except Exception as e:  # noqa: BLE001
            return "", [f"{type(e).__name__}: {e}"]
        finally:
            machines.put(mm)

    with ThreadPoolExecutor(machines.qsize()) as pool:
        results = [pool.submit(one, sc) for sc in todo]
        for sc, res in zip(todo, results, strict=True):
            what, errs = res.result()
            failed += bool(errs)
            status = "FAIL" if errs else "ok  "
            print(f"{status} {sc['name']}: {what}", flush=True)
            for e in errs:
                print("     " + e, flush=True)
            rows.append(f"| {sc['name']} | {what} | {'<br>'.join(errs) or 'ok'} |")
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as f:
            f.write("\n".join(rows) + "\n\n")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
