# Indexed directories (PFS\3)

## Overview

A PFS3 directory is a chain of directory blocks, and a lookup reads the chain until it finds the name, the whole chain for a name that is not there. Creating, renaming and deleting look the name up first, so every one of them costs a walk of the chain.

With indexing, a directory is a B+tree on the hash of the names. A lookup reads the first block, the index and the one leaf that holds the hash of the name (see Algorithm).

In a directory of 12000 files with 512 byte blocks, opening a file reads 5 sectors instead of 905, and looking up a name that is not there 6 instead of 948. Listing it reads 1624 instead of 942, as the chain has more blocks and its walk reads more anode blocks (see Measurements).

In the diagrams of blocks, solid arrows are the chain and dotted arrows are `ownanode` and items; an arrow from "before" to "after" is the transition.

## Using it

Indexing is on for a volume that `pfsformat` made and off on every other volume until it is switched on, and it can be switched off again.

- `pfsformat` switches it on for the new volume unless `NOINDEXING` is given.
- `setindexing VOLUME: ON` switches a `PFS\1` or `PFS\2` volume to `PFS\3` and reindexes every directory without a usable index. A new directory gets its index once its first block is full.
- `setindexing VOLUME: OFF` drops every index and switches the volume back to `PFS\1` or `PFS\2`.
- `setindexing VOLUME: REINDEX` reindexes the directories that have no index yet.
- A directory that lost its index, by a drop (4), a pfsdoctor repair or a stopped `ON`, is reindexed by the handler itself once the volume is idle (6).
- Ctrl-C stops any of them between directories, and the command it prints goes on.

A handler without indexing does not mount a `PFS\3` volume, so it cannot leave an index out of date. A boot partition that is switched on needs a handler with indexing in its RDB. To move to a handler with another index format, switch off with the old handler and on with the new one.

## Algorithm

The index is a B+tree (see Sources) whose key is a 32 bit hash of the name. The first block of a directory is not in the tree: it keeps any entries and names the index. The index is one index block, or a root block over index blocks, and their items name the leaves, directory blocks whose entries are sorted by hash. An item takes the hashes from its key up to the key of the next item.

Every new leaf comes from a split of the leaf before it in hash order and goes into the chain right behind that leaf, so the leaves are in the chain in hash order. A full leaf first moves its upper entries to the start of the next leaf, if that has the room, as a B*-tree does, which keeps the leaves fuller. Otherwise it moves its entries from about half its bytes on to a new leaf behind it, and the index gets an item for the new leaf. A delete that leaves a leaf under a third full moves its entries to the start of the next leaf, if that keeps a third of its room free, and the leaf goes. A full index block moves the upper half of its items to a new index block under the root block. A shift, split or merge moves entries only forward in the chain, and locks and listings that point to a moved entry follow it, so a listing that walks the chain returns every entry once.

A run of entries with one hash is never split, so outside the first block one leaf holds all entries of a hash. A full leaf of one run of one hash, for an entry whose hash is not above that run, or an index block that would need a full root block, drops the index (4).

## Terms

| term | meaning | code |
|---|---|---|
| anode | a PFS3 allocation node: `clustersize` blocks from `blocknr`, and `next`, the anode of the next run (0 at the end); a file or directory is named by the number of its first anode, so a block can move without changing what names it | `struct canode` |
| entry | a directory entry (file, directory, link) in a directory block | `struct direntry` |
| chain | the blocks of a directory, linked by their anodes | `NextBlock` |
| first block | the directory block that the anode of the directory points to; never freed, not in the tree | `head` |
| leaf | a directory block with tag `IXT_LEAF`, its entries sorted by hash | `IXT_LEAF` |
| meta block | an index block or the root block: the header of a directory block, tag `IXT_INDEX` or `IXT_ROOT`, no entries | `IX_ISMETA` |
| item | one record of an index or root block: the lowest hash its block takes and its anode | `struct ixitem` |
| h | the hash of the name of the entry that is looked up, added or deleted (see Hash) | `NameHash` |

## Design

- One commit changes the state of a directory. A reindex builds its index where `ownanode` does not name it and writes `ownanode` last, so a reset leaves the directory without an index, not half indexed.
- A shift or split moves entries only to the block right behind them in the chain, and moves every reference to a moved entry with it: locks, listings, and the old entry of a rename that is still being added (`ixtrack`).
- Changes of the index take effect on disk with the update that commits them. A split that fails for lack of a free reserved block or anode leaves a valid index: the root block is made before the new index block, and items and entries move only once the new block exists.
- An empty leaf leaves the tree when the delete that empties it frees it. A leaf that a lock or listing still points into stays in the tree, empty, and takes new entries; the update that frees other empty blocks keeps leaves.
- A change of the index format needs no new format of the volume: switch off with the handler that made the index, and on with the new one, which reindexes every directory. An index or root block written before the last switch on is not valid (see Volume).

