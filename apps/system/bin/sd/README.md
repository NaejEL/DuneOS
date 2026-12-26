# sd

Shows the state of the SD card, and checks that it can be read.

## Example

```text
$ sd info
state:    mounted
card:     SDC  , 1.8 GiB
fs size:  1.8 GiB
free:     1.8 GiB
fat:      FAT32
cluster:  16384 bytes
label:    none
protect:  none
writes:   no error since mount
usb:      none
open:     0
```

## Usage

| Command | What it does |
| --- | --- |
| `sd info` | Shows the state of the card |
| `sd check` | Is `/sd` mounted, and can its root folder be listed? |

`sd check` only reads. It prints `ok: /sd is mounted, N entries in its root`, and does not check that the
filesystem is consistent.

To take the card out, put it back or erase it, use the commands you know from Linux:

| To do this | Use |
| --- | --- |
| Take the card out safely | [`umount /sd`](../umount/README.md) |
| Use it again | [`mount /sd`](../mount/README.md) |
| Erase it | [`mkfs.vfat /dev/mmcblk0p1`](../mkfs.vfat/README.md) |

`sd eject`, `sd remount` and `sd format [--label NAME] [--yes]` do the same three things. They print a
reminder of the command above, and will be removed.

## What `sd info` shows

| Line | Meaning |
| --- | --- |
| `state` | `mounted`, `ejected`, `unmountable` (a card is there but cannot be read) or `no card` |
| `card`, `fs size`, `free`, `fat`, `cluster`, `label` | The card's name and size, the space on it, the FAT type, the cluster size and the label |
| `protect` | The card's own write-protect setting: `none`, `permanent write protect`, `temporary write protect`, or `none set (write protect groups are enabled)` |
| `writes` | `failed since mount` once a write has failed since the card was mounted (the kernel log, [`dmesg`](../dmesg/README.md), then has an `SD write failed` line), otherwise `no error since mount` |
| `usb` | What holds the card over USB: `MSC owns the card`, `usb.msc built in`, `MTP session open`, or `none` |
| `open` | Number of files and folders open on the card |

[The SD card](../../../../docs/user/sd-card.md) explains what to do with a card that fails.

The status is 0 when the command worked. A refusal, a failure or a wrong command prints its reason and
ends with status 1.
