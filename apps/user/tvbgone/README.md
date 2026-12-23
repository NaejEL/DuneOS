# tvbgone

Switches off nearby TVs by sending a built-in table of 40 infrared power codes, one after the other. It needs a board with an infrared transmitter (the T-Embed and the CardPuter have one), uses no file from the SD card, and is started from the launcher.

## Example

Open **tvbgone** from the launcher. The screen shows `40 power codes` and "Point the IR at the screen". Point the board at the TV and press select:

1. The screen shows `Sweeping...`, a counter such as `12 / 40`, the name of the code being sent (`Samsung`, `Sony TV off`...) and a progress bar.
2. Watch the TV. When it switches off, press Back to stop.
3. If you let it run to the end, the screen says `Done` and `40 codes sent`.

One code goes out every 120 ms, so a full sweep takes about five seconds. Back during the sweep stops it, and the screen says `Stopped` with the count reached. Back on the first, `Done` or `Stopped` screen leaves the app; select there sweeps again.

## What it sends

The table holds codes of LG, Samsung, Toshiba, JVC, Hitachi, TCL, Hisense, Sony, Philips and other makers, in the NEC, RC5 and Sony (SIRC) families. Each entry is sent once, in table order, on a 38 kHz carrier (36 kHz for RC5). The app cannot tell which code worked, and a code that toggles power switches a TV that is already off back on, so stop as soon as the TV reacts.

To send your own remote's buttons, or a longer list of codes from a file, use [infrared](../infrared/README.md).

## If it does not work

The screen says `open lirc0 failed` when the transmitter cannot be opened, for example because another app holds it. Boards without an infrared transmitter do not get the app.
