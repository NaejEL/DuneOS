# Copying files over USB (MTP)

Plug the board into your PC with its USB cable. The SD card does **not** show up as a disk:
the board opens it as a media device (MTP), the same protocol an Android phone uses. The
board keeps using its SD card while you copy: the launcher still lists the SD apps and an
app can still launch or write a file.

`dbt` can also write the card for you over MTP: see [Putting apps on the SD card from your PC](deploying.md).

This works on the M5Stack CardPuter, the LilyGo T-Embed CC1101 and the Guition JC4880P443C.
On the Guition use the USB-C connector you flash it through; the other one, the "high
speed" connector, carries no DuneOS function and only powers the board. The Guition's
connector is shared with the chip's USB-Serial/JTAG unit, which DuneOS gives back to the
chip every time the board restarts (see [Flashing](flashing.md)): you plug in one cable and
get the shell, the card and flashing.

What you see is a device called "DuneOS Storage" with one storage, "SD card". You can browse
folders, copy files both ways, create folders and delete files and folders. Renaming and
moving are not supported: copy the file under its new name, then delete the old one.

## Windows

Open File Explorer: the board appears under "This PC" as "DuneOS Storage". Open it, then "SD
card". Drag and drop as with any folder. Nothing to install.

## Linux

Gnome (Files), KDE (Dolphin) and most other file managers open it from the sidebar through
gvfs or KIO: the board appears as "DuneOS Storage". From a terminal, `mtp-tools` / `jmtpfs` /
`simple-mtpfs` also work. If a file manager does not list it, unplug and replug, and check
that no other program (a phone-sync tool) holds the device.

## macOS

macOS has no built-in MTP support. Install a third-party client such as
[OpenMTP](https://openmtp.ganeshrvel.com/), open it, and the board appears as a device.

## Good to know

- Changes the board makes (a new file written by an app) show up on your PC the next time
  you refresh the folder; the PC is not told in advance.
- File names longer than 63 characters (in UTF-8 bytes) are not listed.
- Unplugging the cable mid-copy can leave a partly written file: delete it and copy again.
  The card itself stays intact, because only the board writes to it.
- Your PC does not see the card as a disk, so it cannot format it or check it. Format the
  card on the PC with a card reader if you need to.
- Flashing: the board's USB port is shared with the MTP device, so `dbt flash kernel`
  first enters download mode by itself, or run `dbt reboot --download`. By hand: `reboot
  download` from the shell, or in the worst case the knob held at reset on the
  T-Embed (see [Flashing](flashing.md)).
- The Guition is a full-speed USB device: expect copies of a few hundred KB/s, not the
  megabytes per second of a card reader.
- Pulling the cable while the battery keeps the board on does not end the session on the
  board's side: the next connection starts a new one. Until then `umount /sd` can answer
  busy.
