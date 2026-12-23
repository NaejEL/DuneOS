# nfc_bridge

Lets a computer use the board's NFC reader: it passes the PN532 chip's messages between the board's USB serial port and the chip, unchanged, so desktop NFC tools such as libnfc can drive your own reader over the cable. It needs a board with a PN532 (the LilyGo T-Embed) and a USB serial port.

## Example

The bridge and the USB shell both use the board's one USB serial port, so stop the shell first, then start the bridge:

```text
$ stop usb_shell
$ nfc_bridge &
```

This works when `nfc_bridge` is in `/bin` or `/sd/bin`. On start it prints one line to the error output: `nfc_bridge: PN532 <-> host over /dev/ttyUSB0. Stop usb_shell first; the two cannot share this CDC node.` From then on the computer sees a PN532 on the board's serial port, for example with libnfc's `pn532_uart` driver. Run `nfc-list` on the computer to see a card on the reader.

## What it does

- It relays the chip's messages in both directions, only translating the two small differences between the chip's serial and I2C forms. It has no list of allowed commands, so what the computer sends reaches the chip.
- It stops when the serial port goes away. Restart the USB shell afterwards with `start usb_shell`.
- If the board has no USB serial port, it says so and exits with 1; if the chip cannot be opened it prints `PN532 open failed` and exits with 1.

## Limits

- Firmware version, UID listing, and sessions with a known key work. Attacks that depend on fast timing, such as nested or darkside key recovery, do not survive the delay of the USB and I2C hops.
- Do not run it while the [nfc](../nfc/README.md) app uses the reader.

See also [stop](../../system/bin/stop/README.md) and [start](../../system/bin/start/README.md).
