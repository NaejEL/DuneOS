# Infrared remotes

The **Infrared** app learns the buttons of your remote controls, saves them on
the SD card and sends them back. It runs on boards with an infrared receiver and
transmitter (the T-Embed). Saved remotes use the Flipper `.ir` format, so a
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

Universal remote libraries are not available yet.