## On-disk format

### Volume

Indexed directories have their own volume type, `PFS\3`, with the option `MODE_INDEXING`. Every build mounts it. The handler formats `PFS\1` or `PFS\2`, and a volume gets `PFS\3` from `setindexing` or from `pfsformat`, which switches it on after the format unless `NOINDEXING` is given. Older handlers do not mount it.

Large files are independent of it. `ACTION_SET_LARGEFILE` (`setlargefile`) switches them on as on `PFS\2`, and a build without large files does not mount a volume that has them.

`ACTION_SET_INDEXING` (`setindexing VOLUME: ON`) switches a mounted `PFS\1` or `PFS\2` volume to `PFS\3`. It commits the changes made so far, sets the volume type, `MODE_INDEXING` and `index_epoch`, and touches no directory. Directories of more than one block have no index, and a lookup reads their chain as before, until `setindexing` reindexes them (6).

`setindexing VOLUME: OFF` drops the index of every directory (`ACTION_SET_INDEXING` 2, one directory per packet), then switches the volume back (`ACTION_SET_INDEXING` 3) to `PFS\2` if it has large files, reserved blocks above 1 KiB or logical blocks larger than the blocks of the device, as Format chooses, and else to `PFS\1`. That is the type the volume had before it was switched on. One type, `PFS\3`, serves both, as the handler takes large files, the super index and the block sizes from the options and fields of the rootblock, not from its type.

Switching on sets `index_epoch` of the rootblock extension to the datestamp of the rootblock. Every commit advances that datestamp, and the switch commits the changes made before it, so every block written before the switch has an older datestamp. A block that is written again gets a new datestamp: moving a directory to another parent rewrites every block of its chain, so the handler first drops an index of that directory that is not usable, which would otherwise pass for a valid one (`SetDirParent`). An index or root block written with an older datestamp is not valid, so an index that OFF did not drop is not used after the next switch on. Without the rootblock extension no index is valid. When the extension cannot be read on a volume without a super index, the handler makes a new one at the mount with `index_epoch` past the datestamp of every block written so far, so no old index is used; the error soft-protects the volume, as every error does. A volume with a super index (`PFS\2` formats) does not mount without it, as the extension names the super index blocks. pfsdoctor repairs both, and the directories are reindexed (6).

### Hash

h of a name, uppercased as the handler compares names (`a`-`z`, `0xe0`-`0xf6`, `0xf8`-`0xfe`), 32 bits:

```
h = 0
for each byte c of the uppercased name: h = h * 33 + c
```

### Directory block

| offset | size | field |
|---|---|---|
| 0 | 2 | `id` `'DB'` |
| 2 | 2 | tag: 0, or on `PFS\3` `IXT_LEAF` (`0xfffd`), `IXT_ROOT` (`0xfffe`), `IXT_INDEX` (`0xffff`); `not_used` on `PFS\1`, `PFS\2` |
| 4 | 4 | `datestamp` |
| 8 | 4 | `ownanode`: first block, on `PFS\3`: 0 or the anode of the root or index block; other blocks: their own anode, set when this handler makes the block or walks the chain (`UpdateDBLK`), 0 in blocks older handlers wrote |
| 12 | 4 | `anodenr`: anode of the first block (the directory) |
| 16 | 4 | `parent` |
| 20 | | entries; none in meta blocks |

Outside the first block `ownanode` is a hint: the handler checks it against the anode before it uses it. Older handlers do not read the field.

### Index block and root block

| offset | field | |
|---|---|---|
| 0 | header | as a directory block, tag `IXT_INDEX` or `IXT_ROOT` |
| 20 | `zero` | empty entry list |
| 22 | `count` | items |
| 24 | `item[0]` | `key` (4 bytes), `anodenr` (4 bytes) |
| 32 | `item[1]` | |

Items from the second on are sorted by key. An item takes the hashes from its key up to the key of the next item. The key of the first item is not used: it takes every hash below the second key. The first item of an index block under a root block takes the hashes from the key of its root item. Index block items name leaves, root block items name index blocks.

`(blocksize - 24) / 8` items (`IxMax`): 125, 253, 509 with 1, 2, 4 KiB reserved blocks.

An item names a block by its anode, not by its block number: an update that moves the block keeps its anode, so the item stays valid.

## Tree

### Levels

| level | blocks | holds | names |
|---|---|---|---|
| first block | one, outside the tree | entries in the order they came, no hash order | the index block or the root block (`ownanode`) |
| root block | none or one | items | index blocks |
| index block | one, or one per root item | items | leaves |
| leaf | one per index item | entries sorted by hash | nothing |

