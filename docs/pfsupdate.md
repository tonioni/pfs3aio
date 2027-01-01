# pfsupdate

pfsupdate puts a new version of PFS3 on a drive that already uses PFS3. It writes the handler into the Rigid Disk Block (RDB), from where the Amiga loads its filesystems at boot. Your files stay as they are.

## Usage

```
pfsupdate FILE/A,DRIVES/A/M,FORCE/S,CHECK/S
```

`FILE` is the new handler, `DRIVES` are your PFS3 partitions. In a Shell, in the drawer of the unpacked archive:

| command | what it does |
|:---:|:---:|
| `pfsupdate pfs3aio DH0: DH1:` | writes the new version. Reboot to use it. |
| `pfsupdate pfs3aio DH0: DH1: CHECK` | writes nothing, only tells whether the new version is already there or can be written |
| `pfsupdate L:pfs3aio19 DH0: DH1: FORCE` | goes back to an older version, here 19.2 |

The earlier handler stays in the RDB unused. If the Amiga does not boot afterwards, a tool that edits the RDB, as HDToolBox started from another disk, has to make it active again. Try a new handler on a drive that you do not boot from first.

A drive without PFS3 is not changed.

## What replaces what

- A newer version replaces an older one, and the same version with other contents, such as a beta. A drive that already has this version or a newer one stays as it is.
- `pfs3aio-largefile` is replaced only by `pfs3aio-largefile`, because volumes switched with setlargefile do not mount with `pfs3aio`. pfsupdate knows it by its version string: a `pfs3aio-largefile` built before that string was added is taken for `pfs3aio`.
- `pfs3aio-custom` is replaced only by `pfs3aio-custom`, because a controller that needs it does not boot with `pfs3aio`.
- `FORCE` replaces any of them, also with an older version.

## Back to 19.2

`L:pfs3aio19` stands for your copy of the 19.2 handler, the file `pfs3aio` from the archive of release 3.1. Run `setindexing DH0: OFF` first on a partition with an index, because 19.2 cannot read it. Nor can it read a partition with blocks larger than 512 bytes. Do not format such a partition: its files are there again with the new handler. 19.2 can mount a partition switched with setlargefile, but shows wrong sizes and cuts files when it copies them: do not use it there.

pfs3aio 20.0 of 2023 cannot be put back with pfsupdate: its file has another form.

## Answers

| message | meaning |
|:---:|:---:|
| written to the RDB, active after a reboot | Done. Reboot to use the handler. |
| the RDB already has filesystem N.M or newer | Nothing is written. `FORCE` writes an older one. |
| the RDB has another filesystem, N.M can replace it | Only with `CHECK`. Run pfsupdate without `CHECK` to update. |
| the RDB has pfs3aio-largefile, FORCE replaces it | `FILE` is not `pfs3aio-largefile`. Nothing is written. |
| the RDB has pfs3aio-custom, FORCE replaces it | `FILE` is not a `-custom` version. Nothing is written. |
| not a PFS3 handler with a version string | `FILE` is not whole or not a single code hunk, the form the RDB loaders read (pfs3aio 20.0 of 2023 is not). Nothing is written. |
| not enough free blocks in the RDB | Each run takes new blocks and the earlier handlers stay. Nothing is written. |
| the RDB is not consistent, two filesystems for this partition in the RDB | Another program changed the RDB, or it is damaged. Nothing is written. |
| no RDB with 512 byte blocks and without bad blocks, no PFS3 filesystem for this partition in the RDB, not a partition of a disk, cannot open its device, no buffer memory within its Mask | The drive is not one that pfsupdate changes. Nothing is written. Is the partition mounted from `DEVS:DOSDrivers`? Copy pfs3aio over the file that its `FileSystem` line names. |
| read or write error | Run pfsupdate again before a reboot. |

The return code is 0 when every drive has the handler, 5 when a drive is left out or, with `CHECK`, when `FILE` can replace its handler, 10 when `FILE` cannot be read or is not a PFS3 handler, and 20 after a read or write error.

## How it writes

The handler goes into free blocks of the RDB, with a stack of 8192 bytes, and each block is read back. Only then one write switches to it, so a power cut leaves the old or the new handler whole. The old one stays in the RDB unused. Only partitions with a DosType starting with PFS or PDS, a PFS3 handler for them in the RDB, 512 byte blocks and no bad block list are changed.
