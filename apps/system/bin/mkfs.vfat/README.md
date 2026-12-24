# mkfs.vfat

Erases the SD card and makes it an empty FAT card.

> **Warning:** everything on the card is lost, and it does not ask for a confirmation.

## Example

```text
$ umount /sd
$ mkfs.vfat -n PHOTOS /dev/mmcblk0p1
```

It prints nothing when it worked. A large card takes a while: leave the board alone. The card is
mounted again on `/sd` at the end.

## Usage

```text
mkfs.vfat [-n LABEL] /dev/mmcblk0p1
```

| Option | What it does |
| --- | --- |
| `-n LABEL` | Names the card: 1 to 11 letters, digits, spaces, `_` or `-`. Letters are stored in capitals |

`/dev/mmcblk0p1` is the SD card, and the only name accepted. It is a name for this command, not a file
you can open.

A card that is still mounted is refused with `/dev/mmcblk0p1 is mounted on /sd`. Any refusal prints
its reason and ends with status 1. The same can be done from the
[Settings app](../../../../docs/user/sd-card.md#format).

See also: [mount](../mount/README.md), [umount](../umount/README.md).
