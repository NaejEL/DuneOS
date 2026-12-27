# mount

Lists the storages of the board, or brings the SD card back after you took it out.

## Example

```text
$ mount
/dev/mtdblock3 on / type littlefs (rw)
/dev/mmcblk0p1 on /sd type vfat (rw)
```

These are two lines of a longer list. After you put the card back in:

```text
$ mount /sd
```

## Usage

| Command | What it does |
| --- | --- |
| `mount` | Lists the storages, one per line |
| `mount /sd` | Mounts the SD card again |

`/sd` is the only storage you can mount. The rest is mounted when the board starts.

| Message | Meaning |
| --- | --- |
| `the card is already mounted` | Nothing to do |
| `no card answered: insert a card and try again` | There is no card, or it is not seated |
| `the card is present but its filesystem cannot be read` | The card is not FAT, or it is damaged. [mkfs.vfat](../mkfs.vfat/README.md) erases it and makes it usable |

Each of these ends with status 1.

See also: [lsblk](../lsblk/README.md), [umount](../umount/README.md), [df](../df/README.md) for the free space,
[The SD card](../../../../docs/user/sd-card.md).
