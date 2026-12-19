# Infrared remotes

The **Infrared** app learns the buttons of your remote controls, saves them on
the SD card and sends them back. It runs on boards with an infrared receiver and
transmitter (the T-Embed), and, send-only, on the Cardputer (its emitter is on
GPIO44; no **Learn New Remote** there, because the board has no receiver). Saved remotes use the Flipper `.ir` format, so a
remote learned here opens on a Flipper Zero and the other way round.

## Learning a remote

1. Open **Infrared**, then **Learn New Remote**.
2. Point your remote at the board and press one button.
3. The screen shows what was seen: a known protocol with its address and command,
   or **Raw signal** when the button is not one of the recognised protocols. The
   app recognises NEC (and its extended forms), Samsung32, RC5, RC5X, RC6, SIRC
   (12, 15 and 20 bits), Kaseikyo, RCA and Pioneer.
4. Choose **Send it** to check the button works, **Retry** to capture again, or
   **Save button** to name it. Names keep letters, digits, `-` and `_`; a space
   becomes `_`.
5. Learn the next button the same way. Choose **Done** (or go back) when you have
   them all, then name the remote. It is saved as `/sd/infrared/<name>.ir`.

A signal too long for the board's capture buffer is refused with a message; press
the button again.

## Saved remotes

**Saved Remotes** lists the `.ir` files and folders under `/sd/infrared`. Open a
remote to see its buttons, then pick one:

- **Send** transmits it. Buttons of a recognised protocol are sent with that
  protocol's carrier and repeat count; raw buttons use the frequency and duty
  cycle stored in the file.
- **Rename button**, **Delete button**, **Add button** (learns a new one into
  this remote), **Rename remote** and **Delete remote**. Deleting asks first.

A button the board cannot send says why: an unknown protocol, a raw waveform
longer than 1024 durations, or a carrier outside 20 to 60 kHz.

Editing rewrites the file through a temporary copy, so a power cut while saving
leaves either the old remote or the new one; the next time the remote is opened
the app finishes an interrupted edit. Anything the app does not understand in a
file, comments and unknown keys included, is kept as it was.

## Universal remotes

**Universal Remotes** tries every code of one button in turn, the way Flipper
Zero's universal remotes do: pick a category (TVs, Air conditioners, Audio
players, Projectors), pick a button such as **Power**, and the app sends each
matching code with a counter (`12/317`). Watch the device; when it reacts, press
back to stop. The sweep stops within a fraction of a second.

The codes come from Flipper's own universal files, which DuneOS does not ship
(see below). With the files missing, the app shows the path it expected, for
example `/sd/infrared/assets/tv.ir`.

## Getting remote libraries

Two libraries can be put on the SD card from your computer with `dbt`:

```text
python tools/dbt.py ir library fetch                         # Flipper-IRDB
python tools/dbt.py ir library fetch --with-flipper-universal  # and the universal files
```

- **Flipper-IRDB** (CC0 1.0, public domain) is a large community collection of
  remotes by brand. It lands under `/sd/infrared/irdb/` with its folders kept; open
  any file from **Saved Remotes** and send its buttons. The command downloads a
  pinned version and checks its digest; `--ref <commit>` picks another.
- **Flipper's universal files** `tv.ir`, `ac.ir`, `audio.ir` and `projector.ir`
  (GPL 3.0, from the flipperzero-firmware project) land in `/sd/infrared/assets/`.
  They are fetched for your own card only because of their licence, and only when
  you add `--with-flipper-universal`; DuneOS releases never include them.

Add `--sd <folder>` to name the card's folder, or `--mtp` to write through the
board's USB connection. Without a library, you can also unpack the Flipper-IRDB
download by hand into `/sd/infrared/`.

Files from the earlier `/sd/ir` folder are not read any more: move them into
`/sd/infrared`.

## Headless use

`run infrared send <file.ir> <button>` sends one button (a bare file name is read
from `/sd/infrared`) and prints `sent <protocol or raw> <n> frames`.
`run infrared learn <seconds>` waits for one button and prints `<protocol> <address>
<command>` in hexadecimal, `raw <n>`, or `timeout`.