A lookup goes down one path: first block, root block if there is one, one index block, one leaf. The tree has at most these levels, so a lookup reads at most four directory blocks, plus the anode blocks that lead to them. A root block takes at most `IxMax` index blocks of `IxMax` leaves each: 15625, 64009, 259081 leaves with 1, 2, 4 KiB reserved blocks.

```mermaid
flowchart TD
  F["first block<br/>entries, ownanode = R"] -. ownanode .-> R["R: root block<br/>0 I, k40 J"]
  R -. item .-> I["I: index block<br/>0 L1, k10 L2, k25 L3"]
  R -. item .-> J["J: index block<br/>k40 L4, k70 L5"]
  I -. item .-> L1["L1: hashes below k10"]
  I -. item .-> L2["L2: k10 to below k25"]
  I -. item .-> L3["L3: k25 to below k40"]
  J -. item .-> L4["L4: k40 to below k70"]
  J -. item .-> L5["L5: k70 and up"]
```

### Limits

The tree has a fixed maximum height. It grows up to a root block over index blocks and never past it, so a directory has a static limit. When an index block under a full root block is full, the index is dropped (4) and from then on every create scans the chain. The handler reindexes the directory on its own only when its chain is short enough for an index, which a directory that filled the tree by growing is not. An index split leaves both index blocks about half full, so the index goes long before the tree is full, with 512 byte blocks and random names at 8829 of 15625 leaves.

| blocks | entries per leaf | files at the limit |
|---|---|---|
| 512 bytes (1 KiB reserved blocks) | 21.9 on average, 29 in the fullest leaf | 193700 to 193750 with random names, 209050 to 209100 with numbered names |
| 4096 bytes (4 KiB reserved blocks) | 88 on average, 119 in the fullest leaf | about 13 million estimated with the index fill of the 512 byte run, but the reserved area runs out first, at about 680000 files on a 2 GB image |

Measured under AmiFUSE with empty files of 12 character names. Longer names and comments leave fewer entries in a leaf.

### Keys and ranges

An item takes the hashes from its key up to below the key of the next item; the last item takes every hash from its key up. The first item takes every hash below the second item's key, and its own key is not used, as the first child of a B+tree node has no key. The items from the second on are sorted by key. The first key can lie above the second: removing a first item keeps the old first key in its place (`IxRemoveItem`), and when the first root item goes, the next index block keeps its own first key while its first leaf takes lower hashes.

The item for h is the last item whose key is not above h, found by a binary search (`IxItem`). Under a root block the root item for h picks the index block, and that index block's item for h picks the leaf.

### Rules

For the leaves an index names, the handler keeps these, and pfsdoctor checks them (see `docs/pfsdoctor-indexing.md`):

- The entries of a leaf are sorted by hash, and every hash lies in the range of the leaf's item.
- Outside the first block, all entries of one hash are in one leaf. A shift or split moves whole runs of one hash.
- Each leaf is named by one item, and each index block under a root block by one root item.
- Meta blocks have no entries, leaves and the first block have no items.
- A shift, split or merge moves entries only to the block right behind them in the chain (see Chain order). A reindex step moves entries backward, into the first block and the leaves of the shadow index, so it refuses a directory that a listing has left the first block of (6).

Leaves are not kept at a minimum fill. A delete merges a leaf under a third full into the next leaf when that is the next block of the chain under the same index block and keeps a third of its room free; otherwise a leaf leaves the tree only when a delete empties it and nothing points into it (see Deleting an entry). A SPLIT directory stays SPLIT while any leaf is left, also with one root item.

An index block without items is a valid index in which every entry is in the first block: the shadow index before its first leaf, or a reindex that put every entry into the first block. A lookup that misses the first block finds the name absent, and the next add that overflows the first block makes the first leaf. A root block without items is no usable index.

Without an index, a block that a reset during a reindex left with tag `IXT_LEAF` takes entries like any block with tag 0, out of hash order. The next reindex gives it tag 0.

### Chain order

Every block of a directory is in its chain, the tree is laid over it by `ownanode` and the items. A new block goes into the chain right behind the block it comes from:

| new block | goes behind |
|---|---|
| first index block (1) | the first block |
| first leaf (1) | the index block |
| leaf of a split (2) | the leaf that is split |
| first leaf of an index block without items | the index block |
| root block (3), first index split | the index block that is split |
| index block of a split (3) | the index block that is split |
| block with tag 0, without an index | the first block |

So the meta blocks come right behind the first block and the leaves follow in hash order, each new leaf behind the one it was split from:

```mermaid
flowchart LR
  F["first block"] --> I["I"] --> J["J"] --> R["R"] --> L1["L1"] --> L2["L2"] --> L3["L3"] --> L4["L4"] --> L5["L5"]
```

