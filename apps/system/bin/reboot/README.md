# reboot

Restarts the board, or restarts it ready to be flashed from a computer.

## Example

```text
$ reboot
$ reboot download
```

The second form restarts the board in the chip's serial download mode, and your computer can
flash it with no buttons held. This is what `dbt` sends itself when you flash
(see [Flash from your PC](../../../../docs/user/flashing.md)).

## Usage

```text
reboot [-d SECONDS] [-f] [download]
```

| Option | What it does |
| --- | --- |
| `-d SECONDS` | Wait this long first, up to 3600 |
| `-f` | Accepted, changes nothing: a restart here never waits for the services |
| `download` | Restart into download mode |

Close your files first: nothing is saved for you.

`reboot download` only exists on boards whose USB port is the chip's own (the
CardPuter and the T-Embed). On a board that does not have it, the command prints
`download mode unavailable on this board` and then restarts normally. A power
cycle always brings the board back to its normal mode.

Any other argument prints the usage line and returns 1. To choose what the USB
port does at the next start, see [`usbmode`](../usbmode/README.md).

`reboot download` has no Linux counterpart: it is the only software way into the flashing mode on a native-USB board. See "Names with no Linux counterpart" in [ADR 083](../../../../docs/adr/083-linux-userland-names-and-formats.md).
