# pfstrim

pfstrim tells an NVMe drive on nvme.device which blocks of a PFS3 partition are free (TRIM), so the drive keeps its write speed.

**Tested in an emulator with a simulated NVMe drive, not on a real one yet.** Make a backup before you use it.

## Requirements

- An NVMe drive on the `nvme.device` by rondoval, which is for AmigaOS 3.x and Emu68 on a Raspberry Pi 4 or CM4: https://github.com/rondoval/emu68-driver-stack
- The partition is on `nvme.device` itself. A virtual drive of Emu68 on `nvmevd.device` has no TRIM.
- The block size of the partition in the RDB is the sector size of the drive, and the partition ends within the first 2^32 sectors (2 TB with sectors of 512 bytes).

## Usage

```
pfstrim DEVICE/A,TEST/S
```

`DEVICE` is the device name, with or without the colon. With `TEST` pfstrim lists the free blocks and sends nothing to the drive.

Example: `pfstrim DH1:`

What was in the free blocks is gone for good afterwards. A deleted file that is not in `.DELDIR` cannot be brought back, nor, after a quick format, the old files with `pfsdoctor UNFORMAT`.

## What it does

1. Without `TEST` it first checks that the partition is on `nvme.device` and that nvme.device offers TRIM.
2. It checks the partition as `pfsdoctor CHECK` does. The partition cannot be used until pfstrim ends.
3. Only when the check finds no error, it sends the free blocks of the data area to the drive. Otherwise run `pfsdoctor REPAIR` first.
4. It never trims the blocks of the files in `.DELDIR`, nor the reserved area, where pfsdoctor finds older copies of blocks.

`CTRL-C` stops the check, or the TRIM between two requests to the drive.

## Return code

pfstrim returns 0 when it trimmed (or listed, with `TEST`), 5 when it says why it trimmed nothing or when it was stopped, and 20 when it could not run or the drive reported an error. The last line says the same in words.
