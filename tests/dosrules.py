#!/usr/bin/env python3
"""Error codes and names the AmigaDOS packets of #59 expect, under AmiFUSE.

    uv run tests/dosrules.py [--driver pfs3aio] [--keep]

Each packet gets the whole path in one name, as dos.library sends it, so the
handler walks every part itself. A file in the middle of a path makes the
packet fail with ERROR_OBJECT_WRONG_TYPE, a missing directory with
ERROR_OBJECT_NOT_FOUND.

Needs amifuse and rdbtool.

Prints a line per check and, last, "== dosrules: <n> passed, <m> failed ==".
Exit status is 0 only if every check passed.
"""
import argparse
import os
import sys
import tempfile
from pathlib import Path

from amitools.vamos.lib.dos.Error import ERROR_OBJECT_NOT_FOUND, ERROR_OBJECT_WRONG_TYPE

TESTS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TESTS)
sys.path.insert(0, TESTS)

import largefile64 as L  # noqa: E402
from deldirloss import make_image  # noqa: E402
from manylinks import Volume, err  # noqa: E402

check = L.check


class PathPackets(Volume):
    """Packets with a full path relative to the root lock, each giving "ok" or the DOS error."""

    def __init__(self, b):
        super().__init__(b)
        b._neg_cache_ttl = 0  # the handler answers every lookup, not the bridge

    def locate(self, name):
        lock, res2 = self.b.locate(self.root, name)
        if lock:
            self.b.free_lock(lock)
        return self.reply((lock, res2))

    def mkdir(self, name):
        lock, res2 = self.b.create_dir(self.root, name)
        if lock:
            self.b.free_lock(lock)
        return self.reply((lock, res2))

    def open(self, name, send):
        b = self.b
        with b._lock:
            _, bname = b._alloc_bstr(name)
            fh = b._alloc_fh()
            _, pkt, _ = send(b.state, bname, self.root, fh)
            r = b._run_until_reply(pkt, "find")
        if r and r[0]:
            return fh, "ok"
        b._free_fh(fh)
        return None, self.reply(r)

    def newfile(self, name):
        fh, res = self.open(name, self.b.launcher.send_findoutput)
        if fh:
            self.b.close_file(fh)
        return res

    def delete(self, name):
        return self.reply(self.b.delete_object(self.root, name))

    def rename(self, name, to):
        return self.reply(self.b.rename_object(self.root, name, self.root, to))


def path_through_file(p):
    check("write blocker", p.put("/blocker", b"blocker"), "ok")
    wrong = err(ERROR_OBJECT_WRONG_TYPE)
    check("CreateDir blocker/sub", p.mkdir("blocker/sub"), wrong)
    check("Lock blocker/sub", p.locate("blocker/sub"), wrong)
    check("Open MODE_NEWFILE blocker/sub", p.newfile("blocker/sub"), wrong)
    check("DeleteFile blocker/sub", p.delete("blocker/sub"), wrong)
    check("Rename blocker/sub", p.rename("blocker/sub", "moved"), wrong)
    check("Rename blocker to blocker/sub", p.rename("blocker", "blocker/sub"), wrong)
    missing = err(ERROR_OBJECT_NOT_FOUND)
    check("CreateDir nodir/sub", p.mkdir("nodir/sub"), missing)
    check("Lock nodir/sub", p.locate("nodir/sub"), missing)
    check("blocker still read back", p.b.read_file("/blocker", 7, 0), b"blocker")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--driver", help="handler, default pfs3aio in the repository root")
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()

    driver = os.path.abspath(a.driver or os.path.join(ROOT, "pfs3aio"))
    if not os.path.isfile(driver):
        sys.exit("no driver: " + driver + " (make)")
    tmp = tempfile.mkdtemp(prefix="dosrules.", dir=L.scratch_dir())
    image = os.path.join(tmp, "dosrules.hdf")
    make_image(image, driver, L.PFS3_DOSTYPE)
    b = L.open_bridge(Path(image), Path(driver))
    try:
        p = PathPackets(b)
        path_through_file(p)
        b.free_lock(p.root)
    finally:
        b.flush_volume()
        b.close()
    if a.keep:
        print(image)
    else:
        os.remove(image)
        os.rmdir(tmp)
    L.report(os.path.basename(driver), "dosrules")
    sys.exit(1 if L.failed else 0)


if __name__ == "__main__":
    main()
