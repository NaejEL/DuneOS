# usbmode

Chooses what the board's USB port does the next time the board starts.

## Example

```text
$ usbmode jtag
```

The board restarts at once. On this start only, the USB port is a plain serial
and debug port that `esptool` can flash with no extra step. At the next power
cycle it goes back to normal.

## Usage

| Command | What the next start does |
| --- | --- |
| `usbmode jtag` | The port is USB-Serial-JTAG: easy to flash, but no file transfer to a computer |
| `usbmode otg` | The port is the normal DuneOS one (serial shell, file transfer). This is the default |

The choice counts for one start only, and a full power cycle always returns to
`otg`, so this cannot lock you out of the board.

It works on boards whose USB port is the chip's own: the CardPuter and the
T-Embed. On any other board it prints `not supported on this board` and changes
nothing. A missing or unknown argument prints the usage line, returns 1 and
writes nothing.

See [Flash from your PC](../../../../docs/user/flashing.md), and
[`reboot`](../reboot/README.md) for download mode.

`usbmode` has no Linux counterpart: Linux has no command that chooses what the USB plug is at the next start. See "Names with no Linux counterpart" in [ADR 083](../../../../docs/adr/083-linux-userland-names-and-formats.md).
