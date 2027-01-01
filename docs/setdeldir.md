# setdeldir

setdeldir changes how many deleted files a mounted PFS3 volume keeps in `.DELDIR`, from where you can copy them back. Without a size it shows the current one.

```
setdeldir DEVICE/A,DELDIRSIZE/N
```

The size is 0 to 32 blocks, and each block holds 31 deleted files. A new volume has 2 blocks. 0 switches `.DELDIR` off.

Making it smaller removes the deleted files in the blocks it drops. When the disk is full, it stops at the blocks it could add. The size cannot change while `.DELDIR` or a file in it is in use, for example open or the current directory of a Shell.

Example: `setdeldir DH0: 8`
