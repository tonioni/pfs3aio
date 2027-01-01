# setlargefile

setlargefile lets a PFS3 volume hold files of 4 GB and more.

## Do you need it?

Only for files of 4 GB and more, such as disk images. Otherwise keep the normal `pfs3aio`, because the large-file version has these drawbacks:

- It cannot be switched off. After `ENABLE` the partition needs `pfs3aio-largefile` for good. The normal `pfs3aio` does not mount it, and an older handler such as 19.2 does not know the large sizes, so do not mount it with one.
- Most Amiga programs do not show the right size of such a file. Only programs that use the 64-bit DOS packets do.
- Names of deleted files in `.DELDIR` keep 15 characters instead of 17.
- The handler is about 3 KB larger and does a little more work for each file access, as it counts with larger numbers.

## Usage

```
setlargefile VOLUME/A,ENABLE/S
```

Example: `setlargefile DH1: ENABLE`

Without `ENABLE` it shows whether large files are on.

It needs the large-file handler (`pfs3aio-largefile`). The normal one answers "Command not supported by this device".

It also needs a `PFS\2` volume. A volume is `PFS\2` when it was formatted with blocks of 1024 bytes or more, or is larger than about 101 GiB. One with an index (`setindexing`) can be switched as well. Any other answers "Volume is not large file capable." and has to be formatted again, so copy its files away first.
