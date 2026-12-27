# lsblk

Lists the disks of the board: the parts of its flash, and the SD card.

## Example

```text
$ lsblk
NAME        MAJ:MIN RM   SIZE RO TYPE MOUNTPOINTS
mtdblock0    31:0    0    24K  0 disk
mtdblock1    31:1    0     4K  0 disk
mtdblock2    31:2    0   1.5M  0 disk
mtdblock3    31:3    0     1M  0 disk /
mtdblock4    31:4    0   5.4M  0 disk /data
mmcblk0     179:0    0  29.7G  0 disk
`-mmcblk0p1 179:1    0  29.7G  0 part /sd
```

An `mtdblock` is a part of the flash; `cat /proc/mtd` gives their names. `mmcblk0` is the SD card and
`mmcblk0p1` what is stored on it. After `umount /sd` it stays listed, without a mount
point, until a `mount /sd` finds no card.

## Usage

```text
lsblk [-bfn] [-o COLUMN[,COLUMN...]] [DEVICE]
```

| Option | What it does |
| --- | --- |
| `-f` | Shows the type of what is stored, its label and the space left instead |
| `-b` | Sizes in bytes |
| `-n` | No headings |
| `-o COLUMN,...` | Only these columns: `NAME`, `MAJ:MIN`, `RM`, `SIZE`, `RO`, `TYPE`, `MOUNTPOINTS`, `MODEL`, `FSTYPE`, `FSVER`, `LABEL`, `FSAVAIL`, `FSUSE%` |

`lsblk -o NAME,MODEL,SIZE` gives the name the card's maker gave it. `RO` is 1 on a card that is write
protected by its own setting. The other options of Linux are refused by name, and there is no `UUID` column.

These are names only: nothing can open `/dev/mmcblk0`. A device that does not exist ends with status 32,
any other error with 1.

See also: [mount](../mount/README.md), [umount](../umount/README.md),
[mkfs.vfat](../mkfs.vfat/README.md), [df](../df/README.md) for the space left,
[The SD card](../../../../docs/user/sd-card.md).
