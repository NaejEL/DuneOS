# sd

Looks after the memory card from the shell: shows its state, takes it out safely, mounts it again, checks it and formats it.

## Example

```text
$ sd info
state:    mounted
card:     SD32G, 29.7 GiB
fs size:  29.6 GiB
free:     28.1 GiB
fat:      FAT32
cluster:  16384 bytes
label:    DUNEOS
protect:  none
writes:   no error since mount
usb:      none
open:     0
$ sd eject
SD card ejected
```

After `sd eject` the card can be pulled out. `sd remount` mounts it again once you
put it back. These are the same operations as in Settings, and the way out when
Settings does not start. The
[SD card guide](../../../../docs/user/sd-card.md) explains when to use them.

## Usage

| Command | What it does |
| --- | --- |
| `sd info` | Shows the state of the card |
| `sd eject` | Unmounts the card so it can be pulled out |
| `sd remount` | Mounts it again |
| `sd check` | Is `/sd` mounted, and can its root folder be listed? |
| `sd format [--label NAME] [--yes]` | Erases the card and formats it as FAT |

`sd check` only reads. It prints `ok: /sd is mounted, N entries in its root`, and
does not check that the filesystem is consistent.

## Formatting

`sd format` without `--yes` erases nothing. It shows what would be lost and
returns 2:

```text
$ sd format --label MYCARD
card:     SD32G, 29.7 GiB
fat:      FAT32, label DUNEOS
used:     1.5 GiB
label:    MYCARD (new)
All data on the card will be erased; add --yes to proceed.
$ sd format --label MYCARD --yes
SD card formatted
```

The label is 1 to 11 characters from `A-Z a-z 0-9`, space, `_` and `-`, and does not
end with a space. `sd format` also works on a card that is not mounted or has been
ejected.

## What `sd info` shows

| Line | Meaning |
| --- | --- |
| `state` | `mounted`, `ejected`, `unmountable` (a card is there but cannot be read) or `no card` |
| `card`, `fs size`, `free`, `fat`, `cluster`, `label` | The card's name and size, the space on it, the FAT type, the cluster size and the label |
| `protect` | The card's own write-protect setting: `none`, `permanent write protect`, `temporary write protect`, or `none set (write protect groups are enabled)` |
| `writes` | `failed since mount` once a write has failed since the card was mounted (the kernel log, [`klog`](../klog/README.md), then has an `SD write failed` line), otherwise `no error since mount` |
| `usb` | What holds the card over USB: `MSC owns the card`, `usb.msc built in`, `MTP session open`, or `none` |
| `open` | Number of files and folders open on the card |

## When it refuses

`eject`, `remount` and `format` refuse with `busy:` and the reason when something
holds the card: a computer using it over USB, an open file or folder, or another
SD operation. `sd remount` on a card it cannot read says the card is present but
unreadable, and points to `sd format --yes`. With no card, it says so.

## Exit status

| Status | Meaning |
| --- | --- |
| `0` | Done |
| `1` | Refused or failed. The message names the reason |
| `2` | Bad usage, including `format` without `--yes` |

In a script, `$?` tells "refused" apart from "not confirmed".