This order is what lets a listing walk the chain while a shift or split moves entries. A listing in front of the moved entries meets them in the block they move to, which it has not reached yet. A listing at one of them moves with them. A listing already in the next leaf has returned them from the leaf before, and the entries land in front of its position (see References).

## States

The state is not stored: it follows from `ownanode` of the first block and from the blocks in the chain.

| state | `ownanode` of the first block | chain behind the first block | lookup reads | adding an entry |
|---|---|---|---|---|
| PLAIN | 0 | nothing | the first block | the first block; (1) when it is full |
| INDEXED | index block | the index block and leaves | first block, index block, one leaf | the first block if it has room, else the leaf for h; when that is full, a shift or split (2) |
| SPLIT | root block | the root block, index blocks and leaves | first block, root block, index block, one leaf | as INDEXED; a full index block is split (3) |
| UNINDEXED | 0 | blocks with tag 0 | the chain | a directory block with room, else a new block with tag 0 |

```mermaid
stateDiagram-v2
  [*] --> PLAIN
  PLAIN --> INDEXED: (1) index made
  INDEXED --> INDEXED: (2) leaf split
  INDEXED --> SPLIT: (3) first index split
  SPLIT --> SPLIT: (2), (3)
  INDEXED --> UNINDEXED: (4) index dropped
  SPLIT --> UNINDEXED: (4) index dropped
  INDEXED --> PLAIN: (5) last leaf freed
  SPLIT --> PLAIN: (5) last leaf freed
  UNINDEXED --> PLAIN: only the first block left
  UNINDEXED --> INDEXED: (6) reindexed
  UNINDEXED --> SPLIT: (6) reindexed
```

### (1) Index made

Adding an entry to a PLAIN directory whose first block is full for it. The index block and the first leaf go behind the first block, and the entry into the leaf. Code: `IxAdd`.

```mermaid
flowchart TD
  subgraph before["before: first.ownanode = 0"]
    F1["first block, full"]
  end
  subgraph after["after: first.ownanode = I"]
    direction TB
    F2["first block"] --> I2["I: index block<br/>0 L"] --> L2["L: leaf<br/>the new entry"]
    F2 -. ownanode .-> I2
  end
  before --> after
```

### (2) Leaf shift and split

Adding an entry whose leaf is full for it. If the next leaf is the next block of the chain and has the room, the upper entries of the leaf, whole runs of one hash, move to its start until the leaf has room and the two are about even, and the next leaf's item takes its new lowest hash. Code: `IxShiftLeaf`.

Otherwise, in an index block with room for one more item, the entries from about half the bytes of the leaf on, at a change of hash, move to a new leaf M right behind it, and M's lowest hash becomes its item. A hash above every hash of the leaf gets M to itself, so names that come in ascending order of hash leave full leaves behind. Code: `IxSplitLeaf`.

```mermaid
flowchart TD
  subgraph before["before"]
    direction TB
    I1["I: 0 L, h10 N"] -.-> L1["L: h1 ... h9, full"] --> N1["N: h10 ..."]
  end
  subgraph after["after"]
    direction TB
    I2["I: 0 L, h5 M, h10 N"] -.-> L2["L: h1 ... h4"] --> M2["M: h5 ... h9"] --> N2["N: h10 ..."]
  end
  before --> after
```

### (3) Index split

Adding an entry whose leaf is full, when its index block is full too. The first split makes the root block over the index block; the upper half of the items moves to a new index block, which gets an item in the root block. Code: `IxSplitIndex`.

```mermaid
flowchart TD
  subgraph after["after the first index split: first.ownanode = R"]
    direction TB
    F["first block"] --> I["I: lower items"] --> J["J: upper items"] --> R["R: root block<br/>0 I, k J"]
    F -. ownanode .-> R
    R -. item .-> I
    R -. item .-> J
  end
```

### (4) Index dropped

`ownanode` of the first block becomes 0, the meta blocks are freed and the leaves get tag 0. Code: `IxDropIndex`. It happens when adding an entry finds:

- a full leaf of one run of one hash, for an entry whose hash is not above that run, or a full index block under a full root block;
- a root block, index block or leaf that is not valid: its anode missing, not a single reserved block, of another directory, with the wrong tag, entries in a meta block, more items than fit, a root block without items, or a meta block written before indexing was last switched on;
- no room after a bound of rounds of shifts and splits.

It also happens for every directory with `setindexing VOLUME: OFF`, and to the shadow index of a reindex when a reindex of another directory starts.

The entry then goes into any directory block with room, else a new block with tag 0. A read error stops the drop: `ownanode` is already 0, and the next add frees the meta blocks it reads. Each leaf that gets tag 0 is copied, so a drop also stops when only the free reserved blocks that the packet and the update need are left. The leaves left with their tag are not used without an index. `ACTION_SET_INDEXING` and a reindex, which have changed nothing else yet, update the volume and go on until every leaf has tag 0 or an update leaves too few free blocks (`IxDropAll`). The handler reindexes the directory once the volume is idle (6).

