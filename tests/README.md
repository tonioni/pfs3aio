# pfs3aio test rig

Two layers of tests for the pfs3aio driver; `live/` also covers pfsdoctor.

## `live/` — proofs that the fixes changed behaviour (fail on broken, pass on fixed)

Each `live/*_live.c` lifts a **real function out of this checkout's driver source**,
compiles it with a small mock, and asserts *correct* behaviour — nothing about
"old vs new". So on a tree that still has the bug the test FAILS, and once the
corresponding fix is applied it PASSES. That is what makes it a proof the fix did
something, rather than a demonstration that always passes.

```sh
bash tests/live/run.sh                       # test this checkout's source (../..)
SRCROOT=/path/to/other/tree bash tests/live/run.sh
```

The test binaries and extracted functions are written to `build/tests/live` (see
[Generated files](#generated-files)), never into `tests/`.

It needs only a host C compiler. It prints one line per assertion plus a
`live: N passed, M failed` summary and exits non-zero if anything failed. `run.sh`
finds the tests with `live/*_live.c`, so a new test needs no registration; the
`@src`/`@func` tags in its header name the functions it lifts (a later `@src` switches the file; matched at column 0
of the source, as a definition of exactly that name; if a name is defined more than
once, such as a `DEBUGMODE` stub, the last definition is used). Each test is written to FAIL on a tree that still
has the bug it covers and to PASS once it is fixed. `live/live.h` holds what the tests share: the Amiga integer
types, `TRUE`/`FALSE`/`DOSTRUE`/`DOSFALSE`, the DOS error values of `dos/dos.h` and the `CHECK` macro with its
`fails` counter. A test takes on-disk constants and blocks from `pfs3disk.h` of the source under test unless
its mock needs other fields or a different layout. Covered:

| test | fix it proves |
|------|---------------|
| `reserved_bitmap_live.c` | Reject inconsistent reserved ranges and undersized root bitmaps before allocation; preserve exact-capacity and partial-word bitmaps; queued reserved frees are applied once and undone exactly |
| `blocksize_live.c`      | logical block size normalized to a power of two (blockshift/blocklogshift agree) |
| `partlimit_live.c`      | partition end saturates instead of wrapping past 2^32 sectors (no inverted partition) |
| `ds_retry_live.c`       | DirectSCSI retry restarts in range instead of re-applying blocklogshift and writing outside the partition |
| `ds_maxtransfer_live.c` | DirectSCSI maxtransfer in native sectors (a 16 KiB MaxTransfer with 4 KB blocks no longer rounds to 0) |
| `freeanode_live.c`      | FreeAnode marks the correct anodeblock (non-split and split mode, reserved anodes), reports a failed SaveAnode as FALSE without marking, ignores out-of-range seqnrs |
| `update_cleanup_live.c` | The root write carries the queued reserved frees; a failed one takes them back and keeps the queue |
| `pending_retry_live.c` | A block whose relocation fails marks its volume; `RetryPendingBlocks` relocates it and clears the mark, keeps the mark when the retry fails, and reads no cache list while nothing is marked |
| `writeback_live.c` | Relative writeback deadline survives one-second reads and continuous packet traffic; idle flushing, retries and inhibit remain safe; idle reindex steps wait for the activity timeout and are committed before motor off |
| `directory_bounds_live.c` | Reject oversized directory entries and out-of-entry names/comments before caching; safely rewrite valid entries with maximum-length strings |
| `dd_close_live.c` | `dd_Close` always removes the fileentry (failed volume check, flushed dirblock, ghost volume), so a ghost volume can die |
| `allocation_live.c` | `InitAllocation`: corrupt free-space counters cannot make the allocator wrap, and the bitmap block count stays within what `GetBitmapBlock` can address |
| `freelist_live.c` | `UpdateFreeList` marks the freed ranges in the bitmap as a model that sets bit after bit does, over longwords and bitmap blocks, `UndoFreeList` takes them back, and an unreadable bitmap block leaves nothing freed |
| `anodechain_live.c` | `MakeAnodeChain` fails on an anode chain whose `next` links loop instead of allocating until memory runs out; long valid chains still build |
| `blocksize_zero_live.c` | `CalculateBlockSize` with a zero (or wrapping) `de_SizeBlock` falls back to 512 bytes instead of spinning forever |
| `dir_integrity_live.c` | `IsChildOf` treats a `GetParent` failure or a cyclic parent chain as an error, and walks a valid chain of any depth |
| `lru_alloc_live.c` | `AllocLRU` never evicts the block it just handed out (no double hand-out) and gives up instead of looping when the cache cannot grow |
| `partlimit_failclosed_live.c` | `SetPartitionLimits` fails closed (firstblock > lastblock) for invalid geometry; valid partitions keep their limits |
| `dosenvec_short_live.c` | `PadDosEnvec`: a DosEnvec shorter than de_DosType (but with the cylinder range) is copied and padded with defaults, never read or written past its end, and holds no DosType (so it is neither registered under, nor tested for, a garbage DosType); tables too short to locate the partition are refused |
| `bitmapindex_live.c` | `CheckBitmapIndex` rejects a supermode rootblock whose bitmap index points outside the reserved area at mount; formatter-written layouts are accepted |
| `dd_notify_live.c` | `RemoveNotify` (ACTION_REMOVE_NOTIFY and `Quit`) takes a pending notify request off whichever volume it is queued on (also an older, non-current one, with no current volume, or in `Quit`'s own list) and frees it; our messages still queued at the client's port are taken back and the counters follow, so nothing is left for the caller to free under it |
| `dd_relabel_live.c` | `dd_Relabel` refuses empty names, `:` and `/` and names over 30 characters before touching the volume; the new name is an `AllocVec` block that `FreeDosEntry` can free, and a failed write frees it again |
| `newfile_live.c` | `NewFile` on an overwrite whose `AddToDeldir` fails puts the old chain's head back in the original anode and frees the replacement, instead of leaving the old data blocks orphaned |
| `format_reject_live.c` | `FDSFormat` writes nothing to the disk on any failure (bad DosEnvec, tiny partition, reserved area larger than the partition, a failing bitmap, root directory or deldir) and a rejected DosEnvec leaves the geometry in use alone; the boot block is written last; a reserved area asked for in KiB is counted in reserved blocks of 1 or 4 KiB, also below the default but never below the minimum the bitmap needs, and more than a volume holds is refused; only `ACTION_FORMAT` shows the version requester |
| `anode_range_live.c` | `GetAnode`/`SaveAnodeInternal` reject exactly the anode numbers the old divide-based test rejected (every `anodesperblock` 1..0xFFFF, brute-forced), without a 32-bit divide; split mode ignores the limit. Passes on master too: a guard that the 68000 rewrite changed nothing |
| `anode_walk_live.c` | `CorrectAnode` stops on a looping or self-linked anode chain instead of walking forever; long valid chains still resolve and reduce the offset correctly |
| `dblk_walk_live.c` | `GetAnodeOfDBlk` fails on a broken or looping chain and reports the previous anode; `UpdateDBLK` and `FreeEmptyDBlk` honour the failure; `RemoveEmptyDBlocks` keeps the first block and skips locked blocks |
| `resizelru_live.c` | The real `ResizeLRU` clamps to `MIN_BUFFERS`/`MAX_BUFFERS`, never grows past the maximum, keeps its counts consistent through growth, shrinking and a failed allocation, and leaves locked, unlinked and pending blocks alone |
| `dir_links_live.c` | The link-list walks (`UpdateLinks`, `UpdateLinkDir`, `MoveLink`, `CreateLink`) follow a valid list of any length and stop on a cyclic one; `UpdateLinks` gives every link the size, date, protection and owner; `CreateLink` refuses a volume, soft-link or dir-link target with `ERROR_OBJECT_WRONG_TYPE` and reports `ERROR_DISK_FULL` (freeing the anode); `CreateRollover` reports `ERROR_DISK_FULL` on each failure path |
| `dir_deletelink_live.c` | `DeleteLink` follows a list of any length, fetches the master before changing anything (an unreadable master fails with nothing modified, a missing one is a dangling link and fine) and refetches it afterwards; `RemapLinks` sets the new parent of a promoted directory, not of a file, and changes nothing without the free blocks for the change |
| `dir_getparent_live.c` | `GetParent` finds the entry of a directory in its parent and never takes the end mark of a dirblock, which can still hold the anode of an entry that moved to another block, for that entry |
| `dir_setparent_live.c` | `SetDirParent` updates every dirblock of a multi-block, multi-anode directory and fails on an unreadable anode or block; `RenameAndMove` refuses a move into the directory's own subtree or a broken parent chain or without the free blocks for it, and fails with `metadata_error` if the new parent cannot be written |
| `dir_misc_live.c` | `KillEmpty` deletes real directories only (not a link to one); `DeleteDir` deletes a chain of any length and ends on a looping one; `NewDir` reports `ERROR_OBJECT_IN_USE` and releases the anode and entry when it cannot be listed |
| `dirblk_free_live.c` | `RenameAcrossDirs` frees a directory block it leaves empty once no lock or ExNext position points into it (an ExNext position is moved on first), else marks it dirty; `RemoveDirEntry` still marks it dirty; a leaf that keeps entries is offered to `IxMergeLeaf`, with the new entry of a rename tracked |
| `setdeldir_live.c` | `SetDeldir` changes the deldir size of a clean volume as of a dirty one, refuses it when the commit before fails, on a size outside 0 to 32 and while the deldir or a deleted file is locked, frees the deleted files of dropped blocks and keeps the blocks it could add on a full disk |
| `setfnsize_live.c` | `dd_SetFileSize` (setfnsize) answers the current size for 0, sets 30 to 107 when not below the current size with `MODE_LONGFN` and a dirty volume, refuses a smaller size with `ERROR_BAD_NUMBER`, 108 and more with `ERROR_OBJECT_TOO_LARGE`, a volume without a rootblock extension with `ERROR_NO_DISK` and another disk id |
| `setlargefile_live.c` | `dd_SetLargeFile` (setlargefile) answers the state for 0, switches `MODE_LARGEFILE` on for a `PFS\2` volume and keeps it on, refuses a `PFS\1` volume and any value but 0 and 1 with `ERROR_BAD_NUMBER`, a volume without a rootblock extension with `ERROR_NO_DISK` and another disk id |
| `dir_chainwalk_live.c` | `IsDelfileValid` and the search for the previous block in `MoveToPrevious` end on a looping anode chain with an error; valid chains are walked |
| `dir_examine_live.c` | `GetFirstEntry`/`GetNextEntry` end an ExNext/ExAll walk on a looping anode chain with `PFS_ERROR_INCONSISTENT`, also a loop of empty blocks inside one call; an anode number linked in again ahead of the position on a chain that ends is not a loop |
| `dir_isempty_live.c` | `DirIsEmpty` follows a chain of empty directory blocks of any length and ends on a looping one with `PFS_ERROR_INCONSISTENT` |
| `dir_entries_live.c` | `ExamineAll`/`FillInData` return `PFS_ERROR_INCONSISTENT` for an entry whose name and comment do not fit it instead of retrying it forever (a plain "does not fit the buffer" stays 0); `SearchInDir` and `SearchInDeldir` handle maximum-length names without overflowing their buffer; with indexing on, `SearchInDir` notes a directory of more blocks without a usable index for the idle reindex |
| `dd_openfromlock_live.c` | `dd_OpenFromLock` adds the new fileentry before removing the lock (a failed open leaves the lock usable), hiding the lock from its own conflict check meanwhile |
| `dd_makelink_live.c` | `dd_MakeLink` refuses a hard link to a volume lock, soft link, link to a dir or deldir file with `ERROR_OBJECT_WRONG_TYPE` before `CreateLink` is called; files, real dirs and file links still get through |
| `dd_signalidle_live.c` | `dd_SignalIdle` reports a failed allocation as `ERROR_NO_FREE_STORE` and queues nothing; valid handles are queued and unlinked from the head, middle and tail |
| `packet_dispatch_live.c` | `PacketMutatesFilesystem` reads the `rolloverinfo` of `ACTION_SET_ROLLOVER` from the right argument; `NormalCommands` does not overwrite the reply of FINDUPDATE/FINDOUTPUT/CREATE_DIR with a metadata-error rejection (which would leak the entry they returned) but still rejects every other mutation; `InhibitedCommands` formats on `ACTION_PFS_FORMAT` only while inhibited |
| `indexing_hash_live.c` | `NameHash` gives fixed values for ASCII and Latin-1 names; `tests/indexing.py` checks the hash of `tests/pfs3img.py` and `pfsdoctor_indexing_live.c` the doctor's against the same values |
| `indexing_split_live.c` | `IxSplitLeaf` moves the upper half of a full leaf by hash to a new leaf behind it, with the item of its lowest hash, and locks, listings and the entry a rename tracks follow the moved entries; a key above every hash of the leaf gets a new empty leaf; a leaf of one hash is not split; without a block nothing changes. `IxMergeLeaf` moves a leaf under a third full to the start of the next one, which takes its range, frees it and moves the references, and leaves a fuller leaf, a next leaf elsewhere in the chain or one without a third free alone. `IxSplitIndex` makes the root block first, and without a block for the new index block the root names the old one alone and the next split goes on |
| `indexing_reindex_live.c` | `IxReindex` walks on from the anode in front of the block the last step moved and does not read the leaves in front again; only a walk from the first block that finds nothing ends the reindex, so a block in front that holds entries again is moved first; a resume anode that was freed, belongs to another directory or names a data block is not used; a new reindex starts at the first block |
| `indexing_idle_live.c` | `IxIdle` reindexes the noted directories while idle, an unfinished reindex first; a listing defers it, an update gives back the reserved blocks a dirty volume lacks; a deleted directory is forgotten without reading outside the reserved area; a directory too large for the index or whose reindex fails is given up, its shadow index dropped once the spare reserved blocks take it; nothing happens without indexing, without a rootblock extension, with a metadata error, soft protected, inhibited, in sleep mode or write protected |
| `idle_steps_live.c` | `IxIdleSteps` makes up to 16 reindex steps per timer tick and none while a packet, a disk change or a reset waits |
| `setindexing_live.c` | `dd_SetIndexing` (setindexing) answers the state, switches on after a commit with `index_epoch` at the rootblock datestamp, drops and steps one directory, takes a directory the user reindexes away from the idle reindex, switches back to `PFS\1` or `PFS\2` as Format chooses, and refuses a bad value, an unknown id and a volume without a rootblock extension |
| `volume_probe_live.c` | `ProbeRootBlock` refuses a rootblock without `MODE_HARDDISK` or with `rblkcluster` outside 1..521, retries with 512-byte blocks once, resets the block size first and never touches the data cache; refuses `MODE_INDEXING` outside PFS\3 and PFS\3 without it |
| `getcurrentroot_live.c` | `GetCurrentRoot` restores block size, softprotect, protectkey and the error handler after a probe and reports the block size it found; `CheckCurrentVolumeBack` accepts any readable disk when there is no current volume |
| `newvolume_live.c` | `SwitchBlockSize` rolls geometry and data cache back when it cannot allocate; `NewVolume` invalidates only clean data-cache slots (dirty ones still belong to the old volume), switches block size only when it differs, and inserts nothing if that fails |
| `drivegeom_live.c` | `GetDriveGeometry` saturates the total sector count instead of wrapping (which would defeat the maximum-size check of `FDSFormat`) and tolerates a zero cylinder size |
| `init_checks_live.c` | `DoPostponed` fails a corrupt "blocks done" count instead of wrapping the free-space counters, and `alloc_available` saturates at zero |
| `initialize_live.c` | `Initialize` rejects a DosEnvec too short to locate the partition and a `de_SizeBlock` outside 1..1024 before allocating anything; defaults `de_MaxTransfer` 0 to 0x20000 and keeps other values; assigns the allocator pointers before every failure return (`Quit` uses them after a failed init); works on `envcopy` for a table without a DosType and in place for one that has it; calls `AddToFSResource` only when `de_TableSize >= DE_DOSTYPE` |
| `fsresource_live.c` | `AddToFSResource` ignores a zero DosType or a NULL seglist; a valid pair is registered, a duplicate DosType keeps the old entry, and failed allocations leave nothing half-built |
| `datacache_live.c` | `InitDataCache` frees both blocks and resets the size after a failed allocation; `FreeDataCache` resets the size, so a later loop over the slots cannot touch freed memory |
| `pfsdoctor_askuser_live.c` | pfsdoctor: a question ends as a cancel when the standard input is at its end, instead of being asked forever, and after Ctrl-C, on a console also without RETURN; the answers `1` and `0`, another key and `NONINTERACTIVE` work as before |
| `pfsdoctor_chainloop_live.c` | pfsdoctor: `ChainLoopEnd` finds the anode where a looping directory anode chain links back (0 for a chain that ends or cannot be read) with fewer than six reads per anode |
| `pfsdoctor_indexing_live.c` | pfsdoctor: `CheckIndex` accepts a consistent index, with one index block or under a root block, and drops one with a leaf out of hash order, a name outside its item, items out of order, an index block below its root item, a block that is no leaf, a leaf whose last entry or its name runs past the block (without a read outside the block), a leaf named twice, a tagged first block, or a block of another tag without an index (a leaf an unfinished reindex left is allowed); index blocks older than `index_epoch`, or any without a rootblock extension, are not valid, what the handler leaves and takes as valid is accepted, and `NameHash` gives the handler's values; the summary counts directories of more blocks, those with an index, with an index error and those longer than the handler indexes, and prints its lines and the `VERBOSE` line of each |

Not covered by a live test: code that cannot run without AmigaOS or the m68k
assembler: the startup path (`startup.s`, `FailStartup`), `Quit`, the stack
release in `assroutines.asm`, and the large-file
(`EXTENDED_PACKETS_OS4`) packet paths. `largefile64.py` below covers the large-file
packets; the rest the black-box layer only exercises indirectly (every run mounts
the handler and shuts it down again); the failure branches there rest on code
review in the fix PR.

## black-box AmiFUSE suite — functional / regression / atomicity

Runs the real m68k driver against disk images through
[AmiFUSE](https://github.com/reinauer/AmiFUSE) (amitools/vamos emulation). It
checks that the driver mounts, reads, writes, formats, round-trips data
byte-exactly, and leaves a consistent volume after injected I/O errors, power
cuts and a killed emulator, on a small image and on a supermode image (>4 GB,
which takes the TD64/NSD path). It is a *no-regression* check, not a proof of
any individual fix (the `live/` tests are), with the one exception noted at T6.

```sh
cp /path/to/pfs.hdf tests/fixtures/small.hdf   # a 512-byte-block PFS3 image with a few MB free
uv run zsh tests/make-supermode.sh [--driver /path/to/pfs3aio]   # sparse supermode fixture
uv run zsh tests/run.sh [--driver /path/to/pfs3aio] [--quick] [--stock /path/to/other/driver]
```

Without `--driver` the scripts use `pfs3aio` in the repository root, the output of `make`.

Needs zsh, python3 with `amifuse` importable (`uv run`, see `tests/requirements.txt`), `cmp` and `awk`
(`rdbtool` and `amifuse` on PATH for `make-supermode.sh`). Images are copied
sparse-preserving (`cp -c` on macOS, `cp --reflink=auto --sparse=always`
elsewhere: GNU `cp -c` is not clonefile). `--quick` uses fewer fault/crash points
and skips T5.

What counts as a pass: a test only passes if the operation under test really
happened, and the verdict comes from the volume, not from "it mounted".
After a fault or crash the volume must remount (`verify` reports a responsive
filesystem) with the same directories and either exactly the original files and
byte total (rolled back) or exactly one more file whose bytes read back identical
to what was written (committed). Anything in between fails. The fault and crash
tests first do a fault-free control write on a fresh copy to learn how many
reads/writes it takes, place their faults relative to that, and FAIL if the fault
or power cut never fired (`FI-SUMMARY faults=`, `FI-CRASH` in fi.py's output). Each
image gets its own scratch directory and its own file names, so a failed step
cannot be satisfied by leftovers of another one.

- **T1** write an odd-sized and a multi-block file, read both back byte-exactly,
  and check the volume totals.
- **T2** format, then round-trip a file (on a copy; reformats the partition).
- **T3** read/write errors (cancel and retry, single and persistent) injected
  at different points of a write.
- **T4** power cut just before the Nth write of the write sequence (W writes;
  a full run samples about 40 points including the last three, `--quick` four),
  plus a cut point past the end that must commit. A committed cut must leave
  as many reserved blocks free as the control run.
- **T5** `kill -9` of the emulator once the driver has issued 25/50/75/100% of
  the control run's writes (counted through `FI_PROGRESS`, no sleep timing).
  The final commit is a burst of about ten writes that takes under a millisecond,
  so an external kill cannot land inside it: the 25-75% kills roll back and the
  100% kill finds it committed. Cuts inside the commit burst are T4's job.
- **T6** directories, hard links, rename/move and relabel. The `amifuse` command
  line can only read and write whole files, so `dirops.py` builds the same bridge
  `amifuse write` does and sends the AmigaDOS packets itself (create dir, delete,
  rename, `ACTION_MAKE_LINK`, `ACTION_RENAME_DISK`): nested directories, a move
  of a directory with its contents, refusals (existing name, non-empty
  directory, moving a directory into itself), a hard link to a file and to a
  directory that outlives its target, 150 entries in one directory with half of
  them deleted and 20 added, an emptied directory, and a relabel including
  invalid names. It then closes the volume, mounts it again and compares every path,
  every file's bytes and the volume name with its own model; `run.sh` also
  requires `verify` to count the same files, directories and bytes. Refusals
  must come with an error and leave the tree as it was. Unlike T1-T5 this is
  also a proof for one fix: a driver that accepts `a:b` as a volume label ends
  up with that name on disk after the remount.

`fi.py` is the fault-injection / crash harness the suite drives; see its docstring
for the `FI_*` knobs (`FI_SKIP` and `FI_PROGRESS` are what let faults and kills
land mid-operation). It hooks the classic, 64-bit TD and NSD (`NSCMD_TD_*64`)
transfer commands; supermode images use the NSD ones.

## timer writeback regression

```sh
uv run tests/writeback.py --image /path/to/pfs.hdf --driver pfs3aio
```

This uses the real compiled m68k handler with AmiFUSE's deferred
`AmiFuseTimerDevice`, driven by a virtual clock. The run fails unless the handler's
timer requests were really replied at their deadline, so it cannot pass without
exercising the deadline.
It creates a small file, opens/reads/closes `foo.md` once per simulated second,
and snapshots the image after six seconds while the writer is still mounted.
Reopening that snapshot must recover the complete new file without relying on
an explicit flush or the writer's shutdown. The same test fails on the driver
without the independent writeback deadline. The image must contain the file read
each second: `foo.md` by default, use `--read-file NAME` for fixtures with a
different existing file (e.g. `--read-file A`). All image changes are confined to
temporary copies. The native `live/` test additionally exercises continuous
read/write traffic, failed commits, soft protection, inhibit and simultaneous
replies. Pass `--continuous-writes` to keep a larger file open and write chunks
across deadline expirations, or `--real-time` to use elapsed host time instead of
the virtual clock. `run-all.sh` does not run this test.

## large file packets

```sh
make largefile
uv run tests/largefile64.py [--driver pfs3aio-largefile] [--blocksize 4096] [--pds]
```

Formats a sparse 6 GiB image with 4096 byte blocks, switches the large file flag on with `ACTION_SET_LARGEFILE` and drives the 64-bit packets of AmigaOS 4 (`ACTION_CHANGE_FILE_SIZE64`, position, size and the three examine packets) with a file that is grown past 4 GiB: write, seek, read, rename, hard link, truncate and delete. After each step it checks the neighbouring directory entries and the free space.

`--blocksize 512` formats 512 byte blocks with a `LARGE_FILE_SIZE` 2 build. Needs a large file build (`LARGE_FILE_SIZE` 1 or 2), `amifuse` and `rdbtool` (`uv venv && uv pip install -r tests/requirements.txt`). It takes a few minutes with 4096 byte blocks. `.github/workflows/blackbox-test.yml` runs it as a job of its own, by hand and for changes to the handler sources, the makefile and the test.

## hard links

```sh
make
uv run tests/hardlink.py [--driver pfs3aio] [--pds]
```

Makes two hard links to a file and deletes the file. The first link has to become the file, with its size and content, and the second link has to follow it. A compiler that lets `CreateLink` skip the link field of the file fails this by leaving the link dangling. Needs `amifuse` and `rdbtool` like the test above and takes seconds. `.github/workflows/blackbox-test.yml` runs it as a job of its own.

## many hard links

```sh
make
uv run tests/manylinks.py [--driver pfs3aio] [--links 4100] [--blocksize 512] [--pds]
```

Links one file 4100 times; every link has to be made. The functions that follow the link list then work on the result, and a file written after the links and after each step has to succeed:

- **Rewrite:** the file gets a new size, which has to reach the first and the last link.
- **Move:** the file moves into a directory.
- **Delete the last link.**
- **Delete the original:** the first link has to become the file.
- **Remount:** the image is mounted again in a new process. The directory and a link have to read and a file has to be writable.

If a link or a step fails, the later steps still run and the first step after which the volume refuses writes (213 Disk not validated) is named. `.github/workflows/blackbox-test.yml` runs it as a job of its own.

## directory block chains

```sh
make
uv run tests/directorychains.py [--driver pfs3aio] [--files 1000] [--pds]
```

Directories of 1000 files on a partition with 10 buffers. `tests/pfs3img.py` reads the image between the steps.

- **Emptied blocks:** all but three files are deleted, oldest first, newest first and in random order, or moved to another directory. Behind the first block of the directory no directory block may be empty, the removed blocks have to be free and the reserved bitmap has to agree with the rootblock.
- **Listing held open:** files are deleted and created while a listing of their directory is half way through and goes on with another lock. The listing has to go on with the files that are left, each listed once.
- **Power cut:** copies of the image taken during the deletes without a flush have to hold a whole directory and mount.
- **Remount:** the image is mounted again in a new process. The files that are left have to be listed and a directory can be emptied and deleted.
- **Looping chain:** in a copy of the image the last anode of a directory is linked back to its first. A lookup and a create in that directory have to fail with 213 Disk not validated, a listing of it, also with another lock half way through, has to end with that error after every file, and the handler has to answer the next packet.

Takes about 30 seconds. `.github/workflows/blackbox-test.yml` runs it as a job of its own.

## deleted file in the deldir

```sh
make
uv run tests/deldirloss.py [--driver pfs3aio] [--pds]
```

- **Deleted file:** a file is deleted and .DELDIR listed before the next update. The file has to be listed, read back with its content and stay listed after a flush.
- **File with a hard link:** deleting the file leaves it as the link and out of the deldir, deleting the link puts it there.
- **Volume filled:** the blocks are reused and the deldir entries have to go.

Takes seconds. `.github/workflows/blackbox-test.yml` runs it as a job of its own.

## error codes and names of the AmigaDOS packets

```sh
make
uv run tests/dosrules.py [--driver pfs3aio]
```

Each packet gets the whole path in one name, so the handler walks every part itself.

- **File in a path:** CreateDir, Lock, Open, DeleteFile and Rename through a file fail with 212 Object wrong type, through a missing directory with 205 Object not found.
- **Long names:** a name longer than the volume keeps, 31 characters and 106 after `ACTION_SET_FNSIZE` 107, fails with 210 Invalid component name in CreateDir, Open, Rename and MakeLink. Lock, DeleteFile, the source of Rename and a directory in a path fail with 205 Object not found, so an assign goes on to its next directory, and never reach the entry of the first characters. The entries at the longest name keep their names and content after a remount.
- **End of a node:** of two `MODE_OLDFILE` handles on one file, one at the end of the file on a block boundary has to read what the other appended there, also in a new anode apart from the old ones.
- **Hard link size:** one `MODE_OLDFILE` handle grows a file with a hard link and closes, another cuts it back and closes. The link has to take the size the last close leaves, also after a remount, and the size 0 of an open that empties the file.
- **Links:** protection, date and owner set through a hard link or its file or directory show in both, a new link and a write to the file as well, and a comment stays with its name. Through a soft link they fail with 233 Is soft link and change nothing.
- **Shared update:** two `MODE_READWRITE` opens of one file both succeed and read it, `MODE_NEWFILE` beside either fails with 202 Object in use. Two such handles then write, seek, read and cut the file in turn, and the content has to match a model after every step, after the close and after a remount.
- **Record locks:** a lock keeps other handles of the file out of an overlapping range unless both are shared, one handle can nest its own. An immediate mode fails with 241 Lock collision, a waiting one with 242 Lock timeout, an unlock of a range that is not locked with 240 Record not locked. A waiting lock is answered after the unlock or the close that frees its range, the handler answers other packets meanwhile. The timeout and an unlock work on an inhibited volume, and `ACTION_DIE` answers what still waits. A handler built with `make RECORDLOCKING=0` has to answer 236 Not implemented.

Takes seconds. `.github/workflows/blackbox-test.yml` runs it as a job of its own.

## format with a reserved area of a chosen size

```sh
make
uv run tests/pfsformat.py [--driver pfs3aio]
```

`ACTION_PFS_FORMAT` is sent as `pfsformat` sends it, between `ACTION_INHIBIT` on and off, on volumes with 512 and 4096 byte blocks.

- **Size:** without a size the reserved area has the default size. A size in KiB gives that many reserved blocks (1 KiB with 512 byte blocks, 4 KiB with 4096 byte blocks), rounded up to 32, also below the default, and a size below the minimum gives the minimum (the bitmap twice, the blocks of the format and `RESERVED_BUFFER`). The new volume mounts and takes a file. The one with the minimum takes a file over its whole data area, deletes it without the deldir in one commit that changes every bitmap block, and takes a file again.
- **Too large:** a reserved area larger than the partition is refused with 221 Disk full, one larger than a volume holds with 115 Bad number, and the volume before it stays with its file.
- **Mounted:** a volume that is not inhibited answers 209 Packet not known and stays as it is.

`.github/workflows/blackbox-test.yml` runs it as a job of its own.

## Direct SCSI

```sh
make
uv run tests/hardlink.py --pds
```

`largefile64.py`, `hardlink.py`, `manylinks.py`, `directorychains.py` and `deldirloss.py` take `--pds`: the partition gets the dostype `PDS\3` and the handler reads and writes it with `HD_SCSICMD` (Direct SCSI). `PDS\3` falls back to the trackdisk commands when Direct SCSI fails, so the device of the test answers every other block transfer with `IOERR_NOCMD` and the test fails instead. `.github/workflows/blackbox-test.yml` runs `largefile64.py`, `hardlink.py`, `directorychains.py` and `deldirloss.py` with `--pds` as jobs of their own.

## pfsdoctor on damaged volumes

```sh
make all-variants pfsdoctor tools
podman run --rm -v "$PWD:/src" -w /src docker.io/pulchart/amiga-winuae-aros:latest \
    python3 tests/pfsdoctor_damage.py --handler pfs3aio --doctor pfsdoctor/pfsdoctor \
    --setindexing tools/setindexing [--scenario NAME]
podman run --rm -v "$PWD:/src" -w /src docker.io/pulchart/amiga-winuae-aros:latest \
    python3 tests/pfsdoctor_damage.py --handler pfs3aio-largefile --doctor pfsdoctor/pfsdoctor \
    --largefile tools/setlargefile --setindexing tools/setindexing
```

### Environment

An amiga-winuae OS image boots in WinUAE the system in `AMIGA_SYSTEM` with the ROM in `AMIGA_KICKSTART` and `AMIGA_KICKSTART_EXT`. The handler is in the RDB of the test disk. With `--largefile` the partition has 4096 byte blocks, so the volume is PFS\2 in supermode, and `setlargefile` turns on its large file mode. With `--setindexing` the index scenarios switch indexing on in their copy of the volume before the damage, and without it they are left out.

The AROS runs depend on the ata.device fix in [AROS#2350](https://github.com/aros-development-team/AROS/pull/2350), which `amiga-winuae-aros` has.

### Run

1. The first boot formats the volume, copies `C:` and a directory of long names to it, deletes a file into the deldir and checks it with pfsdoctor.
2. Each scenario damages a copy of that volume on the host.
3. One boot per scenario runs pfsdoctor `CHECK`, `REPAIR` and `CHECK` again and lists the files.

A scenario passes when:

- the first `CHECK` reports the damage and `REPAIR` its fix,
- the second `CHECK` finds nothing,
- no run of pfsdoctor reports a `DOCTOR ERROR`,
- no file is gone but those of a damaged dirblock or entry,
- the deldir slots and the roving pointer of the rootblock extension match the deldir size.

### Scenarios

| scenario | damage | also checked |
|---|---|---|
| `clean` | none | neither `CHECK` nor `REPAIR` reports anything |
| `powercut` | the emulator killed after a copy and its update | nothing needs repair |
| `reserved-leak`, `reserved-unallocated` | a free reserved block marked used, a dirblock marked free | |
| `data-leak`, `data-unallocated` | a free data block marked used, a block of a file marked free | |
| `bootblock-id`, `volume-name` | disk type of the bootblock cleared, volume name emptied | |
| `extension-id` | id of the rootblock extension cleared | `REPAIR` takes the backup copy with the newest deldir blocks, on a supermode volume also with the newest superblocks; deldir as on the undamaged volume |
| `extension-id-uncommitted` | as `extension-id`, and a free reserved block holds a superblock newer than the rootblock with an empty index, as left by an update that never committed; large file only | superindex as on the undamaged volume |
| `extension-id-lost-rext` | as `extension-id`, and the newest backup is the extension of an update that never committed, in a free block with the datestamp of the rootblock and an empty deldir block in another | deldir as on the undamaged volume |
| `extension-id-lost-update` | as `extension-id-uncommitted`, but the superblock has the datestamp of the rootblock, as when the first commit after a remount reuses the datestamp of the lost update; large file only | superindex as on the undamaged volume |
| `deldir-block` | id of the first deldir block cleared | |
| `deldir-size` | deldir size in the rootblock extension too large, roving pointer behind the real deldir blocks | deldir size as on the undamaged volume |
| `deldir-roving` | roving pointer behind the deldir blocks, size intact | |
| `dir-loop` | last anode of a directory linked back to its first | |
| `index-leaf` | indexing switched on, then the tag of a leaf of the index of a directory cleared, so the index no longer agrees with its blocks; with `--setindexing` only | `REPAIR` drops the index, no file is lost |
| `index-chain-cut` | indexing switched on, then the next anode of the first leaf of a directory cleared, so its index names leaves outside its chain; with `--setindexing` only | `REPAIR` puts the leaves back at the end of the chain, no file is lost |
| `index-chain-loop` | the same with the next anode of the second leaf leading back to the first | the same |
| `dirblock-id`, `dirblock-head` | id of the second or the first dirblock of a directory cleared | only the files of that block are gone |
| `filesize-high`, `deldir-filesize-high` | bits 32 to 47 of a file size, in its directory entry or its deldir entry, no longer match its blocks; large file only | only that file is gone |

These scenarios test something else than a repair:

| Scenario | What it does | Passes when |
|---|---|---|
| `question-no-input` | `REPAIR` of a volume without a rootblock asks, with input from `NIL:` | it ends as a cancel and the rootblock is not written |
| `question-ctrl-c` | the same question in a shell window, Ctrl-C pressed there | the same |
| `index-off-low` | `setindexing OFF` with half as many free reserved blocks as the directory has blocks; normal volume only | no index and no file lost, and a new file can be written |
| `index-disk-full` | new directories in an indexed directory until the disk is full, then deletes; normal volume only | disk full is reported, the deletes work and a new file can be written |

A damaged rootblock extension makes the handler show requesters at mount. The runner answers them with left Amiga V through `xdotool` when the output stops.

### Output and options

- `build/tests/pfsdoctor/<system>-<normal or largefile>` holds the files of a run, `out/` of each scenario its AmigaDOS output, and `screen.png` when its boot did not finish.
- `--jobs` sets how many scenarios run side by side, default the physical cores, since an emulator keeps more than one hardware thread busy. Each has its own copy of the system directory and its own X display.
- `--reuse` keeps the volume of an earlier run made with the same handler.
- The `damage` job of `.github/workflows/ci-build.yml` runs both variants with the handlers, pfsdoctor and tools it built.

## indexed directories

```sh
make all-variants
uv run tests/indexing.py [--driver pfs3aio-largefile] [--other pfs3aio] [--blocksize 512|4096] [--files 600] [--big N]
```

The image is formatted as PFS\1 (PFS\2 with `--blocksize 4096`) and `ACTION_SET_INDEXING` switches it to PFS\3. After each step every name is found as written, in upper and in lower case, names that are not there are not found, and the listing holds exactly the expected names. `tests/pfs3img.py` checks the image. Once a directory has an index, every block of it except the first, the index and the root blocks is a leaf of the index, whose names are sorted by hash within the range of its item.

- Files with mixed case and international names are created, deleted, renamed (also to another case only), given comments and moved to another directory.
- Files are deleted while a listing of their directory is half way through, and created while another one is, so that leaves split behind it; every old file is listed once.
- Every file gets a long comment as soon as a listing shows it, in a directory with an index, without one, and on a volume without indexing. Two listings at different positions show every file once. In a directory half way through a reindex the files not listed yet get the comments, and each is listed.
- A directory gets its index once its first block is full and has none again once it is emptied.
- A directory with `--big` files (8000, or 60000 with 4096 byte blocks, whose index blocks take 509 items instead of 125) outgrows one index block, so the index is split under a root block. A third of the files is deleted and as many are created again, then four fifths of them are deleted, which merges leaves under a third full into the next ones and has to leave less than half of the blocks, and the emptied directory frees its index and root blocks.
- With few free reserved blocks an index is dropped and split, files are renamed between two directories, and a large directory and a file with many hard links are moved to another parent, by a rename and by the delete of the original of a hard link. The volume reports disk full, but is never write protected.
- Damaged copies of the image:
  - When the first block has no index pointer and the index and root blocks are still in the chain, the next add frees them.
  - When in addition a directory block with entries has the tag of an index block, the next add keeps its entries.
  - When the first block names itself as its index, lookups scan the chain, and the next add drops the index and frees its index and root blocks.
- Copies of the image taken without a flush and the image itself mount again in new processes and find every name they list.
- The PFS\3 volume has no large files until `ACTION_SET_LARGEFILE` switches them on, and it then mounts again with both options. `--other`, a build without large files, does not mount it then and leaves it unchanged.
- A PFS\1 (PFS\2) image formatted by `--other` is used without tags or an index, then `ACTION_SET_INDEXING` switches it to PFS\3. One first block has an index pointer that names its own second block. Old and new names are found before and after a new mount, the new directory gets an index, and `--other` adds and renames files in it.
- The old directory of that image, which got no index at the switch on, is reindexed with `ACTION_SET_INDEXING` 4 step by step. A listing past its first block holds the reindex off, also after lookups in another directory that can flush its block from the cache, a lock on a moved file still names it, files are created and deleted between the steps, and in the end the directory has an index and every name is found. A copy taken half way has no index pointer, finds every name and is reindexed anew.
- Switched off after the index of one new directory was dropped, the image is PFS\1 (PFS\2) again, and the other new directory keeps its index blocks. `--other` renames a quarter of its files in place, and once indexing is on again every name is found, as the old index is not used.
- The same works with no update in between. A new directory gets an index, indexing goes off, every file of it is renamed in place, indexing goes on, and every name is found.

`.github/workflows/blackbox-test.yml` runs both as jobs of their own.

## everything

```sh
zsh tests/run-all.sh [--driver /path/to/pfs3aio] [--quick] [--strict]
```

Runs the `live/` tests, then, if `amifuse` and a built driver are available, builds
the supermode fixture (when missing) and runs the black-box suite. The last line
says whether the black-box layer ran or was SKIPPED; with `--strict` a skipped
black-box layer is a failure, so a green result cannot mean "only the live
tests ran".

## long fill/delete/rewrite stress test

`stress.sh` creates a disposable 256 MiB HDF, formats it, fills it until even a
one-byte file fails with ENOSPC, then runs eight deterministic churn passes.
Each pass deletes interleaved files, partially rewrites some survivors, fully
rewrites others, fills the freed space again, remounts the volume and checks
every byte of every remaining file against an independent content oracle.

```sh
zsh tests/stress.sh --driver /path/to/pfs3aio
```

The final HDF is retained at `build/tests/stress.hdf`.  The test can run an
external emulator wrapper that checks it with the AmigaOS `pfsdoctor` binary;
the wrapper must return zero only for a clean check.  `{image}` and `{driver}`
are replaced in the command.  Because `pfsdoctor` needs an Amiga device node,
it cannot be executed directly against a host HDF.

```sh
zsh tests/stress.sh --require-pfsdoctor \
  --pfsdoctor-command '/path/to/run-pfsdoctor-check {image}'
```

Useful shorter-run controls include `--size 64Mi`, `--passes 2`,
`--target-files 32` and `--seed 0x1234`.  `--image` selects an existing RDB
base image, but it is always cloned to `--out` and only the clone is formatted
and modified.

## Generated files

`make` puts the objects in `build/normal` (or `build/largefile`) and the driver
in the repository root. These scripts keep their own files, the live-test
binaries (`build/tests/live`) and the black-box scratch space, in `build/tests`.
Choose another location with `TEST_BUILD_DIR`:

```sh
TEST_BUILD_DIR=/tmp/pfs3-tests zsh tests/run-all.sh
```

A non-empty `TEST_BUILD_DIR` that these scripts did not create (no `.build-dir`
marker) is refused instead of being written into. The disk-image fixtures stay in
`tests/fixtures`, because they are slow to recreate. `make clean` does not remove
`build/tests` or the fixtures; delete them by hand.
