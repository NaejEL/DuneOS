# Putting apps on the SD card from your PC

`dbt` writes the SD card three ways. All of them take the same flags, on `dbt deploy`,
`dbt flash sd`, `dbt buildall` and `dbt system deploy`.

| You have | Command |
| --- | --- |
| The board plugged in over USB (MTP, the default) | `python3 tools/dbt.py system deploy` or `... system deploy --mtp` |
| The board as a USB drive (the `usb.msc` build) | `python3 tools/dbt.py system deploy` (the drive is found) |
| A board with a UART console and no USB file transfer (M5Stack Core) | `python3 tools/dbt.py system deploy --serial` |
| A card in a card reader | `python3 tools/dbt.py system deploy /path/to/card` |

## Over MTP (the board's USB cable)

The board keeps using its SD card while you deploy. `dbt` talks to it with **libmtp**, so
install it first: `apt install libmtp9` (Debian, Ubuntu), `dnf install libmtp` (Fedora),
`pacman -S libmtp` (Arch), `brew install libmtp` (macOS). Nothing to `pip install`.

```bash
python3 tools/dbt.py system deploy              # finds the board on its own
python3 tools/dbt.py system deploy --mtp        # only look for a board
python3 tools/dbt.py system deploy --mtp 3:17   # two boards: name one as bus:devnum
```

The line `Target: MTP device 3:17 (serial DCDA0C123456)` is printed before anything is written.
The serial is the board's MAC address, so each board has its own. A board flashed with an older build
still reports `000001`: when two are plugged in, `dbt` refuses and lists each as `bus:devnum`. A phone on the same
machine is never chosen.

A first deploy of a whole SD tree sends about 7 files per second (674 files took 94 s). The
next ones are short, see "Skipped files and `--force`" below.

### If it says another program holds the device

On a GNOME desktop gvfs may open the board as soon as you plug it in, and libmtp then cannot
open it. Unmount it, then run `dbt` again:

```bash
gio mount -u mtp://DuneOS_DuneOS_Storage_<serial>/
```

or eject "DuneOS Storage" in the file manager.

## Over MSC, or a card reader

A directory is a target like any other: a mounted card, the drive of a `usb.msc` build, or
any folder.

```bash
python3 tools/dbt.py system deploy /run/media/$USER/SD
python3 tools/dbt.py system deploy --to /mnt/sd
```

The path and `--to` are the same thing, and neither is combined with `--mtp`.

## Finding the target on its own

With no path, `dbt` looks, in this order, and stops at the first that matches:

1. one DuneOS board over MTP;
2. one mounted DuneOS MSC drive (Linux: its USB ids are 303a:4dae);
3. one mounted volume whose root holds `.dbt-deploy.json`, which a card reader gets after
   its first deploy by `dbt`;
4. the folder named in `.duneos_sd` at the root of the repository.

Two matches of the same kind are refused, never guessed. If nothing matches it lists what it
looked for. When libmtp is missing, the board step is skipped with one line and the others go
on. A card that `dbt` never deployed to needs its path, `--to`, or `.duneos_sd`.

`dbt buildall` with no target only builds.

## Skipped files and `--force`

`dbt` keeps `.dbt-deploy.json` at the root of the card: the size and the SHA-256 of every file
it sent. A second deploy sends only what changed, or what is missing from the card, or whose
size differs. `init.yaml` is always rewritten. `--force` ignores the file and sends everything.

Every command ends with `N sent, N skipped, N failed`, names the files that failed, and exits
non-zero when any did. Replacing a file deletes the old one and then sends the new one, so a
send that fails leaves that file missing until the next run, which sends it again.

The board refuses a name longer than 63 bytes and a folder holding more than 255 files.

## Over the serial cable

A board whose console is its UART (the M5Stack Core) has no USB file transfer, so `dbt` sends
the files through the shell's serial port, with `rb` on the board:

```sh
python3 tools/dbt.py system deploy --serial            # the one USB-serial bridge found
python3 tools/dbt.py system deploy --serial PORT --baud 460800
```

This is the target chosen on its own for such a board, after an explicit path, a mounted card
and `.duneos_sd`; it is never sent to MTP. The board must run a profile that carries `rb`,
`stty` and `sha256sum`, and its SD card must be mounted. `dbt` runs one `rb` session at 460800
baud (115200 when nothing answers there) and puts the line back at 115200 at the end. It then
asks the board for the SHA-256 of every file: a file that differs is removed and sent once
more, then reported as failed. An interrupted deploy resumes: the files the board already
holds with the right checksum are not sent again. Do not type on the board while it runs.

## Windows

`--mtp` is not available on Windows: there is no libmtp. Use a card reader, or a `usb.msc`
build and its drive letter: `python tools/dbt.py system deploy E:/`. A native Windows MTP
backend does not exist yet.