### (5) Index freed

Deleting the last entry of the last leaf: the leaf, the index block and the root block go, and the directory is its first block again. Code: `IxFreeLeaf`.

### (6) Reindexed

`ACTION_SET_INDEXING` 4 with a lock on a directory without an index makes one step of the reindex, and `setindexing` sends it for every directory after `ON` and with `REINDEX`. Code: `IxReindex`.

The handler reindexes on its own as well. A lookup that reads the chain of a directory of more than one block notes the directory (up to 8 at a time); every add, rename and link looks the name up first. Once the activity timeout has passed without a packet, the handler makes reindex steps between timer ticks while no packet waits, first of a reindex left unfinished, then of the noted directories, and the normal updates commit them. A listing that holds the reindex off defers it to the next idle time, and sleep mode holds it off as well. A directory that is gone is forgotten. One with more blocks than the leaves of half full index blocks under a full root block take, and one whose reindex fails for another reason, are not reindexed when idle until the next mount. Its shadow index is dropped once the spare reserved blocks take a copy of every block of the directory on a clean volume, and until then, or after a read error that stops the drop, no other directory is reindexed when idle, as that would drop it. A `setindexing REINDEX` step takes the directory back, and one on another directory drops the shadow index as before. The steps keep a margin of reserved blocks for the packets and the copies the next update gives back: short of it on a dirty volume they wait for the update, on a clean one the directory is given up. `setindexing` OFF and taking over a volume that came back clear the notes. Code: `IxNote`, `IxIdle`.

1. The first step drops what an earlier reindex left (meta blocks freed, leaves to tag 0) and makes an index block that `ownanode` of the first block does not name, the shadow index. The handler keeps its anode in memory, for one directory at a time: a step on another directory drops it. A directory whose `ownanode` names an index that is not valid, as one older than the switch on, is reindexed the same way.
2. Each step moves the entries of one block with tag 0 into the shadow index, as adds, splits included. It stops early when free reserved blocks run low, and the next step updates the volume and goes on with the block. The emptied block is freed, or, while a lock or listing points into it, left to the next update; later steps skip it. Locks on a moved entry follow it. Adding an entry between the steps uses the shadow index as well. A step looks for its block from the block in front of the one the last step emptied, and reads the chain from the first block only when nothing is left behind it.
3. When no block with tag 0 holds entries, the last step writes the anode of the shadow index or root block into `ownanode` of the first block. With the commit of that update the directory is INDEXED or SPLIT.

Up to that commit the directory is UNINDEXED, and a lookup reads the chain, which finds every entry in its old or its new block. After a reset the next reindex starts again. An update between adding an entry and removing it from its old block can leave both on disk; the next reindex finds the one with the same anode in the first block or the shadow index and removes only the old one.

| result of a step | when |
|---|---|
| more steps | a block was emptied |
| done | the index is in `ownanode`, or the directory has a usable index or is PLAIN |
| `ERROR_OBJECT_IN_USE` | a listing of the directory has left its first block, so moved entries could be listed twice or not at all |
| `ERROR_DISK_FULL` | the first step found no free reserved block or anode for the shadow index, or adding an entry failed, for lack of one or at a block that could not be read; a shadow index that exists stays and a later step goes on. Also when an update leaves too few free reserved blocks for a step, or leaves of an earlier index keep their tag for that reason |
| `ERROR_SEEK_ERROR` | a block of the directory could not be read |
| `ERROR_OBJECT_TOO_LARGE` | the index was dropped on the way (4), and the directory stays UNINDEXED |

## Operations

### Lookup

Code: `IxSearch`, `IxSearchIndex`.

```mermaid
flowchart TD
  S(["lookup, hash h"]) --> F{"name in the first block?"}
  F -- yes --> FOUND(["found"])
  F -- no --> A{"ownanode of the first block"}
  A -- 0 --> SCAN(["the rest of the chain is read"])
  A -- "root or index block" --> M{"root block, then the index<br/>block of the root item for h"}
  M -- "not valid" --> SCAN
  M -- unreadable --> SCAN
  M -- "index block without items" --> ABSENT
  M -- valid --> L{"leaf of the item for h"}
  L -- "not a leaf of this directory" --> SCAN
  L -- unreadable --> FAIL(["the lookup fails"])
  L -- read --> N{"name in the leaf?"}
  N -- yes --> FOUND
  N -- no --> ABSENT(["not in the directory"])
```

The leaf is the only place an entry of hash h can be outside the first block, so a name that is not there is not in the directory, and the lookup reads no further block.

### Adding an entry

