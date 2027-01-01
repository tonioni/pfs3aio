# setindexing

setindexing gives the drawers of a PFS3 volume an index. PFS3 then finds a name by reading a few blocks instead of the whole drawer.

## Do you need it?

It helps in drawers with thousands of files. Finding, making and renaming files there gains the most. Drawers with few files gain nothing, and copying or deleting a large tree of drawers can take up to a third longer. `pfsformat` switches the index on for a new volume unless `NOINDEXING` is given. Leave these partitions without an index:

- The one the Amiga boots from. Older versions of PFS3, also those in a ROM, do not mount a volume with an index. Should you have to go back to one, the Amiga would not boot.
- One that you also use with an older version, for example a card for two Amigas.

Never use an older `pfsdoctor` on a partition with an index. It does not know it, and its `REPAIR` can destroy the volume.

## Usage

```
setindexing VOLUME/A,ON/S,OFF/S,REINDEX/S
```

Example: `setindexing DH1: ON`

| option | what it does |
|---|---|
| no option | shows whether indexed directories are on |
| `ON` | switches them on and makes the index of every drawer larger than one block |
| `OFF` | removes every index, so that older versions can read the volume again |
| `REINDEX` | makes the index of each drawer that has none |

A drawer that a program is listing at that moment is reported and gets its index later with `REINDEX`. One that is too large for an index is reported too, and works as without one. When a drawer loses its index, PFS3 makes a new one on its own once the volume is idle. For a very large drawer only `REINDEX` does.

`Ctrl-C` stops setindexing between two drawers. The volume stays usable, also after a reset, and setindexing prints the command that goes on.

## The type of the volume

With `ON` the type inside the volume becomes `PFS\3`, with `OFF` it is `PFS\1` or `PFS\2` again. The DosType in HDToolBox stays as it is.
