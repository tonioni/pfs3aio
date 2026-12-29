#!/usr/bin/env python3
"""Indexed directories (PFS\\3, MODE_INDEXING) under AmiFUSE.

    uv run tests/indexing.py [--driver pfs3aio-largefile] [--other pfs3aio] [--blocksize 512|4096]
                             [--files 600] [--big N]

The image is formatted as PFS\\1 (PFS\\2 with 4096 byte blocks) and
ACTION_SET_INDEXING switches it to PFS\\3. Files with mixed case and
international names are created, deleted, renamed (also to another case),
given comments and moved to another directory, and files are deleted, and
created, while a listing of their directory is half way through. After each step every name
is looked up as written, in upper and in lower case, and names that are not
there must not be found, and the listing must hold exactly the expected
names. tests/pfs3img.py checks the image. Once a directory has an index (one
of a single block has none), every block of it but the first and the index
and root blocks is a leaf of the index, whose names are sorted by hash within
the range of its item. A directory with --big files outgrows one index
block, so the index is split under a root block, then a third of the files
is deleted and as many created again, and an emptied directory drops its
index and the index and root blocks. An invalid index pointer (the first block of a
directory names itself) is dropped by the next add, which frees the index
and root blocks. Index and root blocks left in the chain of a directory
without an index pointer are freed by the next add. A directory block with
entries and the tag of an index block keeps its entries. Copies of the
image taken without a flush mount and find every name they list. The image
is mounted again in a new process. The PFS\\3 volume has no large files
until ACTION_SET_LARGEFILE switches them on, and it then mounts again with
both. --other, a build without large files, does not mount it then and
leaves it unchanged.

A PFS\\1 image (PFS\\2 with 4096 byte blocks) formatted by --other is used
without tags or an index. ACTION_SET_INDEXING switches that image to PFS\\3,
old and new names are found, a new directory gets an index, and --other
adds and renames files in it. Switched off, it is PFS\\1 again. --other renames files of a
directory that kept its index blocks, and switched on again every name is
found, as the old index is not used. The same with no update between the
steps.

On a volume with few free reserved blocks an index of more leaves than that
is dropped, by ACTION_SET_INDEXING and by an add that finds it invalid, and a
directory whose drop stopped half way is reindexed with every name found. An
index block and a leaf are split until the volume refuses a file as full.
After each the volume still takes an update.

With 4096 byte blocks an index block takes 509 items instead of 125, so the
directory with --big files needs more files to split its index.

Prints a line per check and, last, "== indexing: <n> passed, <m> failed ==".
"""
import argparse
import hashlib
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

TESTS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TESTS)
sys.path.insert(0, TESTS)

import largefile64 as L  # noqa: E402
from hardlink import make_link  # noqa: E402
from manylinks import Volume  # noqa: E402
from pfs3img import IX_PLAIN, IXT_LEAF, IXT_ROOT, Image, MODE_INDEXING, MODE_SUPERINDEX, name_hash, u32  # noqa: E402

check = L.check
ACTION_EXAMINE_OBJECT, ACTION_EXAMINE_NEXT, ACTION_SET_COMMENT = 23, 24, 28
ACTION_SET_LARGEFILE = 2223
ACTION_SET_INDEXING = 2224
SCANNED = "no index, the chain is scanned"
MODE_LARGEFILE = 2048
ERROR_DISK_FULL = 221
ERROR_OBJECT_IN_USE, ERROR_OBJECT_NOT_FOUND, ERROR_NO_MORE_ENTRIES = 202, 205, 232
ID_PFS3_DISK, ID_PFS2_DISK, ID_PFS_DISK = 0x50465303, 0x50465302, 0x50465301
BUFFERS = 10
BIG = {512: 8000, 4096: 60000}
# C1 before the switch on: more than the first block and 2 tag 0 blocks hold
OLDFILES = {512: 300, 4096: 1200}
OLD = {512: "PFS\\1", 4096: "PFS\\2"}    # what Format writes
SNAPS = 3
# letters in both cases, digits, international letters (0xc0..0xfe), and the
# bytes intltoupper leaves alone (0xd7, 0xdf, 0xf7, 0xff)
ALPHABET = ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-" +
            "".join(chr(c) for c in range(0xc0, 0x100)))


HASH_VECTORS = {
    "File00000.dat": 0x5dd03f77, "readme": 0xc44c6e6e, "MiXeD.CaSe": 0x06c27c61,
    "\xe4rger.txt": 0xdc9e0582, "\xc4RGER.TXT": 0xdc9e0582, "IMG_0001.JPG": 0x9a3070cc,
    "a": 0x00000041, "\xf7\xff\xdf\xe0\xfe\xf8": 0x52ae328b,
}


def upper(name):
    """intltoupper"""
    return "".join(chr(ord(c) - 0x20) if ("a" <= c <= "z" or "\xe0" <= c <= "\xf6" or "\xf8" <= c <= "\xfe")
                   else c for c in name)


def lower(name):
    return "".join(chr(ord(c) + 0x20) if ("A" <= c <= "Z" or "\xc0" <= c <= "\xd6" or "\xd8" <= c <= "\xde")
                   else c for c in name)


class Names:
    """Unique names, compared as intlcmp does."""

    def __init__(self, seed):
        self.rnd = random.Random(seed)
        self.used = set()

    def new(self):
        while True:
            n = "".join(self.rnd.choice(ALPHABET) for _ in range(self.rnd.randint(1, 30)))
            if upper(n) not in self.used:
                self.used.add(upper(n))
                return n