On create, on a move into the directory, on a rename after which the entry cannot stay in its block (see Rename), and for each entry a reindex step moves (6). The index is the one `ownanode` of the first block names, or during a reindex the shadow index. Code: `IxAdd`.

```mermaid
flowchart TD
  S(["adding an entry, hash h"]) --> F{"room in the first block?"}
  F -- yes --> ST(["entry stored"])
  F -- no --> X{"usable index?"}
  X -- unreadable --> FAIL(["adding the entry fails"])
  X -- "none, or not valid" --> NI(["directory without an index"])
  X -- yes --> E{"index block has items?"}
  E -- no --> NL["new leaf behind the index block,<br/>one item with key 0"] --> ST
  E -- yes --> L{"leaf of the item for h"}
  L -- "not valid" --> NI
  L -- unreadable --> FAIL
  L -- room --> INS["insert in hash order"] --> ST
  L -- full --> SH{"shift to the next leaf?"}
  SH -- yes --> X
  SH -- no --> FI{"index block full?"}
  FI -- no --> SL{"leaf split?"}
  SL -- done --> X
  SL -- "no place to split" --> NI
  FI -- yes --> SI{"index split?"}
  SI -- done --> X
  SI -- "root block full" --> NI
```

Each round moves entries or items and looks up the leaf for h again, which after a few rounds has the room. A split that fails for lack of a free reserved block or anode, or at a read error, fails the add, and the index stays valid (see Design). A shift that cannot read the next leaf is not made, and the leaf is split instead. After a bound of rounds without room the index is dropped, as a guard against a loop.

#### Insert into a leaf

The entry goes in front of the first entry with a higher hash, behind entries of the same hash. The entries behind it move up by its size, and references to them move with them (see References). Code: `IxInsert`.

#### Shift to the next leaf

A full leaf L hands its upper entries to the next leaf N, when:

- N is named by the next item of the same index block, and
- N is the next block of the chain behind L, so the entries move forward, and
- N has room for them.

The point is a change of hash at which L gets room for the entry and L and N come out closest to even. The entries from there on move to the start of N, and N's item takes the lowest hash now in N. Code: `IxShiftLeaf`.

```mermaid
flowchart TD
  subgraph before["before"]
    direction TB
    I1["I: 0 L, k7 N"] -.-> L1["L: h1 ... h6, full"] --> N1["N: h7 h8"]
  end
  subgraph after["after"]
    direction TB
    I2["I: 0 L, k5 N"] -.-> L2["L: h1 ... h4"] --> N2["N: h5 h6 h7 h8"]
  end
  before --> after
```

Shifting first keeps leaves fuller than splits alone, which leave each split leaf half full. A leaf at the end of its index block does not shift into the first leaf of the next index block.

#### Leaf split

When no shift is possible and the index block has room for one more item. Code: `IxSplitLeaf`.

| case | entries that move to the new leaf M | M's item |
|---|---|---|
| h above every hash in the leaf | none | key h |
| a change of hash at or after half the bytes of the leaf | from that change on | lowest hash in M |
| else, a change of hash before half the bytes | from the last such change on | lowest hash in M |
| no change of hash: one run of one hash | not split | (4) |

M goes into the chain right behind the leaf and its item right behind the leaf's item. The first case keeps the leaf full when names come in ascending order of hash, as a B+tree does for appends; the entry then goes into the empty M.

#### Index split

When the leaf for h is full and its index block has no room for the item of a new leaf. Code: `IxSplitIndex`.

1. Without a root block, the root block is made behind the index block with one item, key 0, for it, and `ownanode` of the first block, or during a reindex the anode of the shadow index that the handler keeps, names the root block.
2. If the root block is full, the index is dropped (4).
3. A new index block goes behind the index block and takes the upper half of its items. Its first key becomes its item in the root block, right behind the item of the split index block.

The add then looks up the index block for h again; the leaf split follows in the next round.

#### Directory without an index

When the first block is full and the directory has no usable index: PLAIN, UNINDEXED, or an index dropped by (4) during this add. Any directory block can hold the entry.

```mermaid
flowchart TD
  S(["directory without an index"]) --> D{"an index or shadow index named?"}
  D -- yes --> DROP["(4) drop the index"] --> W
  D -- no --> W{"next block of the chain"}
  W -- "unreadable, or the chain loops" --> FAIL(["adding the entry fails"])
  W -- "meta block left by a stopped drop<br/>or an interrupted reindex" --> FR{"free it"}
  FR -- freed --> W
  FR -- "kept as an empty<br/>block with tag 0" --> ST
  W -- full --> W
  W -- room --> ST(["entry stored"])
  W -- "none left" --> B{"blocks behind the first block?"}
  B -- yes --> T0["new block with tag 0<br/>behind the first block"] --> ST
  B -- no --> M1["(1) make the index"] --> ST
```

