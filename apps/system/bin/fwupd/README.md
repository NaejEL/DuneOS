# fwupd

Shows and updates the firmware of the second chip some boards carry beside the main one.

## Example

The Guition JC4880P443C's WiFi radio is an ESP32-C6 that runs its own firmware.
DuneOS knows which version it should run:

```text
$ fwupd list
c6 chip=esp32c6 running=<version> pinned=<version> image=<state> recovery=<kind> verdict=<verdict>
```

It prints one line like this for each companion chip.

Nothing updates by itself. The board only reports what it finds at boot, and an
update is something you start and confirm.

- `running` is what the chip answers, `pinned` is the version this DuneOS build is made for.
- `image` says whether the matching image is on the board: `present`, `absent` (not
  staged) or `hash-bad` (a file that is not the catalogue's).
- `verdict` is `match`, `update-available`, `newer-than-pinned` or `unreadable`.

From your PC, with the board on USB: `python3 tools/dbt.py companion list --usb <port>`.

## Usage

| Command | What it does |
| --- | --- |
| `fwupd list` | One line per companion chip, as above |
| `fwupd check` | Like `list`, and also says whether the last update took |
| `fwupd apply ID [--dry-run] [--yes] [--force --reason "WHY"]` | Updates the chip named `ID` |

`fwupd apply` shows the plan, and asks you to type `yes`. `--dry-run` stops after the
plan and sends nothing. `--yes` skips the question, which is for scripts. While it
runs the board's WiFi stops, and the board restarts at the end.

A board with no companion chip answers `no companion on this board`.

## Update

1. Put the image on the board. `python3 tools/dbt.py companion build esp_hosted_slave_c6_sdio`
   builds it once on the PC; `dbt system deploy` copies it to the SD card
   (`/sd/lib/firmware`), and `dbt system flash` puts it in the flash image
   (`/lib/firmware`), which is the way to go when the board has no card and no USB
   file transfer.
2. Keep the board on USB power. A board with a battery refuses below 30 %.
3. Run it from your PC:

   ```text
   python3 tools/dbt.py companion update c6 --usb <port>
   ```

   It shows the plan, asks you to type the companion's id, sends the image, waits
   for the board to restart and checks the chip now runs the pinned version.
   `--dry-run` stops after the plan.

`fwupd apply c6` does the same on the board's own shell.

## What `fwupd` refuses

Each refusal has its own message and exit status, and sends nothing to the chip.

| Refusal | Meaning |
| --- | --- |
| wrong chip, hash or version | the file is not the catalogue's image for this board's pinned version |
| image too large | it does not fit the chip's flash slot |
| up to date | the chip already runs the pinned version |
| too old | the chip runs a version older than the update can start from |
| downgrade | the chip runs a newer version than the pinned one |
| no recovery | a failed update could not be undone |
| battery | below 30 % or unreadable |
| not confirmed | no `yes` and no `--yes` |

`--force --reason "WHY"` lifts the downgrade and no-recovery refusals only, and the
reason is logged (`klog` and `/sd/var/log/fwupd.log`). It never lifts a wrong chip,
hash or version.

The exit status is `0` when done, `1` when the update failed, `2` for bad usage, and
10 or more for each refusal, so a script can tell them apart.

## If an update goes wrong

The update writes the chip's spare slot and switches to it at the end, so an
interrupted transfer leaves the running firmware untouched: run it again. A firmware
that boots but no longer answers on the radio link is not rolled back by itself.
Restoring the C6 needs its serial bootloader and `esptool` on a PC. Which pin puts
the C6 in that bootloader is documented differently by the two sources we have and
has not been confirmed on a board, so this page does not name one: check the vendor's
schematic before you touch anything.

See also [Flash from your PC](../../../../docs/user/flashing.md) for the main chip.
