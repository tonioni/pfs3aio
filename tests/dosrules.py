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
another handle made and this one changed back. It shares date, protection and
owner with its file or directory whichever name they are set through, and has
a comment of its own. Setting them through a soft link fails with
ERROR_IS_SOFT_LINK, so dos.library goes on to the target.

Open with MODE_READWRITE is shared: two of them on one file both succeed and
read it, MODE_NEWFILE still fails with ERROR_OBJECT_IN_USE beside either.
Two MODE_READWRITE handles then write, seek, read and cut the file in turn,
the content matches a model after every step and after a remount.

Record locks keep other handles of the file out of a range. A lock that
cannot wait fails with ERROR_LOCK_COLLISION, one that waits is answered once
the range is free or fails with ERROR_LOCK_TIMEOUT. The handler answers other
packets meanwhile, and a close gives the locks back. A handler built without
RECORDLOCKING answers both packets with ERROR_NOT_IMPLEMENTED.

Needs amifuse and rdbtool.

Prints a line per check and, last, "== dosrules: <n> passed, <m> failed ==".
Exit status is 0 only if every check passed.
"""
import argparse
import os
import random
import sys
import tempfile
from pathlib import Path

from amifuse.startup_runner import ACTION_END, ACTION_INHIBIT
from amitools.vamos.lib.dos.Error import (
    ERROR_BAD_NUMBER, ERROR_DEVICE_NOT_MOUNTED, ERROR_INVALID_COMPONENT_NAME, ERROR_IS_SOFT_LINK, ERROR_LOCK_COLLISION,
    ERROR_LOCK_TIMEOUT, ERROR_NOT_A_DOS_DISK, ERROR_NOT_IMPLEMENTED, ERROR_OBJECT_IN_USE,
    ERROR_OBJECT_NOT_FOUND, ERROR_OBJECT_WRONG_TYPE, ERROR_RECORD_NOT_LOCKED)

TESTS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TESTS)
sys.path.insert(0, TESTS)

import largefile64 as L  # noqa: E402
from deldirloss import make_image  # noqa: E402
from manylinks import Volume, err  # noqa: E402

check = L.check
ACTION_DIE, ACTION_LOCK_RECORD, ACTION_FREE_RECORD, ACTION_SET_FNSIZE = 5, 2008, 2009, 2222
REC_EXCLUSIVE, REC_EXCLUSIVE_IMMED, REC_SHARED, REC_SHARED_IMMED = range(4)


class PathPackets(Volume):
    """Packets with a full path relative to the root lock, each giving "ok" or the DOS error."""

    def __init__(self, b):
        super().__init__(b)
        b._neg_cache_ttl = 0  # the handler answers every lookup, not the bridge
        self.answers = {}  # of packets whose reply came while another was waited for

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

    def send(self, kind, *args):
        with self.b._lock:
            return self.b.launcher.send_packet(self.b.state, kind, list(args))[0]

    def answer(self, pkt):
        """The answer of a sent packet, "waits" if the handler gives none."""
        with self.b._lock:
            while pkt not in self.answers:
                replies = self.b._run_until_replies()
                if not replies:
                    return "waits"
                for _, reply, res1, res2 in replies:
                    self.answers[reply] = self.reply((res1, res2))
        return self.answers.pop(pkt)

    def handle(self, fh):
        return self.b.mem.r32(fh + 36)  # fh_Arg1

    def ask(self, fh, offset, length, mode, ticks=0):
        return self.send(ACTION_LOCK_RECORD, self.handle(fh), offset, length, mode, ticks)

    def lock(self, *args):
        return self.answer(self.ask(*args))

    def unlock(self, fh, offset, length):
        return self.answer(self.send(ACTION_FREE_RECORD, self.handle(fh), offset, length))

    def close(self, fh):
        return self.answer(self.send(ACTION_END, self.handle(fh)))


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


def shared_opens(p):
    b = p.b
    check("write shared", p.put("/shared", b"shared"), "ok")
    for first, second, want in (("old", "old", "ok"), ("rw", "rw", "ok"), ("rw", "old", "ok"),
                                ("old", "rw", "ok"), ("rw", "new", err(ERROR_OBJECT_IN_USE)),
                                ("new", "rw", err(ERROR_OBJECT_IN_USE))):
        fh1, res1 = p.keep_open("shared", first)
        fh2, res2 = p.keep_open("shared", second)
        check("Open %s then %s" % (first, second), (res1, res2), ("ok", want))
        if fh1 and fh2 and first == second == "rw":
            check("both MODE_READWRITE handles read", (b.read_handle(fh1, 6), b.read_handle(fh2, 6)),
                  (b"shared", b"shared"))
        for fh in (fh2, fh1):
            if fh:
                b.close_file(fh)


def records(p):
    busy, late, free = err(ERROR_LOCK_COLLISION), err(ERROR_LOCK_TIMEOUT), err(ERROR_RECORD_NOT_LOCKED)
    ex, ex_now, sh, sh_now = REC_EXCLUSIVE, REC_EXCLUSIVE_IMMED, REC_SHARED, REC_SHARED_IMMED
    long = 60 * 50
    check("write records", (p.put("/records", b"0123456789" * 10), p.put("/other", b"x")), ("ok", "ok"))
    one, two, three = (p.keep_open("records", m)[0] for m in ("rw", "rw", "old"))
    other = p.keep_open("other", "rw")[0]

    check("exclusive lock", p.lock(one, 0, 5, ex_now), "ok")
    check("shared lock on it", p.lock(two, 0, 5, sh_now), busy)
    check("exclusive lock that overlaps its end", p.lock(two, 4, 10, ex_now), busy)
    check("exclusive lock behind it", p.lock(two, 5, 5, ex_now), "ok")
    check("lock around both", p.lock(three, 0, 0xffffffff, sh_now), busy)
    check("same range of another file", p.lock(other, 0, 5, ex_now), "ok")
    check("unlock by the handle that has no lock", p.unlock(two, 0, 5), free)
    check("unlock of a part", p.unlock(one, 0, 4), free)
    check("unlock", p.unlock(one, 0, 5), "ok")
    check("second unlock", p.unlock(one, 0, 5), free)
    check("lock of the free range", p.lock(two, 0, 5, ex_now), "ok")
    check("unlock both", (p.unlock(two, 0, 5), p.unlock(two, 5, 5)), ("ok", "ok"))

    check("two shared locks", (p.lock(one, 0, 5, sh_now), p.lock(two, 0, 5, sh_now)), ("ok", "ok"))
    check("exclusive lock on shared ones", p.lock(three, 0, 5, ex_now), busy)
    check("unlock the shared ones", (p.unlock(one, 0, 5), p.unlock(two, 0, 5)), ("ok", "ok"))

    check("nested locks of one handle", (p.lock(one, 0, 5, ex_now), p.lock(one, 0, 5, ex_now)), ("ok", "ok"))
    check("first unlock keeps the range", (p.unlock(one, 0, 5), p.lock(two, 0, 5, ex_now)), ("ok", busy))
    check("second unlock frees it", (p.unlock(one, 0, 5), p.lock(two, 0, 5, ex_now)), ("ok", "ok"))
    check("unlock it", p.unlock(two, 0, 5), "ok")

    check("ranges at the end of 32 bits", (p.lock(one, 0xfffffff0, 0x100, ex_now), p.lock(two, 0, 5, ex_now),
          p.lock(two, 0xffffffff, 1, ex_now)), ("ok", "ok", busy))
    check("unlock them", (p.unlock(one, 0xfffffff0, 0x100), p.unlock(two, 0, 5)), ("ok", "ok"))
    check("unknown mode", p.lock(one, 0, 5, 4), err(ERROR_BAD_NUMBER))

    check("waiting mode on a free range, no timeout", p.lock(one, 0, 5, ex, 0), "ok")
    check("waiting mode on a locked range, no timeout", p.lock(two, 0, 5, ex, 0), late)
    check("timeout of half a second", p.lock(two, 0, 5, sh, 25), late)
    check("nothing left of the timed out lock", p.unlock(two, 0, 5), free)
    wait2, wait3 = p.ask(two, 0, 5, sh, long), p.ask(three, 2, 5, sh, long)
    check("two locks wait", (p.answer(wait2), p.answer(wait3)), ("waits", "waits"))
    check("handler reads meanwhile", p.b.read_handle(two, 5), b"01234")
    check("unlock while they wait", p.unlock(one, 0, 5), "ok")
    check("both have their lock", (p.answer(wait2), p.answer(wait3)), ("ok", "ok"))
    check("exclusive lock beside them", p.lock(one, 0, 5, ex_now), busy)
    wait1 = p.ask(one, 0, 5, ex, long)
    check("exclusive lock waits for both", (p.answer(wait1), p.unlock(two, 0, 5), p.answer(wait1)),
          ("waits", "ok", "waits"))
    check("and gets it after the second", (p.unlock(three, 2, 5), p.answer(wait1)), ("ok", "ok"))

    wait2 = p.ask(two, 0, 5, ex, long)
    check("lock waits for a close", p.answer(wait2), "waits")
    check("close gives the lock to it", (p.close(one), p.answer(wait2)), ("ok", "ok"))
    wait3 = p.ask(three, 0, 5, ex, long)
    check("another waits", p.answer(wait3), "waits")
    check("close of the waiting handle", (p.close(three), p.answer(wait3)), ("ok", busy))
    check("the lock is still held", p.unlock(two, 0, 5), "ok")
    check("close the others", (p.close(two), p.close(other)), ("ok", "ok"))


def records_inhibit_die(b):
    """A waiting lock while the volume is inhibited and when the handler quits."""
    p = PathPackets(b)
    one, two = (p.keep_open("records", "rw")[0] for _ in (0, 1))
    check("lock before the inhibit", p.lock(one, 0, 5, REC_EXCLUSIVE_IMMED), "ok")
    wait = p.ask(two, 0, 5, REC_EXCLUSIVE, 25)
    check("inhibit", p.answer(p.send(ACTION_INHIBIT, 0xffffffff)), "ok")
    check("timeout while inhibited", p.answer(wait), err(ERROR_LOCK_TIMEOUT))
    check("uninhibit", p.answer(p.send(ACTION_INHIBIT, 0)), "ok")
    check("the lock is kept over it", p.lock(two, 0, 5, REC_EXCLUSIVE_IMMED), err(ERROR_LOCK_COLLISION))
    check("inhibit again", p.answer(p.send(ACTION_INHIBIT, 0xffffffff)), "ok")
    check("lock while inhibited", p.lock(two, 5, 5, REC_EXCLUSIVE_IMMED), err(ERROR_NOT_A_DOS_DISK))
    check("unlock while inhibited", p.unlock(one, 0, 5), "ok")
    check("uninhibit again", p.answer(p.send(ACTION_INHIBIT, 0)), "ok")
    check("the range is free", p.lock(one, 0, 5, REC_EXCLUSIVE_IMMED), "ok")
    wait = p.ask(two, 0, 5, REC_EXCLUSIVE, 60 * 50)
    check("lock waits before the quit", p.answer(wait), "waits")
    p.send(ACTION_DIE)
    check("quit answers the waiting lock", p.answer(wait), err(ERROR_DEVICE_NOT_MOUNTED))


def has_records(p):
    """Whether the handler is built with RECORDLOCKING. One without refuses the unlock as well."""
    fh, _ = p.keep_open("shared", "old")
    res = p.lock(fh, 0, 5, REC_EXCLUSIVE_IMMED)
    if res == "ok":
        return check("unlock the first record", p.unlock(fh, 0, 5), "ok") and p.close(fh) == "ok"
    check("LockRecord and UnLockRecord without RECORDLOCKING", (res, p.unlock(fh, 0, 5)),
          (err(ERROR_NOT_IMPLEMENTED),) * 2)
    p.close(fh)
    return False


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
    check("write emptied", p.put("/emptied", b"abc"), "ok")
    check("hard link to emptied", p.link("emptylink", "emptied"), "ok")
    fh, _ = p.keep_open("emptied", "new")
    b.close_file(fh)
    check("link size after an open that empties the file", p.entries()["emptylink"]["size"], 0)


def packet(p, kind, name, value):
    """ACTION_SET_PROTECT, _COMMENT, _DATE or _OWNER on a name in the root."""
    b = p.b
    with b._lock:
        nb = b._alloc_bstr(name)[1]
        if kind == "date":
            mem = b.vh.alloc.alloc_memory(12, label="DATE")
            for i, n in enumerate(value):
                b.mem.w32(mem.addr + 4 * i, n)
            value = mem.addr
        elif kind == "comment":
            value = b._alloc_bstr(value)[1]
        b.launcher.send_packet(b.state, {"protect": 21, "comment": 28, "date": 34, "owner": 1036}[kind],
                               [0, p.root, nb, value])
        r = b._run_until_replies()
    return p.reply((r[-1][2], r[-1][3]) if r else None)


def listed(p):
    """What ExNext shows of the root: name -> (protection, date, owner, comment)."""
    b, found = p.b, {}
    lock = b.locate(0, "")[0]
    fib = b.vh.alloc.alloc_memory(L.FIB64, label="FIB").addr
    kind = 23
    while True:
        with b._lock:
            b.launcher.send_packet(b.state, kind, [lock, fib >> 2])
            r = b._run_until_replies()
        if not r or not r[-1][2]:
            break
        if kind == 24:
            text = [bytes(b.mem.r8(fib + o + 1 + i) for i in range(b.mem.r8(fib + o))).decode("latin-1")
                    for o in (8, 144)]
            found[text[0]] = (b.mem.r32(fib + 116), tuple(b.mem.r32(fib + 132 + 4 * i) for i in range(3)),
                              b.mem.r32(fib + 224), text[1])
        kind = 24
    b.free_lock(lock)
    return found


def link_properties(p):
    b = p.b
    check("write props", p.put("/props", b"abc"), "ok")
    check("CreateDir propdir", p.mkdir("propdir"), "ok")
    for name in ("props", "propdir"):
        link, late = name + "link", name + "late"
        check("hard link to " + name, p.link(link, name), "ok")
        for i, through in enumerate((link, name)):
            want = (0x101 + i, (7000 + i, 60, 100), 0x10002 + i)
            got = [packet(p, k, through, v) for k, v in zip(("protect", "date", "owner"), want)]
            check("set through " + through, got, ["ok"] * 3)
            seen = listed(p)
            check("%s after it" % name, seen[name][:3], want)
            check("%s after it" % link, seen[link][:3], want)
        check("hard link to %s with properties" % name, p.link(late, name), "ok")
        check("%s has them" % late, listed(p)[late][:3], want)
        check("comment on " + link, packet(p, "comment", link, "mine"), "ok")
        check("comments", [listed(p)[n][3] for n in (name, link, late)], ["", "mine", ""])
    check("write props again", p.put("/props", b"abcd"), "ok")
    seen = listed(p)
    check("propslink after the write", seen["propslink"][:3], seen["props"][:3])
    with b._lock:
        mem = b.vh.alloc.alloc_memory(8, label="TO")
        for i, c in enumerate(b"props\0"):
            b.mem.w8(mem.addr + i, c)
        b.launcher.send_packet(b.state, L.ACTION_MAKE_LINK, [p.root, b._alloc_bstr("soft")[1], mem.addr, 1])
        r = b._run_until_replies()
    check("soft link", bool(r and r[-1][2]), True)
    before = listed(p)
    got = [packet(p, k, "soft", v) for k, v in (("protect", 1), ("date", (1, 2, 3)), ("owner", 9))]
    check("set through a soft link", got, [err(ERROR_IS_SOFT_LINK)] * 3)
    check("nothing changed", listed(p), before)
    check("comment on a soft link", packet(p, "comment", "soft", "own"), "ok")
    return {n: v for n, v in listed(p).items() if n.startswith(("props", "soft"))}


def read_all(b, path):
    fh, _ = b.open_file(path)
    got = bytearray()
    while chunk := b.read_handle(fh, 65536):
        got += chunk
    b.close_file(fh)
    return bytes(got)


def set_size(b, fh, size):
    with b._lock:
        pkt, _ = b.launcher.send_set_file_size(b.state, fh, size)
        r = b._run_until_reply(pkt, "set_file_size")
    return r[0] if r else -1


def two_writers(p, seed, close_first):
    b, rnd, name = p.b, random.Random(seed), "/two%d" % seed
    check("write %s" % name, p.put(name, b""), "ok")
    check("hard link to %s" % name, p.link(name[1:] + "link", name[1:]), "ok")
    fhs = [p.keep_open(name[1:], "rw")[0] for _ in (0, 1)]
    if not check("two MODE_READWRITE handles on %s" % name, all(fhs), True):
        for fh in filter(None, fhs):
            b.close_file(fh)
        return
    model, pos, bad = bytearray(), [0, 0], []
    for step in range(300):
        h, k = rnd.randrange(2), rnd.random()
        if k < 0.5:
            data = rnd.randbytes(rnd.choice((1, 100, 512, 3000, 20000)))
            if b.write_handle(fhs[h], data) != len(data):
                bad.append("step %d write" % step)
            model[pos[h]:pos[h] + len(data)] = data
            pos[h] += len(data)
        elif k < 0.7:
            to = rnd.randrange(len(model) + 1)
            b.seek_handle(fhs[h], to)
            pos[h] = to
        elif k < 0.85:
            n = rnd.choice((10, 600, 5000))
            got = b.read_handle(fhs[h], n) or b""
            if got != bytes(model[pos[h]:pos[h] + n]):
                bad.append("step %d read" % step)
            pos[h] += len(got)
        elif model:
            size = rnd.randrange(len(model))
            if set_size(b, fhs[h], size) != size:
                bad.append("step %d set file size" % step)
            del model[size:]
            pos = [min(x, size) for x in pos]
        if step % 25 == 24 and read_all(b, name) != bytes(model):
            bad.append("step %d content" % step)
    check("%s matches the model after every step" % name, bad[:3], [])
    order = (0, 1) if close_first == 0 else (1, 0)
    for h in order:
        b.close_file(fhs[h])
    check("%s read back after the close" % name, read_all(b, name) == bytes(model), True)
    check("size of its hard link", p.entries()[name[1:] + "link"]["size"], len(model))
    return name, bytes(model)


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
        linked = link_properties(p)
        shared_opens(p)
        with_records = has_records(p)
        if with_records:
            records(p)
        written = [two_writers(p, seed, seed % 2) for seed in (1, 2, 3, 4)]
        b.free_lock(p.root)
    finally:
        b.flush_volume()
        b.close()
    b = L.open_bridge(Path(image), Path(driver))
    try:
        kept(b, *short, "after a remount")
        kept(b, *wide, "after a remount")
        seen = listed(PathPackets(b))
        check("links after a remount", {n: seen.get(n) for n in linked}, linked)
        check("link size after a remount", {e["name"]: e["size"] for e in b.list_dir_path("/")}.get("link"), 1000)
        for name, data in filter(None, written):
            check("%s read back after a remount" % name, read_all(b, name) == data, True)
        if with_records:
            records_inhibit_die(b)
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
