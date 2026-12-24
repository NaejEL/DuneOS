# gpioinfo

Lists the pins of a GPIO chip: direction, pull and whether a program holds each one.

## Example

```text
$ gpioinfo -c gpiochip0
gpiochip0 - 49 lines:
	line   0:	unnamed         	input
	line   4:	unnamed         	output consumer="unknown"
$ gpioinfo -c gpiochip0 4
gpiochip0 4	unnamed         	output consumer="unknown"
```

## Usage

```text
gpioinfo [-c CHIP] [LINE...]
```

| Argument | What it does |
| --- | --- |
| `-c CHIP` | The chip: `gpiochip0`, `0` or `/dev/gpiochip0`. Without it, every chip of the board is listed |
| `LINE` | Only this pin, by number. Several are allowed. Needs `-c` |

A row shows `input` or `output`, then `active-low`, `bias=pull-up`, `bias=pull-down` or
`bias=disabled` when they apply, then `consumer="unknown"` when a program holds the pin. A pin
that is out of range, an unknown chip or any other option prints the reason on the error output
and ends with status 1.

> **Warning:** the list does not know the pins the system drives itself (screen, flash, radio,
> amplifier). Check the pinout of your board before you read or set a pin.

## Differences from libgpiod

The syntax and the rows follow libgpiod 2.2.4 (`tools/gpioinfo.c`).

- Pins have no names, so every row says `unnamed` and a pin is always given by number.
- The program holding a pin cannot be named: a held pin shows `consumer="unknown"`.
- Only `-c` exists. The long options and `-s`, `-v`, `--by-name`, `--unquoted` are refused by name.
- Options may also come after the pins, where libgpiod stops reading options at the first pin.
- No drive, edge, clock or debounce columns: the kernel does not report them.
