#!/usr/bin/env python3
"""Error codes and names the AmigaDOS packets of #59 expect, under AmiFUSE.

    uv run tests/dosrules.py [--driver pfs3aio] [--keep]

Each packet gets the whole path in one name, as dos.library sends it, so the
handler walks every part itself. A file in the middle of a path makes the
packet fail with ERROR_OBJECT_WRONG_TYPE, a missing directory with
ERROR_OBJECT_NOT_FOUND.

A name longer than the volume keeps, 31 characters or the fnsize set with
ACTION_SET_FNSIZE less one, is refused with ERROR_INVALID_COMPONENT_NAME by
every packet that creates a name. A lookup of such a name fails with
ERROR_OBJECT_NOT_FOUND, so dos.library goes on to the next directory of an
assign, and must not reach an entry whose name is its first characters. The
entries at the longest name are still there with their content after a
remount.

Two MODE_OLDFILE handles on one file may both write. One at the end of the
file on a block boundary reads what the other appended there, also in a new
anode apart from the old ones.

A hard link takes the size of its file when a handle closes, also a size
another handle made and this one changed back.

Needs amifuse and rdbtool.

Prints a line per check and, last, "== dosrules: <n> passed, <m> failed ==".
Exit status is 0 only if every check passed.
"""
import argparse
import os
import sys
import tempfile
from pathlib import Path

from amitools.vamos.lib.dos.Error import (
    ERROR_INVALID_COMPONENT_NAME, ERROR_OBJECT_NOT_FOUND, ERROR_OBJECT_WRONG_TYPE)

TESTS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TESTS)
sys.path.insert(0, TESTS)

import largefile64 as L  # noqa: E402
from deldirloss import make_image  # noqa: E402
from manylinks import Volume, err  # noqa: E402

check = L.check
ACTION_SET_FNSIZE = 2222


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

    def keep_open(self, name, mode):
        send = {"old": self.b.launcher.send_findinput, "rw": self.b.launcher.send_findupdate,
                "new": self.b.launcher.send_findoutput}[mode]
        return self.open(name, send)

    def update(self, name):
        fh, res = self.open(name, self.b.launcher.send_findupdate)
        if fh:
            self.b.close_file(fh)
        return res

    def fnsize(self, size):
        b = self.b
        with b._lock:
            pkt, _ = b.launcher.send_packet(b.state, ACTION_SET_FNSIZE, [L.ID_PFS2_DISK, size])
            b._run_until_reply(pkt, "fnsize")
            return b.mem.r32(pkt + 16)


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


def long_names(p, longest):
    keep_dir, keep_file = "d" + "a" * (longest - 1), "f" + "b" * (longest - 1)
    check("CreateDir at %d characters" % longest, p.mkdir(keep_dir), "ok")
    check("write a file at %d characters" % longest, p.put("/" + keep_file, b"victim"), "ok")
    bad, missing = err(ERROR_INVALID_COMPONENT_NAME), err(ERROR_OBJECT_NOT_FOUND)
    for n in sorted({longest + 1, 107, 108} - set(range(longest + 1))):
        d, f = keep_dir + "a" * (n - longest), keep_file + "b" * (n - longest)
        check("CreateDir at %d" % n, p.mkdir(d), bad)
        check("Open MODE_NEWFILE at %d" % n, p.newfile(f), bad)
        check("Open MODE_READWRITE at %d" % n, p.update(f), bad)
        check("Rename to %d" % n, p.rename(keep_file, f), bad)
        check("hard link at %d" % n, p.link(f, keep_file), bad)
        check("Lock at %d" % n, p.locate(f), missing)
        check("Lock through a directory at %d" % n, p.locate(d + "/x"), missing)
        check("Open MODE_NEWFILE through a directory at %d" % n, p.newfile(d + "/x"), missing)
        check("DeleteFile at %d" % n, p.delete(f), missing)
        check("Rename from %d" % n, p.rename(f, "x"), missing)
    return keep_dir, keep_file




def end_of_node(p):
    b = p.b
    for how in ("write", "seek"):
        name = "end" + how
        check("write %s" % name, p.put("/" + name, b""), "ok")
        first, _ = p.keep_open(name, "old")
        b.write_handle(first, L.pattern(1, 2048))
        if how == "seek":
            b.seek_handle(first, 0)
            b.seek_handle(first, 2048)
        other, _ = p.keep_open(name, "old")
        check("write a file after %s" % name, p.put("/after" + how, L.pattern(2, 4096)), "ok")
        b.seek_handle(other, 0, 1)
        data = L.pattern(3, 1000)
        b.write_handle(other, data)
        check("%s: read at the end of the node after the other handle appended" % name,
              b.read_handle(first, 100), data[:100])
        b.close_file(other)
        b.close_file(first)


def link_size(p):
    b = p.b
    check("write linked", p.put("/linked", L.pattern(4, 1000)), "ok")
    check("hard link to linked", p.link("link", "linked"), "ok")
    grow, _ = p.keep_open("linked", "old")
    cut, _ = p.keep_open("linked", "old")
    b.seek_handle(grow, 0, 1)
    b.write_handle(grow, L.pattern(5, 3000))
    b.close_file(grow)
    check("cut linked back to 1000 bytes", set_size(b, cut, 1000), 1000)
    b.close_file(cut)
    check("link size after the close", p.entries()["link"]["size"], 1000)




def set_size(b, fh, size):
    with b._lock:
        pkt, _ = b.launcher.send_set_file_size(b.state, fh, size)
        r = b._run_until_reply(pkt, "set_file_size")
    return r[0] if r else -1




def kept(b, keep_dir, keep_file, when):
    names = {e["name"] for e in b.list_dir_path("/")}
    check("both entries listed with their names " + when, {keep_dir, keep_file} <= names, True)
    check("file read back " + when, b.read_file("/" + keep_file, 6, 0), b"victim")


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
        short = long_names(p, 31)
        check("ACTION_SET_FNSIZE 107", p.fnsize(107), 107)
        wide = long_names(p, 106)
        end_of_node(p)
        link_size(p)
        b.free_lock(p.root)
    finally:
        b.flush_volume()
        b.close()
    b = L.open_bridge(Path(image), Path(driver))
    try:
        kept(b, *short, "after a remount")
        kept(b, *wide, "after a remount")
        check("link size after a remount", {e["name"]: e["size"] for e in b.list_dir_path("/")}.get("link"), 1000)
    finally:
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
