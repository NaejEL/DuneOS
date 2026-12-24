# gpioget

Reads the level of one or more pins.

## Example

Read a button wired between ground and pin 1 of the Grove port of an M5Stack Cardputer (GPIO1
and GPIO2 in its `board.yaml`), with the pull-up turned on:

```text
$ gpioget -b pull-up -c gpiochip0 1
"1"=active
$ gpioget --numeric -c gpiochip0 1 2
1 0
```

The pull-up holds the pin high, so `active` is a released button and a press reads `inactive`.
Add `-l` to read a low pin as `active`.

## Usage

```text
gpioget -c CHIP [-a] [-b BIAS] [-l] [--numeric] LINE...
```

| Option | What it does |
| --- | --- |
| `-c CHIP` | The chip: `gpiochip0`, `0` or `/dev/gpiochip0`. Required |
| `-a` | Leave the direction as it is. Without it each pin becomes an input |
| `-b BIAS` | `as-is`, `disabled`, `pull-up` or `pull-down` |
| `-l` | Active low: a low pin reads as `active` |
| `--numeric` | Print `1` or `0` instead of `"PIN"=active` |

`LINE` is a pin number. All the values come out on one line, in the order given. A refused
option, an unknown chip or a failed read prints `gpioget: REASON` and ends with status 1, and
nothing is requested from the kernel for a refused line.

> **Warning:** do not read a pin the board uses (screen, memory card, flash, radio, power,
> amplifier). Without `-a`, `gpioget` turns the pin into an input, which releases a pin that
> something holds as an output: on the LilyGO T-Embed, GPIO15 powers the board and reading it
> without `-a` switches that off; on the M5Stack Core, GPIO25 holds the speaker amplifier silent.
> See which pins are used in the `boards/<name>/board.yaml` of your board, in the DuneOS source
> tree. Use `-a`, or leave the pin alone.
A pin named twice is refused (`unable to request lines: Invalid argument`), as the kernel does.

## Differences from libgpiod

The syntax and the output follow libgpiod 2.2.4 (`tools/gpioget.c`).

- Pins are numbers and have no names; `-c` is required.
- The pin keeps its level and its pull after the command ends. Linux promises nothing there.
- `-b as-is` is accepted; libgpiod 2.2.4 refuses it.
- Only the short options exist, and `--numeric` as the one long option. `--chip`, `-C`, `-p`,
  `-s`, `-v`, `--unquoted` and the others are refused by name.
- Options may also come after the pins, where libgpiod stops reading options at the first pin.
