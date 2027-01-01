# setfnsize

setfnsize allows longer file names on a mounted PFS3 volume. Without a value it shows the current limit.

```
setfnsize VOLUME/A,FILENAMESIZE/N
```

A name can have one character less than the value. A new volume has 32, so names up to 31 characters. The most is 107. The limit cannot be made smaller again.

Example: `setfnsize DH0: 107`
