#!/usr/bin/env python3
"""Long-running, deterministic PFS3 allocation and data-integrity stress test.

The input image is expected to be a disposable, freshly formatted PFS3 HDF.
The companion stress.sh script creates that copy and formats it before calling
this program.  All file operations go through the real m68k filesystem handler
using AmiFUSE's HandlerBridge.
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import os
import shlex
import subprocess
import sys
from dataclasses import dataclass, field
from functools import lru_cache
from pathlib import Path

from amifuse.fuse_fs import HandlerBridge


IO_CHUNK = 64 * 1024
PATTERN_SIZE = 4093
MAX_FILES = 4096
ERROR_DISK_FULL = 221


@dataclass
class Patch:
    offset: int
    size: int
    seed: int


@dataclass
class FileState:
    name: str
    size: int
    seed: int
    patches: list[Patch] = field(default_factory=list)


@lru_cache(maxsize=None)
def pattern_block(seed: int) -> bytes:
    key = seed.to_bytes(16, "big", signed=False)
    return hashlib.shake_256(b"pfs3aio-stress\0" + key).digest(PATTERN_SIZE)


def pattern(seed: int, offset: int, size: int) -> bytes:
    block = pattern_block(seed)
    start = offset % len(block)
    count = start + size
    return (block * ((count + len(block) - 1) // len(block)))[start:count]


def expected_data(state: FileState, offset: int, size: int) -> bytes:
    data = bytearray(pattern(state.seed, offset, size))
    end = offset + size
    for patch in state.patches:
        patch_end = patch.offset + patch.size
        overlap_start = max(offset, patch.offset)
        overlap_end = min(end, patch_end)
        if overlap_start >= overlap_end:
            continue
        dst = overlap_start - offset
        data[dst:dst + overlap_end - overlap_start] = pattern(
            patch.seed, overlap_start, overlap_end - overlap_start
        )
    return bytes(data)


class StressVolume:
    def __init__(self, image: Path, driver: Path, read_only: bool = False):
        self.bridge = HandlerBridge(image, driver, read_only=read_only)
        self.read_only = read_only

    def close(self) -> None:
        try:
            if not self.read_only:
                self.bridge.flush_volume()
        finally:
            # amitools reports expected unexpunged emulated libraries at every
            # HandlerBridge shutdown.  The same diagnostics occur after a
            # normal `amifuse verify`; suppress that per-remount noise.
            sink = io.StringIO()
            with (
                contextlib.redirect_stdout(sink),
                contextlib.redirect_stderr(sink),
            ):
                self.bridge.close()

    def disk_info(self) -> dict:
        info = self.bridge.get_disk_info()
        if not info:
            raise RuntimeError("ACTION_DISK_INFO did not return volume geometry")
        return info

    def root_entries(self) -> dict[str, dict]:
        return {entry["name"]: entry for entry in self.bridge.list_dir_path("/")}

    def _close_file(self, handle: int, directory_lock: int) -> None:
        try:
            self.bridge.close_file(handle)
        finally:
            self.bridge.free_lock(directory_lock)

    def write_file(self, name: str, size: int, seed: int) -> tuple[int, bool]:
        """Return the bytes written and whether the volume ran full.

        Any failure other than ERROR_DISK_FULL is an error, not a full disk.
        """
        opened, error = self.bridge.open_file_reply(
            "/" + name, os.O_WRONLY | os.O_CREAT | os.O_TRUNC
        )
        if opened is None:
            if error != ERROR_DISK_FULL:
                raise RuntimeError(f"could not create {name} (DOS error {error})")
            return 0, False
        handle, directory_lock = opened
        written = 0
        disk_full = False
        try:
            while written < size:
                count = min(IO_CHUNK, size - written)
                result, error = self.bridge.write_handle_reply(
                    handle, pattern(seed, written, count)
                )
                if result < 0:
                    if error != ERROR_DISK_FULL:
                        raise RuntimeError(
                            f"write to {name} failed at offset {written} "
                            f"(DOS error {error})"
                        )
                    # The chunks before this one stay in the file.
                    disk_full = True
                    break
                if result > count:
                    raise RuntimeError(
                        f"handler over-reported write to {name}: {result} > {count}"
                    )
                written += result
                if result != count:
                    break
        finally:
            self._close_file(handle, directory_lock)
        self.bridge.flush_volume()
        return written, disk_full

    def patch_file(self, state: FileState, offset: int, size: int, seed: int) -> int:
        opened = self.bridge.open_file("/" + state.name, os.O_RDWR)
        if opened is None:
            raise RuntimeError(f"could not open {state.name} for partial rewrite")
        handle, directory_lock = opened
        written = 0
        try:
            while written < size:
                count = min(IO_CHUNK, size - written)
                result, error = self.bridge.write_handle_at(
                    handle,
                    offset + written,
                    pattern(seed, offset + written, count),
                )
                if result < 0:
                    raise RuntimeError(
                        f"patch of {state.name} failed at offset "
                        f"{offset + written} (DOS error {error})"
                    )
                if result > count:
                    raise RuntimeError(
                        f"handler over-reported patch to {state.name}: "
                        f"{result} > {count}"
                    )
                written += result
                if result != count:
                    break
        finally:
            self._close_file(handle, directory_lock)
        self.bridge.flush_volume()
        return written

    def delete_file(self, name: str, missing_ok: bool = False) -> None:
        root_lock, _ = self.bridge.locate(0, "")
        if root_lock == 0:
            raise RuntimeError("could not lock the volume root for deletion")
        try:
            result, error = self.bridge.delete_object(root_lock, name)
        finally:
            self.bridge.free_lock(root_lock)
        if result == 0 and not missing_ok:
            raise RuntimeError(f"could not delete {name} (DOS error {error})")
        self.bridge.flush_volume()


def seed_for(run_seed: int, pass_number: int, sequence: int, kind: int) -> int:
    return (
        (run_seed & 0xFFFFFFFF) << 64
        | (pass_number & 0xFFFF) << 48
        | (sequence & 0xFFFFFFFF) << 8
        | (kind & 0xFF)
    )


def choose_request_size(target: int, sequence: int, free_bytes: int) -> int:
    numerators = (1, 3, 5, 2, 7, 4, 6)
    denominators = (1, 4, 4, 1, 4, 3, 5)
    index = sequence % len(numerators)
    request = target * numerators[index] // denominators[index]
    if free_bytes < target * 2:
        request = free_bytes + IO_CHUNK
    return max(1, request)


def fill_to_enospc(
    volume: StressVolume,
    files: dict[str, FileState],
    run_seed: int,
    pass_number: int,
    target_files: int,
    max_file_size: int,
) -> tuple[int, int]:
    info = volume.disk_info()
    block_size = info["bytes_per_block"]
    free_bytes = max(0, info["num_blocks"] - info["num_blocks_used"]) * block_size
    target = max(IO_CHUNK, free_bytes // max(1, target_files))
    target = min(target, max_file_size)
    created = 0
    bytes_written = 0

    for sequence in range(MAX_FILES):
        info = volume.disk_info()
        free_bytes = max(
            0, info["num_blocks"] - info["num_blocks_used"]
        ) * info["bytes_per_block"]
        request = choose_request_size(target, sequence, free_bytes)
        request = min(request, max_file_size)
        name = f"S{pass_number:02x}{sequence:04x}"
        while name in files:
            sequence += 1
            name = f"S{pass_number:02x}{sequence:04x}"
        file_seed = seed_for(run_seed, pass_number, sequence, 1)
        written, disk_full = volume.write_file(name, request, file_seed)
        if written == 0:
            if disk_full:
                files[name] = FileState(name=name, size=0, seed=file_seed)
                created += 1
            elif name in volume.root_entries():
                volume.delete_file(name)
            break
        files[name] = FileState(name=name, size=written, seed=file_seed)
        created += 1
        bytes_written += written
        if written < request:
            print(
                f"    disk-full partial write: {name} "
                f"{written:,}/{request:,} bytes"
            )
        if disk_full:
            break
    else:
        raise RuntimeError(f"fill did not reach ENOSPC after {MAX_FILES} files")

    # Keep creating one-byte files if the large-file stop left a tiny usable
    # fragment.  The pass is only full once even this smallest write fails.
    for probe in range(MAX_FILES):
        probe_name = f"P{pass_number:02x}{probe:04x}"
        probe_seed = seed_for(run_seed, pass_number, MAX_FILES + probe + 1, 2)
        probe_written, disk_full = volume.write_file(probe_name, 1, probe_seed)
        if not probe_written:
            if disk_full:
                files[probe_name] = FileState(probe_name, 0, probe_seed)
                created += 1
            elif probe_name in volume.root_entries():
                volume.delete_file(probe_name)
            break
        files[probe_name] = FileState(probe_name, probe_written, probe_seed)
        created += 1
        bytes_written += probe_written
        if disk_full:
            break
    else:
        raise RuntimeError(
            f"one-byte fill did not reach ENOSPC after {MAX_FILES} files"
        )

    return created, bytes_written


def first_difference(actual: bytes, expected: bytes) -> int:
    for index, (left, right) in enumerate(zip(actual, expected)):
        if left != right:
            return index
    return min(len(actual), len(expected))


def verify_all(
    image: Path,
    driver: Path,
    files: dict[str, FileState],
    label: str,
) -> str:
    volume = StressVolume(image, driver, read_only=True)
    digest = hashlib.sha256()
    try:
        entries = volume.root_entries()
        actual_names = set(entries)
        expected_names = set(files)
        if actual_names != expected_names:
            missing = sorted(expected_names - actual_names)
            extra = sorted(actual_names - expected_names)
            raise RuntimeError(
                f"{label}: directory mismatch: missing={missing[:8]} "
                f"extra={extra[:8]}"
            )

        for name in sorted(files):
            state = files[name]
            entry = entries[name]
            if entry.get("dir_type", 0) > 0:
                raise RuntimeError(f"{label}: {name} changed from file to directory")
            if entry.get("size") != state.size:
                raise RuntimeError(
                    f"{label}: {name} has size {entry.get('size')}, "
                    f"expected {state.size}"
                )
            opened = volume.bridge.open_file("/" + name, os.O_RDONLY)
            if opened is None:
                raise RuntimeError(f"{label}: could not open {name} for validation")
            handle, directory_lock = opened
            offset = 0
            try:
                while offset < state.size:
                    count = min(IO_CHUNK, state.size - offset)
                    actual = volume.bridge.read_handle(handle, count)
                    if not actual:
                        raise RuntimeError(
                            f"{label}: short read from {name} at offset {offset}"
                        )
                    expected = expected_data(state, offset, len(actual))
                    if actual != expected:
                        delta = first_difference(actual, expected)
                        raise RuntimeError(
                            f"{label}: content mismatch in {name} "
                            f"at offset {offset + delta}"
                        )
                    digest.update(name.encode("ascii"))
                    digest.update(offset.to_bytes(8, "big"))
                    digest.update(actual)
                    offset += len(actual)
            finally:
                volume._close_file(handle, directory_lock)
    finally:
        volume.close()
    return digest.hexdigest()


def churn_pass(
    image: Path,
    driver: Path,
    files: dict[str, FileState],
    args: argparse.Namespace,
    pass_number: int,
) -> tuple[int, int, int, int, int]:
    volume = StressVolume(image, driver)
    deleted = patched = rewritten = added = bytes_added = 0
    try:
        names = sorted(files)
        if len(names) < 4:
            raise RuntimeError("too few files for a mixed churn pass")

        delete_names = names[pass_number % 4::4]
        if not delete_names:
            delete_names = [names[pass_number % len(names)]]
        for name in delete_names:
            volume.delete_file(name)
            del files[name]
            deleted += 1

        survivors = sorted(files)
        patch_names = survivors[pass_number % 3::3]
        for sequence, name in enumerate(patch_names):
            state = files[name]
            if state.size < 3:
                continue
            patch_size = min(32 * 1024 + (sequence * 997) % (96 * 1024), state.size)
            span = state.size - patch_size
            offset = 0 if span == 0 else (sequence * 65537 + pass_number * 4099) % (span + 1)
            patch_seed = seed_for(args.seed, pass_number, sequence, 3)
            written = volume.patch_file(state, offset, patch_size, patch_seed)
            if written == 0:
                raise RuntimeError(f"partial rewrite of {name} wrote no data")
            state.patches.append(Patch(offset, written, patch_seed))
            patched += 1

        rewrite_candidates = [name for name in survivors if name not in patch_names]
        rewrite_names = rewrite_candidates[pass_number % 5::5]
        for sequence, name in enumerate(rewrite_names):
            old = files[name]
            factors = (1, 3, 5, 7)
            divisors = (2, 4, 4, 8)
            new_size = max(
                1,
                min(
                    args.max_file_size,
                    old.size * factors[sequence % 4] // divisors[sequence % 4],
                ),
            )
            rewrite_seed = seed_for(args.seed, pass_number, sequence, 4)
            written, disk_full = volume.write_file(name, new_size, rewrite_seed)
            if disk_full:
                raise RuntimeError(
                    f"disk full during planned rewrite of {name}"
                )
            if written == 0:
                raise RuntimeError(f"full rewrite of {name} wrote no data")
            files[name] = FileState(name, written, rewrite_seed)
            rewritten += 1

        added, bytes_added = fill_to_enospc(
            volume,
            files,
            args.seed,
            pass_number,
            args.target_files,
            args.max_file_size,
        )
    finally:
        volume.close()
    return deleted, patched, rewritten, added, bytes_added


def run_pfsdoctor(command: str, image: Path, driver: Path) -> None:
    argv = shlex.split(command)
    if not argv:
        raise RuntimeError("--pfsdoctor-command is empty")
    had_image_placeholder = any("{image}" in item for item in argv)
    argv = [
        item.replace("{image}", str(image)).replace("{driver}", str(driver))
        for item in argv
    ]
    if not had_image_placeholder:
        argv.append(str(image))
    print("== pfsdoctor gate ==")
    print("    " + shlex.join(argv))
    result = subprocess.run(argv, check=False)
    if result.returncode != 0:
        raise RuntimeError(
            f"pfsdoctor wrapper exited with status {result.returncode}"
        )
    print("    PASS: pfsdoctor wrapper reported a clean filesystem")


def parse_size(value: str) -> int:
    suffixes = {
        "k": 1024,
        "ki": 1024,
        "m": 1024**2,
        "mi": 1024**2,
        "g": 1024**3,
        "gi": 1024**3,
    }
    lowered = value.lower()
    for suffix, multiplier in sorted(suffixes.items(), key=lambda item: -len(item[0])):
        if lowered.endswith(suffix):
            return int(lowered[:-len(suffix)]) * multiplier
    return int(value)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="disposable, formatted HDF")
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--passes", type=int, default=8)
    parser.add_argument("--seed", type=lambda value: int(value, 0), default=0x50465333)
    parser.add_argument("--target-files", type=int, default=64)
    parser.add_argument("--max-file-size", type=parse_size, default=parse_size("8Mi"))
    parser.add_argument(
        "--pfsdoctor-command",
        help=(
            "external checker wrapper; {image} and {driver} are substituted, "
            "and the image is appended if {image} is absent"
        ),
    )
    parser.add_argument(
        "--require-pfsdoctor",
        action="store_true",
        help="fail instead of skipping when no pfsdoctor wrapper was supplied",
    )
    args = parser.parse_args()
    if args.passes < 1:
        parser.error("--passes must be at least 1")
    if args.target_files < 8:
        parser.error("--target-files must be at least 8")
    if args.max_file_size < IO_CHUNK:
        parser.error(f"--max-file-size must be at least {IO_CHUNK}")
    return args


def main() -> int:
    args = parse_args()
    image = args.image.resolve()
    driver = args.driver.resolve()
    if not image.is_file():
        raise RuntimeError(f"image does not exist: {image}")
    if not driver.is_file():
        raise RuntimeError(f"driver does not exist: {driver}")

    print(f"== PFS3 long stress: {image}")
    print(
        f"   passes={args.passes} seed=0x{args.seed:x} "
        f"target_files={args.target_files}"
    )
    initial = StressVolume(image, driver, read_only=True)
    try:
        entries = initial.root_entries()
        if entries:
            raise RuntimeError(
                "stress image is not empty; use tests/stress.sh to format a copy"
            )
        info = initial.disk_info()
        total = info["num_blocks"] * info["bytes_per_block"]
        free = (info["num_blocks"] - info["num_blocks_used"]) * info["bytes_per_block"]
        print(
            f"   volume={total:,} bytes usable, {free:,} bytes initially free, "
            f"block={info['bytes_per_block']}"
        )
    finally:
        initial.close()

    files: dict[str, FileState] = {}
    volume = StressVolume(image, driver)
    try:
        created, written = fill_to_enospc(
            volume,
            files,
            args.seed,
            0,
            args.target_files,
            args.max_file_size,
        )
    finally:
        volume.close()
    print(f"== initial fill: {created} files, {written:,} bytes, ENOSPC reached")
    digest = verify_all(image, driver, files, "initial fill")
    print(f"    PASS: remount and byte verification ({digest[:16]})")

    for pass_number in range(1, args.passes + 1):
        deleted, patched, rewritten, added, bytes_added = churn_pass(
            image, driver, files, args, pass_number
        )
        print(
            f"== pass {pass_number}/{args.passes}: deleted={deleted} "
            f"patched={patched} rewritten={rewritten} refilled={added} "
            f"({bytes_added:,} bytes)"
        )
        digest = verify_all(image, driver, files, f"pass {pass_number}")
        print(
            f"    PASS: {len(files)} files survive remount byte-exact "
            f"({digest[:16]})"
        )

    if args.pfsdoctor_command:
        run_pfsdoctor(args.pfsdoctor_command, image, driver)
    elif args.require_pfsdoctor:
        raise RuntimeError(
            "pfsdoctor verification required but --pfsdoctor-command was not supplied"
        )
    else:
        print(
            "== pfsdoctor gate: SKIP (pass --pfsdoctor-command with an "
            "emulator wrapper to enable)"
        )

    print(
        f"== PASS: long stress completed; final image retained at {image}"
    )
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("ERROR: interrupted", file=sys.stderr)
        sys.exit(130)
    except Exception as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(1)
