# pfsdoctor

pfsdoctor checks and repairs PFS3 volumes (`PFS\1`, `PFS\2`, `PFS\3`). It works on the partition of a device, not on a mounted volume. The volume cannot be used while pfsdoctor runs and comes back when it ends.

## Usage

```
pfsdoctor DEVICE/A,INFO/S,CHECK/S,REPAIR/S,SEARCH/S,UNFORMAT/S,VERBOSE/S,NONINTERACTIVE/S,LOGFILE/K,DIRECTSCSI/S
```

`DEVICE` is the device name, with or without the colon, for example `DH0:`. Exactly one of `INFO`, `CHECK`, `REPAIR`, `SEARCH` and `UNFORMAT` is required.

Example: `pfsdoctor DH0: CHECK`

Run `CHECK` first and `REPAIR` only after a backup of what can still be read.

## Commands

| command | what it does | writes |
|:---:|:---:|:---:|
| `INFO` | shows the rootblock and its extension with the options, the reserved area, the free blocks and the PFS version that formatted the disk | no |
| `CHECK` | checks the volume once and reports each error | no |
| `REPAIR` | checks the volume and fixes what it finds, in passes until a pass finds nothing | yes |
| `SEARCH` | does the same as `CHECK` | no |
| `UNFORMAT` | undoes a quick format and repairs the volume. Files written after the format are lost: copy them to another disk first. Old files whose place they took have wrong contents. Back up the data and format the partition afterwards. | yes |

`CTRL-C` stops `CHECK` and the volume comes back. A `REPAIR` that has begun to fix something is finished first.

## What REPAIR brings back

PFS3 leaves older copies of its blocks on the disk. When a block with the entries of a drawer is lost, `REPAIR` takes the newest copies that fit. What was deleted before the damage normally stays deleted.

A file or drawer whose name is nowhere on the disk any more is in the drawer `Recovered` in the root of the volume, as `File 1234` or `Drawer 1234`. When only a part of a name is lost, it can end with `_`. Without room for `Recovered` pfsdoctor says so and keeps these files on the disk: remove a drawer, then run `REPAIR` again.

## Memory

`CHECK` and `REPAIR` need one bit of memory for each block of the volume, in one piece, and up to 1 MB more. With blocks of 512 bytes that is about 25 MB for 100 GB, with blocks of 4096 bytes about 3 MB. When there is not enough, pfsdoctor stops with "out of memory" and return code 20.

## Options

| option | effect |
|:---:|:---:|
| `VERBOSE` | more messages |
| `NONINTERACTIVE` | answers every question with its first choice (ok, continue), which suits scripts |
| `LOGFILE` | creates the file, but this version writes nothing to it, so redirect the output instead (`pfsdoctor DH0: CHECK >RAM:check.log`) |
| `DIRECTSCSI` | tries direct SCSI access first and falls back to detecting the access mode (trackdisk, TD64, NSD, direct SCSI) |

## Questions

Without `NONINTERACTIVE`, pfsdoctor asks before it changes the volume in a way that cannot be undone. When the rootblock is not found, it offers to search for a misplaced rootblock and then to build a new one, which destroys a partition that is not PFS. When it finds a misplaced partition, it offers to write a mountlist for it. Answer `1` for the first choice and `0` to cancel. `CHECK` asks the same, but writes nothing to the volume.

When the partition has another size in the RDB than the volume was formatted with, pfsdoctor works on the volume as it was formatted and offers a mountlist for it too. With `NONINTERACTIVE` it writes no mountlist.

`REPAIR` and `UNFORMAT` leave a partition alone that another filesystem has now. When its bootblock and the RDB both name that filesystem, they say "Bootblock has wrong ID" and write nothing. To get the old PFS3 volume back, give the partition its PFS3 DosType again first.

## Return code

pfsdoctor returns 0 when no error is left, 5 when it found errors that are not repaired, and 20 when it could not run. The last line says the same in words.