A directory with more blocks than the first stays UNINDEXED until a reindex (6), which the handler makes on its own once the volume is idle. Only a directory of its first block alone gets its index by adding an entry.

### Deleting an entry

The entry is cut from its block, the entries behind it move down, and references to them with them. Code: `RenameAcrossDirs`, `IxMergeLeaf`, `IxFreeLeaf`.

```mermaid
flowchart TD
  S(["deleting an entry"]) --> C["cut the entry"] --> E{"block empty, not the first block,<br/>no lock or listing in it?"}
  E -- no --> M{"leaf under a third full, next leaf behind it<br/>keeps a third free with its entries?"}
  M -- no --> DONE([done])
  M -- yes --> MV["move its entries to the start of the next leaf,<br/>which takes its key"] --> FL
  E -- yes --> T{"leaf?"}
  T -- "no, tag 0" --> FB["free the block"] --> DONE
  T -- yes --> FL["free the leaf, remove its item"] --> I{"index block now empty?"}
  I -- no --> DONE
  I -- yes --> R{"root block with other items?"}
  R -- yes --> FI["remove the root item,<br/>free the index block"] --> DONE
  R -- no --> D5["(5) the index goes"] --> DONE
```

The directory is then PLAIN, or during a reindex UNINDEXED, and the next reindex step starts over. If the index cannot be read, or the leaf cannot be freed, the leaf stays, empty, with its item. An index block that cannot be freed stays in the chain as an empty block with tag 0.

A leaf that a delete leaves under a third full goes into the next leaf, when that is named by the next item of the same index block, lies right behind it in the chain and keeps a third of its room free with the entries. They move to its start, the next leaf's item takes the key and the place of the merged leaf's item, and the merged leaf is freed; one that cannot be freed stays as an empty block with tag 0, which the next update frees. Locks and listings in either leaf follow their entries. The third of room left free keeps the next adds from splitting the leaf again at once. An emptied leaf that a lock or listing points into is not merged.

A leaf that a lock or listing points into stays in the tree, empty, and its item stays; it takes new entries of its range, and only a delete that empties it again with nothing pointing into it frees it. An emptied leaf of an index that is gone, as an unfinished reindex leaves, is freed as a block with tag 0. The update that frees other empty directory blocks leaves leaves and meta blocks alone.

### Rename

```mermaid
flowchart TD
  S(["renaming an entry"]) --> D{"to the same directory?"}
  D -- no --> AD["add the entry to the new directory,<br/>delete it from the old one"]
  D -- yes --> K{"the block keeps it: room for the new entry,<br/>and in a leaf the same hash"}
  K -- yes --> IP["rename in place"]
  K -- no --> AD2["add the entry anew,<br/>delete the old one"]
```

A change of case or of a comment keeps the hash, so the entry stays in its leaf if it fits. Code: `ChangeDirEntry`, `IxKeepsBlock`. The entry is added before the old one is cut, so a failed add leaves the old entry. The add can shift or split the leaf that holds the old entry; `ixtrack` follows the old entry there, so the cut removes the right one.

### Listing

Unchanged: a listing (ExNext, ExAll) reads the chain block by block, first block first, and sees meta blocks as blocks without entries. It returns the entries of the first block, then the entries of the leaves in hash order. A rename of an entry in a leaf to a name of another hash adds the entry anew. If the new place lies behind the listing, the listing can meet the entry again under its new name. If it lies in front, in the first block or an earlier leaf, and the old entry is still ahead of the listing, the listing does not return the entry.

## References

Locks, open files and listings point to an entry by its block and its place in the block. When a leaf changes, they follow:

| change | code | references to |
|---|---|---|
| insert into a leaf | `IxShiftRefs` | entries at and behind its place move up by its size, so a listing at that place skips the new entry |
| cut from a block | `UpdateChangedRef` | entries behind it move down by its size; the cut entry itself goes to its new entry, for a rename or a reindex move |
| rename in place | `UpdateChangedRef` | entries behind it move by the change of its size |
| shift to the next leaf | `IxShiftRefs`, `IxMoveRefs` | entries of the next leaf move up; moved entries go to the next leaf |
| leaf split | `IxMoveRefs` | moved entries go to the new leaf |
| merge on delete | `IxShiftRefs`, `IxMoveRefs` | entries of the next leaf move up; the entries of the merged leaf go to its start |
| rename, old entry | `ixtrack` | follows the moves above until the cut |
| rename, new entry | `ixtrack` | follows a merge after the cut |

A listing that points to a moved entry continues in the block it moved to, which lies behind in the chain, so it returns every entry once. The first hard link to an object rewrites the object's entry, which can move the new link's entry in an indexed directory, so `CreateLink` looks the link up again by its name.

