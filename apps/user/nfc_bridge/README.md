# nfc_bridge

Lets a computer use the board's NFC reader: it passes the PN532 chip's messages between the board's USB serial port and the chip, unchanged, so desktop NFC tools such as libnfc can drive your own reader over the cable. It needs a board with a PN532 (the LilyGo T-Embed) and a USB serial port.

## Example

The bridge and the USB shell both use the board's one USB serial port, and two programs reading it steal each other's bytes. The USB shell must therefore not be running while the bridge is.

On the T-Embed the USB shell is the only shell, it starts at every boot and restarts if it ends, and a shell cannot stop itself: typing `stop usb_shell` in it answers `'usb_shell' is this shell`. So the bridge cannot be started from that shell, and the stock image cannot run it. It can run from a second shell on another channel, such as [telnetd](../../system/telnetd/README.md) over WiFi or [uart_shell](../../system/uart_shell/README.md), when your image carries one:

```text
$ stop usb_shell
$ nfc_bridge &
```

Typed in that other shell, the first command ends the USB shell (it does not come back after an explicit stop) and the second starts the bridge, which must be on the board or on the card. Restart the USB shell afterwards with `start usb_shell`. On start the bridge prints one line to the error output: `nfc_bridge: PN532 <-> host over /dev/ttyGS0. Stop usb_shell first; the two cannot share this CDC node.` From then on the computer sees a PN532 on the board's serial port, for example with libnfc's `pn532_uart` driver. Run `nfc-list` on the computer to see a card on the reader.

The build tool refuses an image for this board that does not start the USB shell, because that shell is the only software way back into download mode.

## What it does

- It relays the chip's messages in both directions, only translating the two small differences between the chip's serial and I2C forms. It has no list of allowed commands, so what the computer sends reaches the chip.
- It stops when the serial port goes away. Restart the USB shell afterwards with `start usb_shell`.
- If the board has no USB serial port, it says so and exits with 1; if the chip cannot be opened it prints `PN532 open failed` and exits with 1.

## Limits

- Firmware version, UID listing, and sessions with a known key work. Attacks that depend on fast timing, such as nested or darkside key recovery, do not survive the delay of the USB and I2C hops.
- Do not run it while the [nfc](../nfc/README.md) app uses the reader.

See also [stop](../../system/bin/stop/README.md) and [start](../../system/bin/start/README.md).
