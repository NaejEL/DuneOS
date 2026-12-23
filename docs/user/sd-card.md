# The SD card

Settings has an **SD card** panel on a board with an SD slot. It shows what the card is and lets
you take it out safely, put it back, or erase it. The panel is listed even when the card is out or
absent.

## What it shows

| Row | Meaning |
| --- | --- |
| State | `mounted`, `ejected` (taken out from Settings), `unmountable` (a card answered but its filesystem cannot be read) or `no card` (none found at boot) |
| Card | The card's product name |
| Size | The card's rated size |
| Free | Free space on the card |
| Type | `FAT12`, `FAT16` or `FAT32` |
| Label | The volume label, as set on a PC; `none` when there is none |
| Open files | How many files and folders on the card are open right now |
| USB | `idle`, `MTP session` (a PC is browsing the card) or `host owns` (USB drive mode) |

The rows are read when the panel opens and after each action.

## Eject

Pick **Eject** from the panel's action menu (VALIDATE, or the menu key on a board with a
wheel). The card is unmounted: SD apps leave the launcher and the `/sd` row leaves Storage. You
can pull the card out afterwards.

It is refused while the card is in use. The message names the reason, for example
`Eject failed: Device or resource busy (1 files open)`. Close the app that is using the card,
or disconnect the PC, and try again. An eject while a PC has the card open over USB is always
refused.

## Remount

With the card put back in, pick **Remount**. SD apps and the `/sd` row come back. Remount is
the action offered when the card is ejected or was not found at boot. On an `unmountable` card
Remount and **Format...** are both offered.

## Format

**Format...** erases everything on the card and makes it FAT again.

1. Pick **Format...** from the action menu.
2. A confirmation names the card's size and says it erases everything. VALIDATE confirms, BACK
   cancels and leaves the card as it was.
3. The panel shows `Formatting...` and the board is busy until it ends. A large card takes a
   while: leave the board alone.

Afterwards the card is empty: the panel shows FAT32 on a card of 4 GB or more, no label, and almost
all of the size free. Apps that keep files on the card, and the log, create their folders again
when they restart; reboot the board to get everything back.

If a format fails the card is left ejected and **Remount** is offered. A card that could not be
mounted (a card formatted exFAT, or a blank one) shows as `unmountable` and can be formatted here,
and from the shell with `sd format --yes`.

## App data on the card

An app that comes with files of its own (the scenarios of `i2cscope`, a web page) keeps them in a
folder named after it: `/share/<app>/` in the board's flash for an app that ships there, and
`/sd/share/<app>/` on the card for an app that ships on the card. The app looks on the card first
and then in flash, so a file you put in `/sd/share/<app>/` replaces the shipped file of the same
name, and deleting it brings the shipped one back.

- To change a shipped file, copy it to `/sd/share/<app>/` under the same name and edit the copy. To
  add one, give it a new name: `dbt system deploy` replaces a shipped file it put there, and never
  touches a name it did not put there.
- When an update stops shipping a file, `dbt` removes the copy it had put on the card. A switch to a
  profile that keeps the app's files in flash removes the card copies too, so an old file does not
  hide the new one.
- Keep file names lowercase: the card ignores case and the flash does not.
- `icons`, `wallpapers` and `themes.bin` under `/sd/share/` belong to the system, which looks them up
  the same way: the card first, then flash.
- `i2cscope` scenarios moved from `/sd/i2cscope/` to `/sd/share/i2cscope/`. The old folder is not
  read any more: move your own `.scn` files once.

## When a write to the card fails

A file system that buffers its writes, as FAT does, often takes the first write to the card only
when the file is closed. A command whose write to the card fails, at that point or earlier, prints
which file it was and exits non-zero: `echo hi > /sd/file`, `cp` and `touch` all do. On a board that
talks to the card over SPI (the M5Stack Core), a write the card answers with an error status is
failed in the kernel too, so it reaches the command as an I/O error. A command that ends with
status 0 has handed its data to the card; `sd eject` then `sd remount` and a read prove it.

To check that data really reached the card, run `sd eject` then `sd remount` and read the file
again: the card is unmounted and mounted again, so the read comes from the card and not from memory.

`sd info` helps to name a bad card:

- `protect` says `permanent write protect (CSD)` or `temporary write protect (CSD)` when the card
  itself refuses writes, and `none` otherwise. `none set (write protect groups are enabled)` means
  the card has no write protect switch set but supports locking groups of sectors, which is normal
  on small cards; on its own it does not mean a group is locked.
- `writes` says `failed since mount` once a write was refused or its status was bad since the card
  was mounted. The kernel log (`klog`) then holds one `SD write failed` line with the card's status.

A card that is not write protected, whose writes do not fail and whose data does not come back after
a remount has silently dropped its writes: replace it.

## Cards, USB and builds

- Under the default USB file transfer (MTP) the board keeps the card while a PC is plugged in.
  An open PC session only blocks eject, remount and format.
- On a build with the card exposed as a USB drive (`usb.msc`), Settings cannot eject, remount or
  format the card at all.

## The `sd` command

The same operations are available from any shell, which is the way out when the launcher or
Settings does not start:

| Command | What it does |
| --- | --- |
| `sd info` | State, card name and size, filesystem size, free space, FAT type, cluster size, label, the card's write protect switch (`protect`), whether a write has failed since it was mounted (`writes`), what holds the card over USB, open handles |
| `sd eject` | Unmount the card so it can be pulled out |
| `sd remount` | Mount it again |
| `sd format [--label NAME] [--yes]` | Erase and format the card as FAT. Without `--yes` it only says what would be erased and exits 2. `--label` is 1-11 characters of `A-Z a-z 0-9 space _ -`, stored in capitals |
| `sd check` | Read-only: is `/sd` mounted and can its root be listed. It does not check the filesystem's consistency |

Exit status: `0` done, `1` the operation was refused or failed (the message names the reason: the
USB host, `usb.msc`, an MTP session, open files, no card, permission), `2` bad usage, including
`format` without `--yes`. In a script `$?` tells "refused" from "not confirmed".

`sd remount` on a card that cannot be read answers that it is present but unreadable and points to
`sd format --yes`. `sd format` also works on a card that is not mounted, and on an ejected one.

### The Linux commands

The same three actions exist under the names Linux uses, and `sd eject`, `sd remount` and
`sd format` print a hint naming them; those three verbs go away in a later release.

| Command | What it does |
| --- | --- |
| `mount` | List the mounts, one line each: `vfat on /sd type vfat (rw)` |
| `mount /sd` | Mount the card again (`sd remount`) |
| `umount /sd` | Unmount the card so it can be pulled out (`sd eject`) |
| `mkfs.vfat [-n LABEL] /dev/mmcblk0p1` | Erase and format the card as FAT (`sd format --yes`) |

They differ from Linux in three ways. `/sd` is the only mount point `mount` and `umount` act on,
and `/dev/mmcblk0p1` is the only device `mkfs.vfat` accepts (there is no block device to open: it
names the card). `mkfs.vfat` asks for no confirmation, as on Linux, so unmount the card first with
`umount /sd`. A refusal exits `1`, whatever the reason.
