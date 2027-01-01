# rdbrescue

rdbrescue is a Windows program. It shows and repairs the Rigid Disk Block (RDB) of an Amiga disk in the PC, a whole one or the Amiga partitions (MBR type 0x76) of a card. The RDB holds the partition list and the filesystem handlers the Amiga loads at boot. Each repair writes one block and reads it back. A disk without an Amiga RDB is never written.

1. Put the card into the PC. If Windows offers to format or initialize a disk, cancel.
2. Start a Command Prompt as administrator and go to the folder of `rdbrescue.exe` with `cd`.
3. `rdbrescue` lists the disks with an Amiga RDB: the partitions and the filesystems in each RDB.
4. `rdbrescue restore 2`, where 2 is the disk number from the list, makes the earlier filesystem active on each Amiga partition of the card.
5. After `done`, eject the card in Windows and start the Amiga.

The list, for example:

```
Disk 2 (31.9 GB)
  Amiga partition from sector 2048, RDB in block 0
    DH0    bootable, mounted at boot
    PFS\3   20.0    block 124   loads, active
    PFS\3   19.2    block 2     loads
    Back to 19.2: rdbrescue restore 2
```

```
rdbrescue                      the disks with an Amiga RDB
rdbrescue list DISK
rdbrescue restore DISK [N.M]   back to the filesystem before, or to N.M
rdbrescue nomount DISK NAME    partition NAME (as DH1) not mounted at boot
rdbrescue mount DISK NAME      partition NAME mounted at boot again
rdbrescue undo DISK            puts back what the last repair wrote
```

`DISK` is a disk number from the list or an image file (`.img`, `.hdf`); an image file needs no administrator.

The list shows each filesystem as `loads` (whole, in the form every RDB loader reads), `other form` (whole, but not a single code hunk, which `restore` does not take) or `DAMAGED` (the Amiga hangs at boot while it is active). A tool that adds a handler above the used part of the RDB, as pfsupdate does, leaves the earlier one there, so `restore` goes back, and `restore DISK 20.0` forward again. `nomount` on the partition the Amiga boots from (`bootable`) leaves the card unbootable until `mount`.

Before each write rdbrescue saves the block in `rdbrescue.undo` next to `rdbrescue.exe`. `undo` puts back what the last `restore`, `nomount` or `mount` wrote, also after a power cut during the write, but leaves a block that another program changed since.
