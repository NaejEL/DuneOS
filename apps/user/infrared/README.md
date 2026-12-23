# infrared

Learns the buttons of your remote controls, saves them on the SD card and sends them back. It needs a board with an infrared transmitter, and a receiver as well to learn: the T-Embed has both, the CardPuter only sends. Remotes are saved as Flipper `.ir` files, so a remote learned here opens on a Flipper Zero and the other way round.

## Example

Send one button of a saved remote from the shell, for a remote saved as `/sd/infrared/tv.ir` with a button named `Power`:

```text
$ infrared send tv.ir Power
```

It prints `sent <protocol> <n> frames`, with the name of the protocol of that button (or `raw`).

This works when `infrared` is in `/bin` or `/sd/bin`; otherwise open the app from the launcher. A bare file name is read from `/sd/infrared`. Without arguments the app opens its screen.

## Learning a remote

Open **Infrared** from the launcher, then **Learn New Remote**. The CardPuter has no receiver, so it does not offer this.

1. Point your remote at the board and press one button.
2. The screen shows what was seen: a known protocol with its address and command, or **Raw signal** when the button is not one of the recognised protocols. The app recognises NEC (and its extended forms, NEC42 included), Samsung32, RC5, RC5X, RC6, SIRC (12, 15 and 20 bits), Kaseikyo, RCA and Pioneer.
3. Choose **Send it** to check the button works, **Retry** to capture again, or **Save button** to name it. Names keep letters, digits, `-` and `_`; a space becomes `_`.
4. Learn the next button the same way. Choose **Done** (or go back) when you have them all, then name the remote. It is saved as `/sd/infrared/<name>.ir`.

A signal too long for the board's capture buffer is refused with a message; press the button again.

## Saved remotes

**Saved Remotes** lists the `.ir` files and folders under `/sd/infrared`. Open a remote to see its buttons, then pick one:

- **Send** transmits it. Buttons of a recognised protocol are sent with that protocol's carrier and repeat count; raw buttons use the frequency and duty cycle stored in the file.
- **Rename button**, **Delete button**, **Add button** (learns a new one into this remote, on a board with a receiver), **Rename remote** and **Delete remote**. Deleting asks first.

A button the board cannot send says why: an unknown protocol, a raw waveform longer than 1024 durations, or a carrier outside 20 to 60 kHz.

Editing rewrites the file through a temporary copy, so a power cut while saving leaves either the old remote or the new one; the next time the remote is opened the app finishes an interrupted edit. Anything the app does not understand in a file, comments and unknown keys included, is kept as it was.

## Universal remotes

**Universal Remotes** tries every code of one button in turn, the way Flipper Zero's universal remotes do: pick a category (TVs, Air conditioners, Audio players, Projectors), pick a button such as **Power**, and the app sends each matching code with a counter (`12/317`). Watch the device; when it reacts, press back to stop. The sweep stops within a fraction of a second.

The codes come from Flipper's own universal files, which DuneOS does not ship (see below). With the files missing, the app shows the path it expected, for example `/sd/infrared/assets/tv.ir`. For a built-in table that needs no file, see [tvbgone](../tvbgone/README.md).

## Getting remote libraries

Two libraries can be put on the SD card from your computer with `dbt`:

```text
python tools/dbt.py ir library fetch                           # Flipper-IRDB
python tools/dbt.py ir library fetch --with-flipper-universal  # and the universal files
```

- **Flipper-IRDB** (CC0 1.0, public domain) is a large community collection of remotes by brand. It lands under `/sd/infrared/irdb/` with its folders kept; open any file from **Saved Remotes** and send its buttons. The command downloads a pinned version and checks its digest; `--ref <commit>` picks another.
- **Flipper's universal files** `tv.ir`, `ac.ir`, `audio.ir` and `projector.ir` (GPL 3.0, from the flipperzero-firmware project) land in `/sd/infrared/assets/`. They are fetched for your own card only because of their licence, and only when you add `--with-flipper-universal`; DuneOS releases never include them.

Add `--sd <folder>` to name the card's folder, or `--mtp` to write through the board's USB connection. Without a library, you can also unpack the Flipper-IRDB download by hand into `/sd/infrared/`.

Files from the earlier `/sd/ir` folder are not read any more: move them into `/sd/infrared`.

## From the shell

| Command | What it does |
| --- | --- |
| `infrared send <file.ir> <button>` | Sends one button and prints `sent <protocol or raw> <n> frames`. |
| `infrared learn <seconds>` | Waits up to that many seconds (1 to 120, else 10) for one button and prints `<protocol> <address> <command>` in hexadecimal, `raw <n>`, or `timeout`. Needs a receiver. |

A wrong argument prints the usage line and returns 2; a failure to read the file or find the button prints `error: ...` and returns 1.
