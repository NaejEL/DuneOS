# reboot

Restarts the board, or restarts it ready to be flashed from a computer.

## Example

```text
$ reboot download
```

The board restarts into the chip's serial download mode, and your computer can
flash it with no buttons held. This is what `dbt` sends itself when you flash
(see [Flash from your PC](../../../../docs/user/flashing.md)).

## Usage

| Command | What it does |
| --- | --- |
| `reboot` | Restart the board now |
| `reboot download` | Restart into download mode |

`reboot download` only exists on boards whose USB port is the chip's own (the
CardPuter and the T-Embed). On a board that does not have it, the command prints
`download mode unavailable on this board` and then restarts normally. A power
cycle always brings the board back to its normal mode.

Any other argument prints the usage line and returns 1. To choose what the USB
port does at the next start, see [`usbmode`](../usbmode/README.md).