`UpdateDBLK` takes the anode of a block that moves on the disk from its `ownanode` if that anode names the block, else walks the chain and writes the anode it found into `ownanode`, except in the first block, whose `ownanode` names the index. An item names a block by its anode, so a move keeps every item valid.

## Errors

| operation | root or index block unreadable | leaf unreadable | root, index block or leaf not valid |
|---|---|---|---|
| lookup | the chain is read, and the lookup fails at a block it cannot read | the lookup fails | the chain is read |
| adding an entry | adding the entry fails | adding the entry fails | (4), adding the entry continues |

Adding an entry also fails when a split or a new block finds no free reserved block or anode, and, without an index, when a block of the chain cannot be read or the chain loops.

## Measurements

512 byte sectors read per operation under AmiFUSE, 10 buffers, a directory of empty files `File00000.dat` and up. Opening, deleting and renaming take names spread over the directory, the average of 20; creating and looking up a name that is not there take random names, the average of 400. Without an index: a handler without indexing, `PFS\1` with 512 byte blocks, `PFS\2` with 4096. With an index: the same volumes switched to `PFS\3`.

512 byte blocks (1 KiB reserved blocks):

| operation | 3000 files without an index | with an index | 12000 files without an index | with an index |
|---|---|---|---|---|
| open an existing file | 195 | 4.3 | 905 | 5.4 |
| look up a name that is not in the directory | 238 | 4.8 | 948 | 5.6 |
| create a file | 264 | 8.4 | 999 | 9.7 |
| delete a file | 195 | 10.9 | 995 | 12.6 |
| rename a file | 434 | 21.1 | 1944 | 25.9 |
| list the directory | 234 | 368 | 942 | 1624 |

4096 byte blocks (4 KiB reserved blocks):

| operation | 3000 files without an index | with an index | 12000 files without an index | with an index |
|---|---|---|---|---|
| open an existing file | 203 | 10.4 | 891 | 13.2 |
| look up a name that is not in the directory | 240 | 11.4 | 928 | 15.0 |
| create a file | 261 | 13.1 | 962 | 16.4 |
| delete a file | 201 | 13.2 | 998 | 17.2 |
| rename a file | 434 | 23.2 | 1913 | 30.0 |
| list the directory | 224 | 312 | 912 | 1528 |

A listing reads the leaves in hash order, and their anodes, made as the directory grew, are spread over more anode blocks than those of a chain in the order of its blocks.

Time on an emulated 68040 at a fixed speed, a volume with a WHDLoad collection of 15684 directories, seconds. The lookups take 2000 existing and 2000 missing names spread over the volume, create and rename work on 2000 files in a directory of 5000, copy and delete on one letter of the games. Without an index: a handler without indexing. With an index: `setindexing ON` on the same volume.

| operation | 512 byte blocks, without an index | with an index | 4096 byte blocks, without an index | with an index |
|---|---|---|---|---|
| look up existing names | 42.8 | 20.1 | 27.9 | 26.9 |
| look up missing names | 46.4 | 10.8 | 20.8 | 5.4 |
| create 2000 files | 493.5 | 9.2 | 47.6 | 14.2 |
| rename them | 581.8 | 10.5 | 78.9 | 15.6 |
| copy a tree | 382.3 | 427.8 | 392.6 | 416.4 |
| delete the copy | 40.9 | 53.5 | 41.3 | 43.9 |
| list the volume | 2126.1 | 2160.3 | 2073.4 | 2133.1 |
| `setindexing ON`, every directory reindexed | | 533.8 | | 421.9 |
| `setindexing OFF` | | 252.5 | | 243.3 |

Creating and renaming in a large directory gain the most, as its chain is no longer read for each name. Copying and deleting a tree take up to a third longer.

## Checking a volume

- `tests/pfs3img.py IMAGE PATH` prints the chain of a directory and checks the index.
- `tests/indexing.py` runs the handler under AmiFUSE with 512 or 4096 byte blocks.
- pfsdoctor checks the index of every directory on `PFS\3` and drops one that does not agree with its blocks (see `docs/pfsdoctor-indexing.md`).

## Sources

The design takes ideas from:

- B+tree, https://en.wikipedia.org/wiki/B%2B_tree. The index holds only keys, the leaves hold the entries.
- B*-tree, https://xlinux.nist.gov/dads/HTML/bstartree.html. The leaf shift takes from it the move of keys to a neighbour before a split. A split here turns one leaf into two, not two into three.
- The ext4 hash tree directory, https://www.kernel.org/doc/html/latest/filesystems/ext4/directory.html. A hash keyed index whose first item takes every lower hash, over leaves that are directory blocks.
- Bernstein's multiply by 33 string hash, https://www.eecs.yorku.ca/~oz/hash.html. djb2 starts at 5381, `NameHash` at 0.