def make_image(path, driver, blocksize, size=None):
    if os.path.exists(path):
        os.remove(path)
    # 4096 byte blocks: room in the reserved area for the directory with --big files
    size = size or ("64M" if blocksize == 512 else "512M")
    subprocess.run(["rdbtool", "-f", path, "create", "size=" + size, "+", "init", "+",
                    "add", "name=DH0", "size=95%", "dostype=0x50465303", "bs=%d" % blocksize,
                    "num_buffer=%d" % BUFFERS],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    env = dict(os.environ, FI_CMD="none")
    r = subprocess.run([sys.executable, os.path.join(TESTS, "fi.py"), "format", path, "DH0", "V",
                        "--driver", driver], env=env, capture_output=True, text=True)
    if "format complete" not in (r.stdout + r.stderr).lower():
        sys.exit("format failed:\n" + r.stdout + r.stderr)


def image_check(image, dirs, tag):
    img = Image(image)
    try:
        check("%s: PFS\\3 with MODE_INDEXING" % tag, (img.disktype, bool(img.options & MODE_INDEXING)),
              (ID_PFS3_DISK, True))
        for d in dirs:
            bad = img.check_index("/" + d)
            check("%s: %s index" % (tag, d), bad[:4], [])
        check("%s: reserved bitmap agrees with the rootblock" % tag, img.bitmap_free(), img.reserved_free)
    finally:
        img.close()


class Dir:
    def __init__(self, b, v, name):
        self.b, self.v, self.name = b, v, name
        lock, _ = b.create_dir(v.root, name)
        b.free_lock(lock)  # exclusive
        self.files = {}  # upper -> name as written

    def lock(self):
        lock, _ = self.b.locate(0, self.name)
        return lock

    def create(self, names):
        bad = [n for n in names if self.v.put("/%s/%s" % (self.name, n), b"") != "ok"]
        for n in names:
            self.files[upper(n)] = n
        return bad

    def lookups(self, tag, missing, step=1):
        """Every name, or every step-th, as written, upper and lower case; missing names not found."""
        b = self.b
        lock = self.lock()
        bad = []
        for n in list(self.files.values())[::step]:
            for form in {n, upper(n), lower(n)}:
                fl, err = b.locate(lock, form)
                if fl:
                    b.free_lock(fl)
                else:
                    bad.append((form, err))
        check("%s: %s every name found" % (tag, self.name), bad[:3], [])
        bad = []
        for n in missing:
            if upper(n) in self.files:
                continue
            fl, err = b.locate(lock, n)
            if fl:
                b.free_lock(fl)
                bad.append(n)
            elif err != ERROR_OBJECT_NOT_FOUND:
                bad.append((n, err))
        check("%s: %s missing names not found" % (tag, self.name), bad[:3], [])
        b.free_lock(lock)
        listed = sorted(upper(e["name"]) for e in b.list_dir_path("/" + self.name))
        check("%s: %s listing" % (tag, self.name), listed == sorted(self.files), True)


def set_comment(b, lock, name, comment):
    with b._lock:
        _, nb = b._alloc_bstr(name)
        _, cb = b._alloc_bstr(comment)
        b.launcher.send_packet(b.state, ACTION_SET_COMMENT, [0, lock, nb, cb])
        r = b._run_until_replies()
    return bool(r and r[-1][2])


def examine_name(b, lock):
    fib = b.vh.alloc.alloc_memory(L.FIB64, label="FIB")
    with b._lock:
        b.launcher.send_packet(b.state, ACTION_EXAMINE_OBJECT, [lock, fib.addr >> 2])
        r = b._run_until_replies()
    if not r or not r[-1][2]:
        return None
    mem, a = b.mem, fib.addr
    return bytes(mem.r8(a + 9 + i) for i in range(mem.r8(a + 8))).decode("latin-1")


def snapshot_name(image, i):
    return "%s.snap%d" % (image, i)


def run(b, image, n, big):
    check("switched on", indexing_packet(b, 1), (True, 1))
    v = Volume(b)
    nm = Names(1)
    rnd = random.Random(2)
    missing = [nm.new() for _ in range(200)]
    d1, d2, d3 = Dir(b, v, "D1"), Dir(b, v, "D2"), Dir(b, v, "D3")

    check("D1: create %d files" % n, d1.create([nm.new() for _ in range(n)]), [])
    shutil.copyfile(image, snapshot_name(image, 1))
    b.flush_volume()
    d1.lookups("create", missing)
    image_check(image, ["D1"], "create")

    lock = d1.lock()
    gone = rnd.sample(sorted(d1.files.values()), n // 3)
    check("D1: delete a third", [f for f in gone if v.delete(lock, f) != "ok"][:3], [])
    for f in gone:
        del d1.files[upper(f)]
    shutil.copyfile(image, snapshot_name(image, 2))
    b.flush_volume()
    d1.lookups("delete", missing + gone)
    image_check(image, ["D1"], "delete")

    # renames within the directory: new names, and the same name in another case
    old = rnd.sample(sorted(d1.files.values()), len(d1.files) // 4)
    bad = []
    for i, f in enumerate(old):
        to = (lower(f) if f != lower(f) else upper(f)) if i % 3 == 0 else nm.new()
        if v.rename(lock, f, lock, to) != "ok":
            bad.append(f)
            continue
        del d1.files[upper(f)]
        d1.files[upper(to)] = to
    check("D1: rename a quarter", bad[:3], [])
    # a lock on a file that gets renamed into another block follows it
    f = sorted(d1.files.values())[0]
    fl, _ = b.locate(lock, f)
    to = nm.new()
    check("D1: rename a locked file", v.rename(lock, f, lock, to), "ok")
    del d1.files[upper(f)]
    d1.files[upper(to)] = to
    check("D1: the lock names the renamed file", examine_name(b, fl), to)
    b.free_lock(fl)
    # comments make entries longer
    com = rnd.sample(sorted(d1.files.values()), len(d1.files) // 5)
    check("D1: comments", [f for f in com if not set_comment(b, lock, f, "c" * rnd.randint(20, 70))][:3], [])
    b.free_lock(lock)
    b.flush_volume()
    d1.lookups("rename", missing + old)
    image_check(image, ["D1"], "rename")

    # move to another directory
    lock, dlock = d1.lock(), d2.lock()
    moved = rnd.sample(sorted(d1.files.values()), len(d1.files) // 4)
    check("D1: move a quarter to D2", [f for f in moved if v.rename(lock, f, dlock, f) != "ok"][:3], [])
    for f in moved:
        del d1.files[upper(f)]
        d2.files[upper(f)] = f
    b.free_lock(lock)
    b.free_lock(dlock)
    # fill the gaps again
    check("D1: create again", d1.create([nm.new() for _ in range(n // 3)]), [])
    shutil.copyfile(image, snapshot_name(image, 3))
    b.flush_volume()
    d1.lookups("move", missing)
    d2.lookups("move", missing)
    image_check(image, ["D1", "D2"], "move")

    # deletes while a listing is half way through
    check("D3: create %d files" % n, d3.create([nm.new() for _ in range(n)]), [])
    keep = set(rnd.sample(sorted(d3.files), 5))
    lock = d3.lock()
    ls = Lister(b, "D3")
    seen = [ls.next()[0] for _ in range(n // 4)]
    gone = [f for u, f in d3.files.items() if u not in keep]
    check("D3: delete while listed", [f for f in gone if v.delete(lock, f) != "ok"][:3], [])
    for f in gone:
        del d3.files[upper(f)]
    rest = []
    while True:
        name, err = ls.next()
        if name is None:
            break
        rest.append(name)
    ls.close()
    b.free_lock(lock)
    check("D3: listing ends with %d" % ERROR_NO_MORE_ENTRIES, err, ERROR_NO_MORE_ENTRIES)
    check("D3: listed after the deletes are kept files", [f for f in rest if upper(f) not in keep], [])
    check("D3: no file listed twice", len(seen + rest), len(set(seen + rest)))
    b.flush_volume()
    d3.lookups("listing", missing)
    image_check(image, ["D3"], "listing")

    # creates while a listing is half way through: leaf splits move entries
    # behind the listing, which still returns every old file once
    d6 = Dir(b, v, "D6")
    check("D6: create %d files" % n, d6.create([nm.new() for _ in range(n)]), [])
    old = set(d6.files.values())
    ls = Lister(b, "D6")
    seen = [ls.next()[0] for _ in range(n // 3)]
    check("D6: create while listed", d6.create([nm.new() for _ in range(2 * n)]), [])
    rest = []
    while True:
        name, err = ls.next()
        if name is None:
            break
        rest.append(name)
    ls.close()
    listed = seen + rest
    check("D6: listing ends with %d" % ERROR_NO_MORE_ENTRIES, err, ERROR_NO_MORE_ENTRIES)
    check("D6: every old file listed", sorted(old - set(listed))[:3], [])
    check("D6: no file listed twice", len(listed), len(set(listed)))
    b.flush_volume()
    d6.lookups("created while listed", missing)
    image_check(image, ["D6"], "created while listed")

    # hard links next to their targets: an add into a leaf moves the target's
    # entry, and the link must still name the target
    d7 = Dir(b, v, "D7")
    data = {f: f.encode("latin-1") * 3 for f in [nm.new() for _ in range(n)]}
    check("D7: create %d files with data" % n, [f for f in data if v.put("/D7/" + f, data[f]) != "ok"][:3], [])
    d7.files.update({upper(f): f for f in data})
    lock = d7.lock()
    links = {}
    for t in rnd.sample(sorted(data), 60):
        name = nm.new()
        target, _ = b.locate(lock, t)
        with b._lock:
            _, bname = b._alloc_bstr(name)
            b.launcher.send_packet(b.state, L.ACTION_MAKE_LINK, [lock, bname, target, L.LINK_HARD])
            r = b._run_until_replies()
        b.free_lock(target)
        if r and r[-1][2]:
            links[name] = t
            d7.files[upper(name)] = name
    check("D7: make 60 hard links", len(links), 60)
    check("D7: links read as their targets",
          [ln for ln, t in links.items() if b.read_file("/D7/" + ln, len(data[t]), 0) != data[t]][:3], [])
    check("D7: targets keep their data", [t for t in data if b.read_file("/D7/" + t, len(data[t]), 0) != data[t]][:3], [])
    gone = sorted(links)[:30]
    check("D7: delete half of the links", [ln for ln in gone if v.delete(lock, ln) != "ok"][:3], [])
    for ln in gone:
        del d7.files[upper(ln)]
        del links[ln]
    b.free_lock(lock)
    check("D7: the other links still read", [ln for ln, t in links.items()
                                              if b.read_file("/D7/" + ln, len(data[t]), 0) != data[t]][:3], [])
    b.flush_volume()
    d7.lookups("links", missing)
    image_check(image, ["D7"], "links")

    # a small directory has no index block until its plain blocks are full
    d5 = Dir(b, v, "D5")
    img = Image(image)
    small, failed = None, []
    for i in range(1, 400):
        failed += d5.create([nm.new()])
        b.flush_volume()
        img.close()
        img = Image(image)
        chain = img.chain(img.lookup("/D5"))
        if any(img.is_index(bn) for _, bn, _ in chain):
            small = (i, len(chain))
            break
        if i == 1:
            check("D5: one file, one block", len(chain), 1)
    img.close()
    check("D5: create one by one", failed[:3], [])
    check("D5: the index comes with the block after %d plain blocks" % IX_PLAIN,
          small and small[1], 1 + IX_PLAIN + 2)
    d5.lookups("small", missing)
    image_check(image, ["D5"], "small")
    # emptied again, it drops the index and its blocks
    lock = d5.lock()
    gone = sorted(d5.files.values())
    check("D5: delete every file", [f for f in gone if v.delete(lock, f) != "ok"][:3], [])
    b.free_lock(lock)
    d5.files = {}
    b.flush_volume()
    img = Image(image)
    chain = img.chain(img.lookup("/D5"))
    check("D5: emptied, no index", (img.dirindex("/D5"), [bn for _, bn, _ in chain if img.is_index(bn)]), (None, []))
    img.close()
    check("D5: create again", d5.create([nm.new() for _ in range(i)]), [])
    b.flush_volume()
    d5.lookups("small again", missing + gone)
    image_check(image, ["D5"], "small again")

    if big:
        d4 = Dir(b, v, "D4")
        check("D4: create %d files" % big, d4.create([nm.new() for _ in range(big)]), [])
        b.flush_volume()
        img = Image(image)
        shape = img.dirindex("/D4")
        img.close()
        check("D4: the index is split under a root block", bool(shape and shape[0] and shape[1] > 1), True)
        print("D4: root items %s, %s index blocks" % shape if shape else "D4: no index")
        d4.lookups("big", missing)
        image_check(image, ["D4"], "big")
        lock = d4.lock()
        gone = rnd.sample(sorted(d4.files.values()), big // 3)
        check("D4: delete a third", [f for f in gone if v.delete(lock, f) != "ok"][:3], [])
        b.free_lock(lock)
        for f in gone:
            del d4.files[upper(f)]
        check("D4: create again", d4.create([nm.new() for _ in range(big // 3)]), [])
        b.flush_volume()
        d4.lookups("big, deleted and refilled", missing + gone)
        image_check(image, ["D4"], "big, refilled")
        # thinned out: leaves under a third full go into the next one
        img = Image(image)
        before = len(img.chain(img.lookup("/D4")))
        img.close()
        lock = d4.lock()
        gone = rnd.sample(sorted(d4.files.values()), len(d4.files) * 4 // 5)
        check("D4: delete four fifths", [f for f in gone if v.delete(lock, f) != "ok"][:3], [])
        b.free_lock(lock)
        for f in gone:
            del d4.files[upper(f)]
        b.flush_volume()
        d4.lookups("big, thinned", missing + gone)
        image_check(image, ["D4"], "big, thinned")
        img = Image(image)
        after = len(img.chain(img.lookup("/D4")))
        img.close()
        check("D4: thinned, the leaves merged (%d of %d blocks left)" % (after, before), after * 2 < before, True)
        lock = d4.lock()
        check("D4: delete every file", [f for f in sorted(d4.files.values()) if v.delete(lock, f) != "ok"][:3], [])
        b.free_lock(lock)
        d4.files = {}
        b.flush_volume()
        img = Image(image)
        chain = img.chain(img.lookup("/D4"))
        check("D4: emptied, no index, root or blocks behind the first",
              (img.dirindex("/D4"), len(chain)), (None, 1))
        img.close()
        image_check(image, ["D4"], "big, emptied")
    return {d.name: d.files for d in (d1, d2, d3)}


class Lister:
    """ExNext on a directory lock, one entry per call."""

    def __init__(self, b, path):
        self.b = b
        self.lock, _ = b.locate(0, path)
        self.fib = b.vh.alloc.alloc_memory(L.FIB64, label="FIB")
        self.send(ACTION_EXAMINE_OBJECT)

    def send(self, ptype):
        b = self.b
        with b._lock:
            b.launcher.send_packet(b.state, ptype, [self.lock, self.fib.addr >> 2])
            r = b._run_until_replies()
        if not r or not r[-1][2]:
            return None, r[-1][3] if r else -1
        mem, a = b.mem, self.fib.addr
        return bytes(mem.r8(a + 9 + i) for i in range(mem.r8(a + 8))).decode("latin-1"), 0

    def next(self):
        return self.send(ACTION_EXAMINE_NEXT)

    def close(self):
        self.b.free_lock(self.lock)


def reread(b, tag):
    """Another process: every listed name is found, in every case. A copy
    taken without a flush may predate a directory."""
    v = Volume(b)
    missing = [Names(9).new() for _ in range(100)]
    there = {e["name"] for e in b.list_dir_path("/")}
    if tag != "reread" and "D1" not in there:
        check("%s: none of D1 to D3 written yet" % tag, sorted(there & {"D2", "D3"}), [])
    for name in ("D1", "D2", "D3"):
        if name not in there and tag != "reread":
            continue
        d = Dir.__new__(Dir)
        d.b, d.v, d.name = b, v, name
        d.files = {upper(e["name"]): e["name"] for e in b.list_dir_path("/" + name)}
        if tag == "reread":
            check("%s: %s lists files" % (tag, name), len(d.files) > 0, True)
        d.lookups(tag, missing)
    top = "D1" if "D1" in there else ""
    check("%s: write a file" % tag, v.put("/%s/NEW" % top if top else "/NEW", b"x"), "ok")
    lock, _ = b.locate(0, top)
    check("%s: delete it" % tag, v.delete(lock, "NEW"), "ok")
    b.free_lock(lock)


def set_largefile(b):
    """ACTION_SET_LARGEFILE on PFS\\3: large files are independent of hashing."""
    with b._lock:
        b.launcher.send_packet(b.state, ACTION_SET_LARGEFILE, [ID_PFS2_DISK, 1])
        r = b._run_until_replies()
    check("large files: ACTION_SET_LARGEFILE succeeds, flag on", (bool(r and r[-1][2]), r[-1][3] if r else None), (True, 1))


def dropped(b):
    """D1 with an invalid index pointer: lookups scan, an add drops the index."""
    v = Volume(b)
    d = Dir.__new__(Dir)
    d.b, d.v, d.name = b, v, "D1"
    d.files = {upper(e["name"]): e["name"] for e in b.list_dir_path("/D1")}
    nm = Names(11)
    nm.used |= set(d.files)
    missing = [nm.new() for _ in range(100)]
    d.lookups("invalid index", missing)
    check("invalid index: create 300 files", d.create([nm.new() for _ in range(300)]), [])
    b.flush_volume()
    d.lookups("index dropped", missing)


def auto_reindex(b, image):
    """D1 lost its index: a lookup notes it, and the handler reindexes it
    while the volume is idle, without a packet that asks for it."""
    v = Volume(b)
    d = listed_dir(b, v, "D1")
    missing = [Names(16).new() for _ in range(100)]
    d.lookups("auto reindex, before", missing)
    # timer replies without a packet, as a mount has them
    b.start_idle_timers()
    state = None
    try:
        for _ in range(6):
            time.sleep(10)
            b.flush_volume()
            img = Image(image)
            try:
                state = (img.dirindex("/D1") is not None, img.check_index("/D1")[:3])
            finally:
                img.close()
            if state[0]:
                break
    finally:
        b.stop_idle_timers()
    check("auto reindex: D1 has a valid index again", state, (True, []))
    d.lookups("auto reindex, after", missing)


def lost_extension(b):
    """D1 with leaves swapped in its index, on a volume whose rootblock
    extension is lost: the handler makes a new one whose epoch leaves the
    old index unused, so the chain is read and every name found. The error
    soft-protects the volume, as any error does, so a flush is refused."""
    v = Volume(b)
    d = listed_dir(b, v, "D1")
    d.lookups("lost extension", [Names(17).new() for _ in range(100)])
    try:
        b.flush_volume()
        refused = False
    except OSError:
        refused = True
    check("lost extension: soft protected, flush refused", refused, True)


def flushed(b):
    try:
        b.flush_volume()
        return True
    except OSError:
        return False


def image_get(image, fn):
    img = Image(image)
    try:
        return fn(img)
    finally:
        img.close()


def leaves(image, name):
    """Blocks of the directory with the tag of a leaf."""
    return image_get(image, lambda img: sum(
        int.from_bytes(img.reserved(bn)[2:4], "big") == IXT_LEAF for _, bn, _ in img.chain(img.lookup("/" + name))))


def fill_reserved(b, v, image, want):
    """Directories in FILL until want reserved blocks are free, or one is refused."""
    lock, _ = b.locate(0, "FILL")
    n = 0
    while (left := image_get(image, lambda img: img.reserved_free) - want) > 0:
        for _ in range(left // 2 if left > 12 else 1):
            sub, err = b.create_dir(lock, "%x-%d" % (left, n))
            n += 1
            if not sub:
                b.free_lock(lock)
                return err
            b.free_lock(sub)
        b.flush_volume()
    b.free_lock(lock)
    return 0


def empty_reserved(b, v, count):
    """Deletes count directories of FILL."""
    lock, _ = b.locate(0, "FILL")
    for e in b.list_dir_path("/FILL")[:count]:
        v.delete(lock, e["name"])
    b.free_lock(lock)
    b.flush_volume()


def low_drop(b, image):
    """The index of L dropped with fewer free blocks than it has leaves."""
    v = Volume(b)
    indexing_packet(b, 1)
    nm = Names(21)
    b.free_lock(b.create_dir(v.root, "FILL")[0])
    d = Dir(b, v, "L")
    check("low reserve: L create 3000 files", d.create([nm.new() for _ in range(3000)]), [])
    b.flush_volume()
    n = leaves(image, "L")
    fill_reserved(b, v, image, n // 2)
    shutil.copyfile(image, image + ".low")
    lock = d.lock()
    check("low reserve: drop an index of %d leaves with %d blocks free" % (n, n // 2),
          indexing_packet(b, 2, lock), (True, 1))
    b.free_lock(lock)
    check("low reserve: create a file after it", v.put("/after", b"x"), "ok")
    if not check("low reserve: the volume takes the update", flushed(b), True):
        return
    check("low reserve: no leaf left", leaves(image, "L"), 0)
    d.lookups("low reserve, index dropped", [nm.new() for _ in range(20)], 10)


def low_add(b, image):
    """L with an invalid index: the drop of an add stops half way."""
    v = Volume(b)
    nm = Names(22)
    d = listed_dir(b, v, "L")
    nm.used |= set(d.files)
    missing = [nm.new() for _ in range(100)]
    n = leaves(image, "L")
    check("low reserve, invalid index: create a file", d.create([nm.new()]), [])
    if not check("low reserve, invalid index: the volume takes the update", flushed(b), True):
        return
    left = leaves(image, "L")
    check("low reserve, invalid index: dropped, %d of %d leaves left" % (left, n), 0 < left < n, True)
    d.lookups("low reserve, invalid index", missing[:20], 10)
    empty_reserved(b, v, n // 2)
    lock = d.lock()
    check("low reserve, invalid index: reindexed", reindex_steps(b, lock), (True, 0))
    b.free_lock(lock)
    b.flush_volume()
    d.lookups("low reserve, reindexed", missing)
    image_check(image, ["L"], "low reserve, reindexed")


def low_split(b, image):
    """Files with comments in S from a full index block on, until refused."""
    v = Volume(b)
    indexing_packet(b, 1)
    nm = Names(23)
    b.free_lock(b.create_dir(v.root, "FILL")[0])
    d = Dir(b, v, "S")
    lock = d.lock()

    def add():
        name = "%08x" % nm.rnd.getrandbits(32)
        r = v.put("/S/" + name, b"")
        if r == "ok":
            d.files[upper(name)] = name
            set_comment(b, lock, name, "c" * 75)
        return r

    items = 0
    for i in range(3000):
        add()
        if i < 600:
            continue
        b.flush_volume()
        shape = image_get(image, lambda img: img.dirindex("/S"))
        first = image_get(image, lambda img: img.reserved(img.chain(img.lookup("/S"))[0][1]))
        items = image_get(image, lambda img: len(img.node(int.from_bytes(first[8:12], "big"))[1]))
        if shape[0] or items == 125:
            break
    check("low reserve, split: S has a full index block", items, 125)
    fill_reserved(b, v, image, 12)
    r = "ok"
    for _ in range(300):
        if (r := add()) != "ok":
            break
    check("low reserve, split: the volume is full (%s)" % r, str(ERROR_DISK_FULL) in r, True)
    if not check("low reserve, split: the volume takes the update", flushed(b), True):
        return
    # switched off, the volume keeps fewer blocks free
    shutil.copyfile(image, image + ".full")
    empty_reserved(b, v, 60)
    check("low reserve, split: 40 files after deletes", [r for r in (add() for _ in range(40)) if r != "ok"], [])
    b.flush_volume()
    b.free_lock(lock)
    d.lookups("low reserve, split", [nm.new() for _ in range(100)])
    image_check(image, ["S"], "low reserve, split")


def low_off(b, image):
    """The volume low_split filled takes files again with indexing off."""
    v = Volume(b)
    check("low reserve, off: full before", str(ERROR_DISK_FULL) in v.put("/S/more", b""), True)
    check("low reserve, off: switched off", indexing_packet(b, 3), (True, 0))
    check("low reserve, off: create a file", v.put("/more", b""), "ok")
    check("low reserve, off: the volume takes the update", flushed(b), True)


def low_steps(b, image):
    """Directories without an index reindexed until the reserved blocks run out."""
    v = Volume(b)
    nm = Names(24)
    b.free_lock(b.create_dir(v.root, "FILL")[0])
    dirs = [Dir(b, v, "T%02d" % i) for i in range(45)]
    check("low reserve, steps: 45 directories of 70 files",
          [r for d in dirs for r in d.create([nm.new() for _ in range(70)])], [])
    b.flush_volume()
    fill_reserved(b, v, image, 130)
    indexing_packet(b, 1)
    bad, refused = [], 0
    for d in dirs:
        lock = d.lock()
        r = reindex_steps(b, lock)
        if r == (False, ERROR_DISK_FULL):
            # only a volume that an update does not help may refuse
            b.flush_volume()
            refused += 1
            if reindex_steps(b, lock) != r:
                bad.append(d.name)
        elif r != (True, 0):
            bad.append((d.name, r))
        b.free_lock(lock)
    check("low reserve, steps: %d reindexed, %d refused, none too early" % (45 - refused, refused), bad, [])
    if check("low reserve, steps: the volume takes the update", flushed(b), True):
        for d in dirs[::9]:
            d.lookups("low reserve, steps", [], 7)


def small(b, image):
    """A volume with the smallest reserved area takes files with indexing on."""
    v = Volume(b)
    total, free = image_get(image, lambda img: ((img.lastreserved - img.firstreserved) // img.rescluster + 1, img.reserved_free))
    check("small volume: on", indexing_packet(b, 1), (True, 1))
    check("small volume: create a file, %d of %d reserved blocks free" % (free, total), v.put("/a", b"x"), "ok")
    check("small volume: the volume takes the update", flushed(b), True)


def low_moves(b, image):
    """Files renamed between two directories with as few blocks free as the
    volume allows; each such rename changes the index of both."""
    v = Volume(b)
    indexing_packet(b, 1)
    rnd = random.Random(int(os.path.basename(image)[5:-4]))
    b.free_lock(b.create_dir(v.root, "FILL")[0])
    dirs = [Dir(b, v, "M1"), Dir(b, v, "M2")]
    locks = [d.lock() for d in dirs]
    fill, _ = b.locate(0, "FILL")
    n, bad = 0, ""

    def create():
        nonlocal n
        n += 1
        i, name = rnd.randrange(2), "%08x" % rnd.getrandbits(32) + "n" * rnd.randrange(20)
        r = v.put("/%s/%s" % (dirs[i].name, name), b"")
        if r == "ok":
            dirs[i].files[upper(name)] = name
            set_comment(b, locks[i], name, "c" * rnd.randrange(76))
        return r

    for _ in range(150):
        create()
    for step in range(1200):
        # new directories take what the renames gave back
        if step % 3 == 0:
            n += 1
            sub, _ = b.create_dir(fill, "f%d" % n)
            if sub:
                b.free_lock(sub)
            elif step % 30 == 0:
                e = rnd.choice(b.list_dir_path("/FILL") or [{"name": ""}])
                v.delete(fill, e["name"])
        i = rnd.randrange(2)
        if not dirs[i].files:
            continue
        name = rnd.choice(sorted(dirs[i].files.values()))
        to = "%08x" % rnd.getrandbits(32) + "r" * rnd.randrange(20)
        r = v.rename(locks[i], name, locks[1 - i], to)
        if r == "ok":
            del dirs[i].files[upper(name)]
            dirs[1 - i].files[upper(to)] = to
        elif "214" in r:
            bad = "step %d: %s" % (step, r)
            break
    if check("small volume: 1200 renames between two directories", bad, "") and \
            check("small volume: the volume takes the update", flushed(b), True):
        for d in dirs:
            d.lookups("small volume, renames", [], 5)
        image_check(image, ["M1", "M2"], "small volume, renames")


def anode_copies(image):
    """Blocks a changed anode copies: its own and those of the index above."""
    return image_get(image, lambda img: 3 if img.options & MODE_SUPERINDEX else 2)


def low_tree(b, image):
    """A large directory moved to another parent, by a rename or by the delete
    of the original of a hard link, with fewer blocks free than it has."""
    v = Volume(b)
    indexed = "index" in os.path.basename(image)
    if indexed:
        indexing_packet(b, 1)
    for name in ("FILL", "TO"):
        b.free_lock(b.create_dir(v.root, name)[0])
    to, _ = b.locate(0, "TO")
    dirs = [Dir(b, v, "R"), Dir(b, v, "H")]
    for d in dirs:
        lock = d.lock()
        for i in range(400):
            name = "f%04d" % (i * 7919 % 10000)
            v.put("/%s/%s" % (d.name, name), b"")
            set_comment(b, lock, name, "c" * 75)
        b.free_lock(lock)
    check("low tree: link to H", make_link(b, to, "H", "H"), True)
    b.flush_volume()
    if "stale" in image:
        # an index older than the switch on goes before the move
        for arg in (3, 1):
            indexing_packet(b, arg)
            b.flush_volume()
    n = image_get(image, lambda img: len(img.chain(img.lookup("/R"))))
    fill_reserved(b, v, image, n)
    full = str(ERROR_DISK_FULL)
    r = v.rename(v.root, "R", to, "R")
    check("low tree: %d blocks, as many free, move refused (%s)" % (n, r), full in r, True)
    r = v.delete(v.root, "H")
    check("low tree: delete of the original refused (%s)" % r, full in r, True)
    if not check("low tree: the volume takes the update", flushed(b), True):
        return
    check("low tree: a file after it", v.put("/after", b"x"), "ok")
    # just over what the handler asks for, the block and its anode blocks for each and the limit
    empty_reserved(b, v, anode_copies(image) * n + (40 if indexed else 20))
    check("low tree: move with room", v.rename(v.root, "R", to, "R"), "ok")
    check("low tree: delete of the original with room", v.delete(v.root, "H"), "ok")
    if not check("low tree: the volume takes the moves", flushed(b), True):
        return
    for name in ("R", "H"):
        check("low tree: files of %s" % name, len(b.list_dir_path("/TO/" + name)), 400)
        parents = image_get(image, lambda img: {
            u32(img.reserved(bn), 16) for _, bn, _ in img.chain(img.lookup("/TO/" + name))})
        check("low tree: parent of every block of %s" % name, parents, {image_get(image, lambda img: img.lookup("/TO"))})


def low_links(b, image):
    """Files with hard links all over the anode blocks moved to another parent."""
    v = Volume(b)
    for name in ("FILL", "TO", "LINKS", "O"):
        b.free_lock(b.create_dir(v.root, name)[0])
    to, links = b.locate(0, "TO")[0], b.locate(0, "LINKS")[0]
    for name in "MN":
        v.put("/" + name, name.encode())
    count = 30
    bad = 0
    for i in range(count):
        for name in "MN":
            bad += not make_link(b, links, "%s%d" % (name, i), name)
        for j in range(90):
            bad += v.put("/O/%d" % (i * 90 + j), b"") != "ok"
    check("low links: files and links not made", bad, 0)
    b.free_lock(b.create_dir(v.root, "SMALL")[0])
    check("low links: link to a small directory", make_link(b, to, "SMALL", "SMALL"), True)
    b.flush_volume()
    fill_reserved(b, v, image, 11)
    full = str(ERROR_DISK_FULL)
    with b._lock:
        b.launcher.send_packet(b.state, 21, [0, v.root, b._alloc_bstr("M")[1], 5])
        r = b._run_until_replies()
    check("low links: protection of a file with %d links" % count, bool(r and r[-1][2]), True)
    shown = {e["name"]: e["protection"] for e in b.list_dir_path("/LINKS")}
    check("low links: links without it", [n for n in shown if n[0] == "M" and shown[n] != 5], [])
    r = v.rename(v.root, "M", to, "M")
    check("low links: move refused (%s)" % r, full in r, True)
    r = v.delete(v.root, "N")
    check("low links: delete of the original refused (%s)" % r, full in r, True)
    check("low links: a small directory with a link is deleted", v.delete(v.root, "SMALL"), "ok")
    if not check("low links: the volume takes the update", flushed(b), True):
        return
    empty_reserved(b, v, anode_copies(image) * count + 10)
    check("low links: move with room", v.rename(v.root, "M", to, "M"), "ok")
    b.flush_volume()
    check("low links: delete of the original with room", v.delete(v.root, "N"), "ok")
    if not check("low links: the volume takes the moves", flushed(b), True):
        return
    check("low links: links left", len(b.list_dir_path("/LINKS")), 2 * count)
    wrong = [i for i in range(count) for name in "MN" if b.read_file("/LINKS/%s%d" % (name, i), 1, 0) != name.encode()]
    check("low links: links with other contents", wrong, [])


def comment_listed(b, image):
    """Every file gets a long comment as soon as a listing shows it. Its entry
    may move behind the position, but is listed once, by two listings at
    different positions."""
    v = Volume(b)
    nm = Names(12)
    names = {}
    for d, arg in (("OLD", 3), ("NEW", 1)):
        if "off" not in image:
            indexing_packet(b, arg)
        b.free_lock(b.create_dir(v.root, d)[0])
        names[d] = [nm.new() for _ in range(300)]
        check("comments: create in " + d, [f for f in names[d] if v.put("/%s/%s" % (d, f), b"") != "ok"], [])
    b.flush_volume()
    for d in names:
        ls, late, lock = Lister(b, d), Lister(b, d), b.locate(0, d)[0]
        listed, second, failed = [], [], 0
        while True:
            name, err = ls.next()
            if name is None:
                break
            listed.append(name)
            if len(listed) % 2:
                second.append(late.next()[0])
            failed += not set_comment(b, lock, name, "c" * 75)
        check("comments: %s, listing ends with %d" % (d, ERROR_NO_MORE_ENTRIES), err, ERROR_NO_MORE_ENTRIES)
        while True:
            name, err = late.next()
            if name is None:
                break
            second.append(name)
        check("comments: %s, comments not set" % d, failed, 0)
        for tag, got in (("listing", listed), ("late listing", second)):
            check("comments: %s, %s, listed twice" % (d, tag), len(got) - len(set(got)), 0)
            check("comments: %s, %s, not listed" % (d, tag), sorted(set(names[d]) - set(got))[:3], [])
        ls.close()
        late.close()
        b.free_lock(lock)
        again = [e["name"] for e in b.list_dir_path("/" + d)]
        check("comments: %s, a new listing" % d, sorted(again), sorted(names[d]))
    if "off" not in image:
        comment_reindexed(b)


def comment_reindexed(b):
    """A directory half way through a reindex is listed. The files the listing
    has yet to show get long comments, and it shows every one."""
    v = Volume(b)
    nm = Names(13)
    indexing_packet(b, 3)
    b.free_lock(b.create_dir(v.root, "HALF")[0])
    names = [nm.new() for _ in range(400)]
    check("comments: create in HALF", [f for f in names if v.put("/HALF/" + f, b"") != "ok"], [])
    b.flush_volume()
    indexing_packet(b, 1)
    lock = b.locate(0, "HALF")[0]
    check("comments: HALF, reindex steps", [indexing_packet(b, 4, lock) for _ in range(8)], [(True, 1)] * 8)
    order = [e["name"] for e in b.list_dir_path("/HALF")]
    ls = Lister(b, "HALF")
    listed = [ls.next()[0] for _ in range(300)]
    check("comments: HALF, comments not set", [f for f in order[320:] if not set_comment(b, lock, f, "c" * 75)], [])
    while (name := ls.next()[0]) is not None:
        listed.append(name)
    ls.close()
    check("comments: HALF, listed twice", len(listed) - len(set(listed)), 0)
    check("comments: HALF, not listed", len(set(names) - set(listed)), 0)
    check("comments: HALF, reindex", reindex_steps(b, lock), (True, 0))
    b.free_lock(lock)
    check("comments: HALF, a new listing", sorted(e["name"] for e in b.list_dir_path("/HALF")), sorted(names))
    d = listed_dir(b, v, "HALF")
    d.lookups("comments: reindexed", [nm.new() for _ in range(50)])


def low_reserve(tmp, driver, child_run):
    drop, split = os.path.join(tmp, "lowdrop.hdf"), os.path.join(tmp, "lowsplit.hdf")
    steps, tiny = os.path.join(tmp, "lowsteps.hdf"), os.path.join(tmp, "small.hdf")
    make_image(drop, driver, 512)
    shutil.copyfile(drop, split)
    check("low reserve", child_run("low drop", drop), 0)
    # the first block of L names itself as index
    low = drop + ".low"
    img = Image(low)
    head = img.lookup("/L")
    off = img.base + img.chain(head)[0][1] * img.secsize + 8
    img.close()
    with open(low, "r+b") as f:
        f.seek(off)
        f.write(head.to_bytes(4, "big"))
    check("low reserve, invalid index", child_run("low add", low), 0)
    check("low reserve, split", child_run("low split", split), 0)
    if os.path.exists(split + ".full"):
        check("low reserve, off", child_run("low off", split + ".full"), 0)
    make_image(steps, driver, 512)
    check("low reserve, steps", child_run("low steps", steps), 0)
    for name in ("treeindex", "treeindexstale", "treeplain"):
        tree = os.path.join(tmp, name + ".hdf")
        make_image(tree, driver, 512)
        check("low tree, %s" % name, child_run("low tree", tree), 0)
    links = os.path.join(tmp, "links.hdf")
    make_image(links, driver, 512)
    check("low links", child_run("low links", links), 0)
    for name in ("comments", "commentsoff"):
        comments = os.path.join(tmp, name + ".hdf")
        make_image(comments, driver, 512)
        check(name, child_run("comments", comments), 0)
    make_image(tiny, driver, 512, "500K")
    check("small volume", child_run("low small", tiny), 0)
    for size, seed in (("600K", 1), ("600K", 2), ("1100K", 3), ("1100K", 4)):
        moves = os.path.join(tmp, "moves%d.hdf" % seed)
        make_image(moves, driver, 512, size)
        check("small volume, renames (%s, seed %d)" % (size, seed), child_run("low moves", moves), 0)


def indexing_packet(b, arg, lock=0):
    """ACTION_SET_INDEXING: (success, RES2)."""
    with b._lock:
        b.launcher.send_packet(b.state, ACTION_SET_INDEXING, [ID_PFS2_DISK, arg, lock])
        r = b._run_until_replies()
    return (bool(r and r[-1][2]), r[-1][3] if r else None)


def listed_dir(b, v, name):
    d = Dir.__new__(Dir)
    d.b, d.v, d.name = b, v, name
    d.files = {upper(e["name"]): e["name"] for e in b.list_dir_path("/" + name)}
    return d


def switch_on(b, old):
    """ACTION_SET_INDEXING on a PFS\\1 or PFS\\2 volume: old directories
    are scanned, new ones get an index."""
    v = Volume(b)
    nm = Names(5)
    missing = [nm.new() for _ in range(100)]
    check("on: %s is off" % old, indexing_packet(b, 0), (True, 0))
    check("on: dropping an index while off changes nothing", indexing_packet(b, 2, 0), (True, 0))
    check("on: off while off changes nothing", indexing_packet(b, 3), (True, 0))
    check("on: switched on", indexing_packet(b, 1), (True, 1))
    check("on: on again changes nothing", indexing_packet(b, 1), (True, 1))
    c1 = listed_dir(b, v, "C1")
    c1.lookups("on", missing)
    check("on: C1 create 300 files", c1.create([nm.new() for _ in range(300)]), [])
    n1, n2 = Dir(b, v, "N1"), Dir(b, v, "N2")
    check("on: N1 create 600 files", n1.create([nm.new() for _ in range(600)]), [])
    check("on: N2 create 600 files", n2.create([nm.new() for _ in range(600)]), [])
    b.flush_volume()
    for d in (c1, n1, n2):
        d.lookups("on", missing)


def switched_on(b):
    """The switched volume mounted again."""
    v = Volume(b)
    missing = [Names(6).new() for _ in range(100)]
    check("on, mounted again: on", indexing_packet(b, 0), (True, 1))
    for name in ("C1", "N1", "N2"):
        listed_dir(b, v, name).lookups("on, mounted again", missing)


def other_on(b):
    """The build without large files adds and renames in N1, which has an index."""
    v = Volume(b)
    nm = Names(13)
    n1 = listed_dir(b, v, "N1")
    nm.used |= set(n1.files)
    missing = [nm.new() for _ in range(100)]
    check("on, other build: N1 create 200 files", n1.create([nm.new() for _ in range(200)]), [])
    lock = n1.lock()
    bad = []
    for f in sorted(n1.files.values())[::5]:
        to = nm.new()
        if v.rename(lock, f, lock, to) != "ok":
            bad.append(f)
            continue
        del n1.files[upper(f)]
        n1.files[upper(to)] = to
    b.free_lock(lock)
    check("on, other build: N1 rename a fifth", bad[:3], [])
    b.flush_volume()
    n1.lookups("on, other build", missing)


def reindex_steps(b, lock, limit=10000):
    """ACTION_SET_INDEXING 4 until it is done, fails or made limit steps."""
    r, steps = (True, 1), 0
    while r == (True, 1) and steps < limit:
        r = indexing_packet(b, 4, lock)
        steps += 1
    return r


def reindex(b, image):
    """C1, unindexed since the switch on, reindexed: a listing past the
    first block holds it off, a lock on a moved file follows it, adds and
    deletes go on in between, and a copy is taken half way."""
    v = Volume(b)
    nm = Names(14)
    c1 = listed_dir(b, v, "C1")
    nm.used |= set(c1.files)
    missing = [nm.new() for _ in range(100)]
    lock = c1.lock()
    # a file of the last block with entries, which the reindex moves
    img = Image(image)
    try:
        ch = img.chain(img.lookup("/C1"))
        kept = [e for _, _, es in ch for e in es][-1][0]
        first = len(ch[0][2])
    finally:
        img.close()
    held, _ = b.locate(lock, kept)
    ls = Lister(b, "C1")
    for _ in range(first + 5):
        ls.next()
    check("reindex: an open listing holds it off", reindex_steps(b, lock, 1), (False, ERROR_OBJECT_IN_USE))
    # lookups in N1 flush the block of the listing from the cache
    listed_dir(b, v, "N1").lookups("reindex, listing flushed", missing)
    check("reindex: a listing whose block was flushed holds it off", reindex_steps(b, lock, 1),
          (False, ERROR_OBJECT_IN_USE))
    ls.close()
    check("reindex: two steps", reindex_steps(b, lock, 2), (True, 1))
    check("reindex: create 20 files on the way", c1.create([nm.new() for _ in range(20)]), [])
    gone = sorted(c1.files.values())[:10]
    check("reindex: delete 10 files on the way", [f for f in gone if v.delete(lock, f) != "ok"][:3], [])
    for f in gone:
        del c1.files[upper(f)]
    b.flush_volume()
    shutil.copyfile(image, image + ".half")
    check("reindex: done", reindex_steps(b, lock), (True, 0))
    check("reindex: the lock on a moved file names it", examine_name(b, held), kept)
    b.free_lock(held)
    b.free_lock(lock)
    b.flush_volume()
    c1.lookups("reindex", missing)
    check("reindex: the root, a PLAIN directory, is done", indexing_packet(b, 4, 0), (True, 0))


def reindex_half(b):
    """The copy taken half way: unindexed, every name found, reindexed anew."""
    v = Volume(b)
    missing = [Names(15).new() for _ in range(100)]
    c1 = listed_dir(b, v, "C1")
    c1.lookups("reindex, half way", missing)
    lock = c1.lock()
    check("reindex, half way: done", reindex_steps(b, lock), (True, 0))
    b.free_lock(lock)
    b.flush_volume()
    c1.lookups("reindex, half way, done", missing)


def switch_off(b):
    """The index of N2 and of the root dropped, N1 keeps its index blocks;
    then hashing off."""
    v = Volume(b)
    lock, _ = b.locate(0, "N2")
    check("off: N2 index dropped", indexing_packet(b, 2, lock), (True, 1))
    b.free_lock(lock)
    check("off: root index dropped", indexing_packet(b, 2, 0), (True, 1))
    check("off: switched off", indexing_packet(b, 3), (True, 0))
    b.flush_volume()
    missing = [Names(7).new() for _ in range(100)]
    for name in ("C1", "N1", "N2"):
        listed_dir(b, v, name).lookups("off", missing)


def old_renames(b):
    """Hashing off, files of N1, whose first block still
    names its index, in place: the names no longer match the tags of their
    blocks, the index blocks stay empty."""
    v = Volume(b)
    nm = Names(8)
    n1 = listed_dir(b, v, "N1")
    nm.used |= set(n1.files)
    lock = n1.lock()
    bad = []
    for f in sorted(n1.files.values())[::4]:
        while True:
            to = "".join(nm.rnd.choice(ALPHABET) for _ in f)
            if upper(to) not in nm.used:
                nm.used.add(upper(to))
                break
        if v.rename(lock, f, lock, to) != "ok":
            bad.append(f)
            continue
        del n1.files[upper(f)]
        n1.files[upper(to)] = to
    b.free_lock(lock)
    check("off, other build: N1 rename a quarter", bad[:3], [])
    b.flush_volume()
    n1.lookups("off, other build", [nm.new() for _ in range(100)])


def on_after_off(b):
    """On again: the index N1 kept is older than this switch on, not used,
    also after N1 moved, and made again by a reindex."""
    v = Volume(b)
    nm = Names(10)
    missing = [nm.new() for _ in range(100)]
    check("on after off: switched on", indexing_packet(b, 1), (True, 1))
    n1 = listed_dir(b, v, "N1")
    n1.lookups("on after off", missing)
    # moved away and back: its blocks are written anew, the old index must not
    # pass for a valid one
    mv = Dir(b, v, "MV")
    mvlock = mv.lock()
    check("on after off: N1 moved and back", (v.rename(0, "N1", mvlock, "N1"), v.rename(mvlock, "N1", 0, "N1")),
          ("ok", "ok"))
    b.free_lock(mvlock)
    check("on after off: MV deleted", v.delete(0, "MV"), "ok")
    b.flush_volume()
    n1.lookups("on after off, moved", missing)
    lock = n1.lock()
    check("on after off: N1, whose old index is not valid, reindexed", reindex_steps(b, lock), (True, 0))
    b.free_lock(lock)
    check("on after off: N1 create 50 files", n1.create([nm.new() for _ in range(50)]), [])
    b.flush_volume()
    n1.lookups("on after off, added", missing)


def same_window(b):
    """Index made, off, renames in place and on again with no update in
    between: the index is older than the switch on all the same."""
    v = Volume(b)
    nm = Names(12)
    missing = [nm.new() for _ in range(100)]
    n3 = Dir(b, v, "N3")
    # few blocks, so the cache needs no update on the way
    check("same window: N3 create 120 files", n3.create([nm.new() for _ in range(120)]), [])
    check("same window: switched off", indexing_packet(b, 3), (True, 0))
    lock = n3.lock()
    bad = []
    for f in sorted(n3.files.values()):
        while True:
            to = "".join(nm.rnd.choice(ALPHABET) for _ in f)
            if upper(to) not in nm.used:
                nm.used.add(upper(to))
                break
        if v.rename(lock, f, lock, to) != "ok":
            bad.append(f)
            continue
        del n3.files[upper(f)]
        n3.files[upper(to)] = to
    b.free_lock(lock)
    check("same window: N3 rename every file", bad[:3], [])
    check("same window: switched on", indexing_packet(b, 1), (True, 1))
    n3.lookups("same window", missing)
    b.flush_volume()
    n3.lookups("same window, flushed", missing)


def compat(b, old, n):
    """A PFS\\1 or PFS\\2 volume: no tags, no index."""
    v = Volume(b)
    nm = Names(3)
    d = Dir(b, v, "C1")
    check("%s: create %d files" % (old, n), d.create([nm.new() for _ in range(n)]), [])
    lock = d.lock()
    gone = sorted(d.files.values())[::3]
    check("%s: delete a third" % old, [f for f in gone if v.delete(lock, f) != "ok"][:3], [])
    for f in gone:
        del d.files[upper(f)]
    b.free_lock(lock)
    b.flush_volume()
    d.lookups(old, [nm.new() for _ in range(50)])


def child(a, driver):
    b = L.open_bridge(Path(a.image), Path(driver), a.debug)
    try:
        if a.phase == "use":
            run(b, a.image, a.files, a.big)
        elif a.phase == "dropped":
            dropped(b)
        elif a.phase == "auto reindex":
            auto_reindex(b, a.image)
        elif a.phase == "lost extension":
            lost_extension(b)
            # closing a bridge whose flush was refused can crash the emulator
            sys.stdout.flush()
            os._exit(1 if L.failed else 0)
        elif a.phase == "comments":
            comment_listed(b, a.image)
        elif a.phase.startswith("low "):
            {"low drop": low_drop, "low add": low_add, "low split": low_split, "low off": low_off,
             "low steps": low_steps, "low small": small, "low moves": low_moves, "low tree": low_tree, "low links": low_links}[a.phase](b, a.image)
            if L.failed:
                sys.stdout.flush()
                os._exit(1)
        elif a.phase == "largefile":
            set_largefile(b)
        elif a.phase == "compat":
            compat(b, OLD[a.blocksize], OLDFILES[a.blocksize])
        elif a.phase == "on":
            switch_on(b, OLD[a.blocksize])
        elif a.phase == "reindex":
            reindex(b, a.image)
        elif a.phase == "reindex half":
            reindex_half(b)
        elif a.phase == "other on":
            other_on(b)
        elif a.phase == "on again":
            switched_on(b)
        elif a.phase == "off":
            switch_off(b)
        elif a.phase == "old renames":
            old_renames(b)
        elif a.phase == "on after off":
            on_after_off(b)
        elif a.phase == "same window":
            same_window(b)
        else:
            reread(b, a.phase)
    finally:
        b.flush_volume()
        b.close()
    sys.exit(1 if L.failed else 0)


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def lost_extension_check(image, lost, child_run):
    """D1 on a copy with its extension lost and its index wrong."""
    shutil.copyfile(image, lost)
    img = Image(lost)
    first = img.reserved(img.chain(img.lookup("/D1"))[0][1])
    ptr = int.from_bytes(first[8:12], "big")
    tag, items = img.node(ptr)
    if tag == IXT_ROOT:
        ptr = items[0][1]
        tag, items = img.node(ptr)
    check("lost extension: D1 has an index block of several leaves", len(items) > 1, True)
    blk = img.base + img.anode(ptr)[1] * img.secsize
    swap = ((blk + 28, items[-1][1]), (blk + 28 + 8 * (len(items) - 1), items[0][1]))
    ext = img.base + img.extension * img.secsize
    img.close()
    with open(lost, "r+b") as f:
        for off, an in swap:
            f.seek(off)
            f.write(an.to_bytes(4, "big"))
        f.seek(ext)
        f.write(bytes(2))
    check("lost extension", child_run("lost extension", lost), 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--driver", help="build with large files, default pfs3aio-largefile in the repository root")
    ap.add_argument("--other", help="build without large files, default pfs3aio in the repository root")
    ap.add_argument("--files", type=int, default=600)
    ap.add_argument("--blocksize", type=int, default=512, choices=(512, 4096))
    ap.add_argument("--big", type=int, help="files of the directory whose index is split, 0: skip "
                    "(default %d, %d with 4096 byte blocks)" % (BIG[512], BIG[4096]))
    ap.add_argument("--keep", action="store_true", help="keep the images")
    ap.add_argument("--debug", action="store_true")
    ap.add_argument("--phase", help=argparse.SUPPRESS)
    ap.add_argument("--image", help=argparse.SUPPRESS)
    a = ap.parse_args()
    if a.big is None:
        a.big = BIG[a.blocksize]
    sys.stdout.reconfigure(line_buffering=True)

    driver = a.driver or os.path.join(ROOT, "pfs3aio-largefile")
    other = a.other or os.path.join(ROOT, "pfs3aio")
    for d in (driver, other):
        if not os.path.isfile(d):
            sys.exit("no driver: " + d + " (make all-variants)")
    if a.phase:
        child(a, driver)

    # the hash of tests/pfs3img.py: the same values as tests/live/indexing_hash_live.c
    check("pfs3img.py hash: fixed values", [name_hash(n) for n in HASH_VECTORS], list(HASH_VECTORS.values()))

    tmp = tempfile.mkdtemp(prefix="indexing.", dir=L.scratch_dir())
    image = os.path.join(tmp, "ix.hdf")
    make_image(image, driver, a.blocksize)

    def child_run(phase, img):
        cmd = [sys.executable, os.path.abspath(__file__), "--driver", driver, "--other", other,
               "--blocksize", str(a.blocksize), "--files", str(a.files), "--big", str(a.big),
               "--phase", phase, "--image", img]
        if a.debug:
            cmd.append("--debug")
        return subprocess.run(cmd).returncode

    large = bool(image_get(image, lambda img: img.options) & MODE_LARGEFILE)
    check("use", child_run("use", image), 0)
    check("reread", child_run("reread", image), 0)

    # large files are a flag of their own: as formatted after the switch on, switched on later
    img = Image(image)
    check("PFS\\3 with large files only as formatted", bool(img.options & MODE_LARGEFILE), large)
    img.close()
    check("large files", child_run("largefile", image), 0)
    img = Image(image)
    check("large files: PFS\\3, indexed directories and large files",
          (img.disktype, bool(img.options & MODE_INDEXING), bool(img.options & MODE_LARGEFILE)),
          (ID_PFS3_DISK, True, True))
    img.close()
    check("large files: mounted again", child_run("largefile reread", image), 0)

    # the first block of D1 lost its index pointer, the index and root blocks
    # are still in the chain (a drop stopped by a read error)
    orphan = os.path.join(tmp, "orphan.hdf")
    shutil.copyfile(image, orphan)
    img = Image(orphan)
    first = img.chain(img.lookup("/D1"))[0][1]
    off = img.base + first * img.secsize + 8
    img.close()
    with open(orphan, "r+b") as f:
        f.seek(off)
        f.write(bytes(4))
    check("orphaned index", child_run("dropped", orphan), 0)
    img = Image(orphan)
    try:
        ch = img.chain(img.lookup("/D1"))
        check("orphaned index: index and root blocks freed by the next add",
              [bn for _, bn, _ in ch if img.is_index(bn)], [])
    finally:
        img.close()

    # D1 without its index pointer, and a directory block with entries that
    # carries the tag of an index block (as another handler could leave it):
    # it is no index block, the next add keeps its entries
    metatag = os.path.join(tmp, "metatag.hdf")
    shutil.copyfile(image, metatag)
    img = Image(metatag)
    ch = img.chain(img.lookup("/D1"))
    an, bn, ents = [c for c in ch[1:] if c[2] and not img.is_index(c[1])][0]
    offs = (img.base + ch[0][1] * img.secsize + 8, img.base + bn * img.secsize + 2)
    img.close()
    with open(metatag, "r+b") as f:
        f.seek(offs[0])
        f.write(bytes(4))
        f.seek(offs[1])
        f.write(b"\xff\xff")
    check("index tag with entries", child_run("dropped", metatag), 0)
    img = Image(metatag)
    try:
        kept = [c[2] for c in img.chain(img.lookup("/D1")) if c[0] == an]
        check("index tag with entries: the block keeps its entries",
              [e for e in ents if not kept or e not in kept[0]], [])
    finally:
        img.close()

    # the first block of D1 names itself as index: not an index block
    drop = os.path.join(tmp, "drop.hdf")
    shutil.copyfile(image, drop)
    img = Image(drop)
    head = img.lookup("/D1")
    first = img.chain(head)[0][1]
    check("invalid index: D1 has an index", img.dirindex("/D1") is not None, True)
    off = img.base + first * img.secsize + 8
    img.close()
    with open(drop, "r+b") as f:
        f.seek(off)
        f.write(head.to_bytes(4, "big"))
    check("invalid index", child_run("dropped", drop), 0)
    img = Image(drop)
    try:
        ch = img.chain(img.lookup("/D1"))
        check("invalid index: dropped, index and root blocks freed",
              (img.dirindex("/D1"), [bn for _, bn, _ in ch if img.is_index(bn)]), (None, []))
    finally:
        img.close()
    check("auto reindex", child_run("auto reindex", drop), 0)

    # the rootblock extension, which holds index_epoch, lost, and the index
    # of D1 wrong (its first and last leaf swapped): a handler that used it
    # would miss names. A volume with 4096 byte blocks is PFS\2 with a super
    # index, whose blocks the extension names, so without it it does not
    # mount at all.
    lost = os.path.join(tmp, "lostext.hdf") if a.blocksize == 512 else None
    if lost:
        # the super index is in the extension: without it no anode is found
        if not image_get(image, lambda img: img.options) & MODE_SUPERINDEX:
            lost_extension_check(image, lost, child_run)

    if a.blocksize == 512:
        low_reserve(tmp, driver, child_run)

    for i in range(1, SNAPS + 1):
        s = snapshot_name(image, i)
        if check("snap%d: taken" % i, os.path.exists(s), True):
            img = Image(s)
            try:
                img.lookup("/D1")
            except KeyError:
                # nothing of D1 written yet: the copy is the formatted volume
                print("snap%d: no D1 yet" % i)
            else:
                try:
                    check("snap%d: index" % i, [img.check_index("/D1")[:4]], [[]])
                except (ValueError, KeyError) as e:
                    check("snap%d: readable" % i, str(e), "")
            finally:
                img.close()
            check("snap%d: mounted" % i, child_run("snap%d" % i, s), 0)

    # a build without large files leaves PFS\3 with large files alone
    before = sha(image)
    env = dict(os.environ, FI_CMD="none")
    payload = os.path.join(tmp, "x.bin")
    with open(payload, "wb") as f:
        f.write(b"x" * 1000)
    r = subprocess.run([sys.executable, os.path.join(TESTS, "fi.py"), "write", image, "--file", "X",
                        "--in", payload, "--driver", other], env=env, capture_output=True, text=True)
    check("other build: does not write PFS\\3 with large files", (r.returncode != 0, sha(image) == before), (True, True))

    # PFS\1 by the other build
    old = OLD[a.blocksize]
    compat_image = os.path.join(tmp, "old.hdf")
    make_image(compat_image, other, a.blocksize)
    cmd = [sys.executable, os.path.abspath(__file__), "--driver", driver, "--other", other,
           "--blocksize", str(a.blocksize), "--phase", "compat", "--image", compat_image]
    check("compat", subprocess.run(cmd).returncode, 0)
    img = Image(compat_image)
    try:
        ch = img.chain(img.lookup("/C1"))
        tags = [img.reserved(bn)[2:4] for _, bn, _ in ch]
        check("%s: still %s" % (old, old), img.disktype, ID_PFS_DISK if a.blocksize == 512 else ID_PFS2_DISK)
        check("%s: no tags or index" % old, [t for t in tags if t != b"\0\0"] + [b for b in
              [img.reserved(ch[0][1])[8:12]] if b != b"\0\0\0\0"], [])
    finally:
        img.close()

    # switched on in place; the first block of C1 names its own second block,
    # as a value left by another handler would
    img = Image(compat_image)
    ch = img.chain(img.lookup("/C1"))
    junk, off = ch[1][0], img.base + ch[0][1] * img.secsize + 8
    img.close()
    with open(compat_image, "r+b") as f:
        f.seek(off)
        f.write(junk.to_bytes(4, "big"))
    check("on", child_run("on", compat_image), 0)
    img = Image(compat_image)
    try:
        check("on: PFS\\3 with indexed directories", (img.disktype, bool(img.options & MODE_INDEXING)),
              (ID_PFS3_DISK, True))
        first = img.reserved(img.chain(img.lookup("/C1"))[0][1])
        check("on: C1 does not use the value left in its first block", int.from_bytes(first[8:12], "big") != junk, True)
        check("on: C1 index, or none", [x for x in img.check_index("/C1") if x != SCANNED][:4], [])
        check("on: N1 index", (img.dirindex("/N1") is not None, img.check_index("/N1")[:4]), (True, []))
        check("on: reserved bitmap agrees with the rootblock", img.bitmap_free(), img.reserved_free)
    finally:
        img.close()
    r = subprocess.run([sys.executable, os.path.join(TESTS, "fi.py"), "write", compat_image, "--file", "X",
                        "--in", payload, "--driver", other], env=env, capture_output=True, text=True)
    check("on: other build writes it", r.returncode, 0)
    cmd = [sys.executable, os.path.abspath(__file__), "--driver", other, "--other", other,
           "--blocksize", str(a.blocksize), "--phase", "other on", "--image", compat_image]
    check("on, other build", subprocess.run(cmd).returncode, 0)
    image_check(compat_image, ["N1"], "on, other build")
    check("on again", child_run("on again", compat_image), 0)

    # C1 got no index at the switch on: reindexed, and a copy from half way
    img = Image(compat_image)
    try:
        check("reindex: C1 has no index before", img.dirindex("/C1"), None)
    finally:
        img.close()
    check("reindex", child_run("reindex", compat_image), 0)
    image_check(compat_image, ["C1"], "reindex")
    img = Image(compat_image)
    try:
        check("reindex: C1 has an index", img.dirindex("/C1") is not None, True)
    finally:
        img.close()
    half = compat_image + ".half"
    img = Image(half)
    try:
        ch = img.chain(img.lookup("/C1"))
        check("reindex, half way: C1 has no index pointer", img.reserved(ch[0][1])[8:12], bytes(4))
    finally:
        img.close()
    check("reindex, half way", child_run("reindex half", half), 0)
    image_check(half, ["C1"], "reindex, half way")

    # off: N2 cleaned up, N1 keeps its index blocks and the pointer to them
    check("off", child_run("off", compat_image), 0)
    img = Image(compat_image)
    try:
        check("off: %s again, no indexed directories" % old, (img.disktype, bool(img.options & MODE_INDEXING)),
              (ID_PFS_DISK if a.blocksize == 512 else ID_PFS2_DISK, False))
        img.options |= MODE_INDEXING  # is_index looks at tags only on PFS\\3
        ch = img.chain(img.lookup("/N2"))
        check("off: N2 without index pointer and index blocks",
              (img.reserved(ch[0][1])[8:12], [bn for _, bn, _ in ch if img.is_index(bn)]), (bytes(4), []))
        ch = img.chain(img.lookup("/N1"))
        check("off: N1 keeps its index pointer", img.reserved(ch[0][1])[8:12] != bytes(4), True)
        img.options &= ~MODE_INDEXING
        check("off: reserved bitmap agrees with the rootblock", img.bitmap_free(), img.reserved_free)
    finally:
        img.close()
    cmd = [sys.executable, os.path.abspath(__file__), "--driver", other, "--other", other,
           "--blocksize", str(a.blocksize), "--phase", "old renames", "--image", compat_image]
    check("off, other build", subprocess.run(cmd).returncode, 0)
    img = Image(compat_image)
    try:
        img.options |= MODE_INDEXING
        ch = img.chain(img.lookup("/N1"))
        check("off, other build: N1 keeps its index pointer and empty index blocks",
              (img.reserved(ch[0][1])[8:12] != bytes(4), any(img.is_index(bn) for _, bn, _ in ch)), (True, True))
    finally:
        img.close()
    check("on after off", child_run("on after off", compat_image), 0)
    img = Image(compat_image)
    try:
        check("on after off: N1 has an index", img.dirindex("/N1") is not None, True)
        check("on after off: N1 index", [x for x in img.check_index("/N1") if x != SCANNED][:4], [])
        check("on after off: reserved bitmap agrees with the rootblock", img.bitmap_free(), img.reserved_free)
    finally:
        img.close()
    check("same window", child_run("same window", compat_image), 0)
    img = Image(compat_image)
    try:
        check("same window: N3 index, or none", [x for x in img.check_index("/N3") if x != SCANNED][:4], [])
    finally:
        img.close()

    if a.keep:
        print("images kept: " + tmp)
    else:
        shutil.rmtree(tmp)
    L.report("%d byte blocks, %d buffers, %s" % (a.blocksize, BUFFERS, os.path.basename(driver)), "indexing")
    sys.exit(1 if L.failed else 0)


if __name__ == "__main__":
    main()
