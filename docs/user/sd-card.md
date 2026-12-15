# The SD card in Settings

Settings has an **SD card** panel on a board with an SD slot. It shows what the card is and lets
you take it out safely, put it back, or erase it. The panel is listed even when the card is out or
absent.

## What it shows

| Row | Meaning |
| --- | --- |
| State | `mounted`, `ejected` (taken out from Settings) or `no card` (none found at boot) |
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
the only action offered when the card is ejected or was not found at boot.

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
mounted at all (a card formatted exFAT, or a blank one) cannot be formatted from here: format it on a PC as FAT32.

## Cards, USB and builds

- Under the default USB file transfer (MTP) the board keeps the card while a PC is plugged in.
  An open PC session only blocks eject, remount and format.
- On a build with the card exposed as a USB drive (`usb.msc`), Settings cannot eject, remount or
  format the card at all.
