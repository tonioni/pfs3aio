#!/usr/bin/env python3
"""A root write that a power cut tore, under AmiFUSE.

    uv run tests/tornroot.py [--driver pfs3aio] [--blocksize 512] [--keep]

The rootblock and the reserved bitmap behind it go out in one write of several
sectors. Power that goes in the middle of it can leave the new rootblock in
front of the old bitmap, in which blocks in use are free: the next changes would
go over them. The handler sees it by the block of the rootblock extension, which
every commit moves to a free block.

- The disk with the first sector of the last root write and the rest of the one
  before it: every file has to read, a write and a delete have to be refused and
  nothing on the disk may change. The same with an unfinished delete in the
  rootblock extension, which a mount carries out.
- The disk with the whole root write has to take a file.

Needs amifuse and rdbtool.

Prints a line per check and, last, "== tornroot: <n> passed, <m> failed ==".
Exit status is 0 only if every check passed.
"""
import argparse
import os
import shutil
import struct
import sys
import tempfile
from pathlib import Path

TESTS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TESTS)
sys.path.insert(0, TESTS)

import largefile64 as L  # noqa: E402
from manylinks import Volume  # noqa: E402
from pfs3img import ANODE_ROOTDIR, ROOTBLOCK, Image  # noqa: E402

check = L.check
FILES, SIZE = 20, 3000
PP_FREEANODECHAIN = 3
TOBEDONE = 28               # offset of the unfinished operation in the extension
BITMAP = 512 + 12           # offset of the reserved bitmap in the root write


def fill(image, driver):
    """Writes the files, one commit each, and gives the root writes of the handler."""
    from amifuse.driver_runtime import BlockDeviceBackend as Backend
    i = Image(image)
    first = (i.base + ROOTBLOCK * i.secsize) // 512
    i.close()
    roots, write = [], Backend.write_blocks

    def watch(self, blk, data, num=1):
        if blk == first:
            roots.append(bytes(data))
        return write(self, blk, data, num)

    Backend.write_blocks = watch
    b = L.open_bridge(Path(image), Path(driver))
    try:
        v = Volume(b)
        for n in range(FILES):
            check("write F%02d" % n, v.put("/F%02d" % n, L.pattern(n, SIZE)), "ok")
            b.flush_volume()
        b.free_lock(v.root)
    finally:
        b.close()
        Backend.write_blocks = write
    return roots


def torn(image, driver, what):
    """Mounts the torn disk: it reads, and nothing is written to it."""
    before = Path(image).read_bytes()
    b = L.open_bridge(Path(image), Path(driver))
    try:
        v = Volume(b)
        good = sum(b.read_file("/F%02d" % n, SIZE, 0) == L.pattern(n, SIZE) for n in range(FILES))
        check(what + ": files that read back", good, FILES)
        check(what + ": a write is refused", v.put("/NEW", b"x"), "open: 213 Disk not validated")
        check(what + ": a delete is refused", v.delete(v.root, "F00"), "213 Disk not validated")
        b.free_lock(v.root)
    finally:
        b.close()
    check(what + ": the disk is as before", Path(image).read_bytes() == before, True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--driver", help="handler, default pfs3aio in source/")
    ap.add_argument("--blocksize", type=int, default=512)
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()

    driver = os.path.abspath(a.driver or os.path.join(ROOT, "pfs3aio"))
    if not os.path.isfile(driver):
        sys.exit("no driver: " + driver + " (make)")
    tmp = tempfile.mkdtemp(prefix="tornroot.", dir=L.scratch_dir())
    image, cut = os.path.join(tmp, "whole.hdf"), os.path.join(tmp, "torn.hdf")
    L.make_image(image, "16M", driver, a.blocksize)
    old, new = fill(image, driver)[-2:]
    lost = int.from_bytes(old[BITMAP:], "big") & ~int.from_bytes(new[BITMAP:], "big")
    check("blocks in use that are free in the old bitmap", lost.bit_count() > 0, True)

    shutil.copyfile(image, cut)
    i = Image(cut, write=True)
    i.f.seek(i.base + ROOTBLOCK * i.secsize + 512)
    i.f.write(old[512:])
    victim = {name: anode for name, _, anode in i.chain(ANODE_ROOTDIR)[0][2]}["F05"]
    ext = i.base + i.extension * i.secsize
    i.close()
    torn(cut, driver, "torn")

    with open(cut, "r+b") as f:
        f.seek(ext + TOBEDONE)
        f.write(struct.pack(">II", PP_FREEANODECHAIN, victim))
    torn(cut, driver, "torn, unfinished delete")

    b = L.open_bridge(Path(image), Path(driver))
    try:
        v = Volume(b)
        check("whole root write: a write", v.put("/NEW", b"x"), "ok")
        b.free_lock(v.root)
    finally:
        b.close()
    if a.keep:
        print(tmp)
    else:
        shutil.rmtree(tmp)
    L.report(os.path.basename(driver), "tornroot")
    sys.exit(1 if L.failed else 0)


if __name__ == "__main__":
    main()
