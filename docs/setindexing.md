# setindexing

```
setindexing VOLUME/A,ON/S,OFF/S,REINDEX/S
```

`ON` switches on indexed directories. The volume becomes `PFS\3`, and finding a name in a large directory reads a few blocks instead of the whole directory. Then every directory of more than one block gets its index. A directory that a program is listing at that time, or one too large for an index, is reported and keeps being read in full, and `REINDEX` indexes a listed one later. Older handlers and boot ROMs do not mount a `PFS\3` volume. `OFF` removes the index of every directory and makes the volume `PFS\1` or `PFS\2` again. `REINDEX` alone indexes the directories that have no index. The handler also reindexes a directory that lost its index on its own once the volume is idle; `REINDEX` does it at once, also for a directory too large for the handler to try. Without `ON`, `OFF` or `REINDEX` it shows whether indexed directories are on.

Ctrl-C stops `ON`, `REINDEX` and `OFF` between two directories. The volume stays usable with indexed directories on, and the command it prints goes on: `REINDEX` after `ON` or `REINDEX`, `OFF` after `OFF`. After a reset the volume is usable as well, and the printed command goes on.

Example: `setindexing DH0: ON`
