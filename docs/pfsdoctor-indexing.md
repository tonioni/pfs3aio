# pfsdoctor and indexed directories (PFS\3)

`setindexing` switches a `PFS\1` or `PFS\2` volume to `PFS\3` (disktype `0x50465303`, rootblock option `MODE_INDEXING`) and back. `docs/indexing.md` describes the index, the leaves and the states of a directory. pfsdoctor checks that structure and checks everything else on `PFS\3` as on `PFS\2`.

## Rootblock

| rootblock | result |
|---|---|
| `PFS\3` with `MODE_INDEXING` | accepted, directories are checked as below |
| `PFS\3` without `MODE_INDEXING`, or `MODE_INDEXING` outside `PFS\3` | options error |

A full scan builds a `PFS\1` or `PFS\2` rootblock. The handler then uses the volume without the index and scans every directory.

`index_epoch` of the rootblock extension is the rootblock datestamp at the last switch on. An index or root block with an older datestamp is not valid: the handler does not use it and indexes the directory anew, so `CHECK` counts the directory as one without an index, and `REPAIR` drops the old one. The same holds for an index block that got entries, or was freed, while indexing was off. A repair that builds a new rootblock extension or takes an older copy of it on a `PFS\3` volume sets it to the rootblock datestamp + 1, so no index written before is valid then, as the handler does when it makes a new one. Without a rootblock extension no index is valid.

## Hash

The doctor computes the hash of a name exactly as `NameHash` in `directory.c` does, since a different hash would report every leaf as out of order. `tests/live/pfsdoctor_indexing_live.c` checks it against the fixed values that `tests/live/indexing_hash_live.c` checks the handler's against.

## Check

The standard scan checks each directory after its entries (`RepairDir`), then calls `CheckIndex` for it.

| check | condition |
|---|---|
| first block | tag 0 |
| root block | anode leads to a block of this directory with tag `IXT_ROOT`, an empty entry list, at least one item, at most the maximum, keys rising from the second item on (the first key is not used), datestamp at least `index_epoch` |
| index block | the same with tag `IXT_INDEX`; under a root block with more than one item it has items, and except under the first root item its first key is not below its root item and its second key is above it |
| leaf | each item leads to a block of this directory with tag `IXT_LEAF`, named by one item only; its names are sorted by hash and inside the range of the item |
| chain | every block behind the first is the index or root block, an index block of the root, a leaf of the index, or an empty block with tag 0 that the handler could not free yet, and every block the index names is in the chain |
| no index | every block behind the first has tag 0, or is a leaf or an index or root block that an unfinished reindex or a stopped drop left |

## Repair

Before it checks the blocks of a directory, repair looks for blocks the index names that the chain does not reach, as after a cut chain, and links them behind the first block (`RelinkIndex`). They keep their files. Then it checks the index as above.

Repair of an index that is not valid drops it: the first block names none, and every block of the chain gets tag 0. The handler then scans the directory and reindexes it on its own once the volume is idle; `setindexing VOLUME: REINDEX` makes the index at once. Emptied index and root blocks stay in the chain as empty directory blocks, and the handler frees them at an update.

## Messages

| mode | message |
|---|---|
| check | `Directory index does not agree with the directory blocks` |
| repair | `Directory index dropped, the directory is scanned` |
| repair | `Directory blocks of the index put back into the chain` |
| rootblock | `Indexed directories (MODE_INDEXING) and disk type PFS\3 do not match` |

## Summary

After the directory check pfsdoctor prints a line for a `PFS\3` volume:

```
Directories: 153, 3 of more blocks, all 3 indexed
```

Only directories of more than one block get an index. When every directory fits in one block, the line says that none needs one. Lines for directories still without an index, which the handler indexes after a lookup in them, for those longer than the handler indexes and for those with an index error follow when their count is not zero. `VERBOSE` prints each directory of more blocks with its path, its blocks and its state: `indexed`, `no index yet`, `too large for an index` or `index error`.

## Tests

`tests/live/pfsdoctor_indexing_live.c` lifts the real `NameHash`, `LoadDirNode`, `CheckIndex`, `CountIndex` and `ShowIndexStats` from `pfsdoctor/standardscan.c` and covers a consistent directory with one index block and under a root block, a leaf out of hash order, a name outside the range of its item, items out of key order, a first key above the second (accepted, the first key is not used), an index block below its root item, an index block whose second key is not above its root item, a block that is no leaf, a leaf named twice, a first block with a tag, a directory without an index with blocks of tag 0, with a leaf a reindex left, an index block a stopped drop left and a block of another tag, what the handler leaves and takes as valid (accepted: an empty block with tag 0 in the chain of an index, an empty leaf, an index block without items), index blocks before and at `index_epoch` and without a rootblock extension, the counts and lines of the summary, and the hash against fixed values.
