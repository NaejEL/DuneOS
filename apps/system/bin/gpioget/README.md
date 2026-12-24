# gpioget

Reads the level of one or more pins.

## Example

Read a button wired between pin 5 and ground, with the pull-up turned on:

```text
$ gpioget -b pull-up -c gpiochip0 5
"5"=inactive
$ gpioget -c gpiochip0 4 5
"4"=active "5"=inactive
$ gpioget --numeric -c gpiochip0 4 5
1 0
```

`inactive` means the button is pressed here: the pull-up holds the pin high, so a press shows as
low. Add `-l` to read a low pin as `active`.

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

> **Warning:** without `-a`, `gpioget` turns the pin into an input. On a pin that something
> holds low as an output (a speaker amplifier switched off by its pin, for example) that
> releases it. Use `-a`, or do not read such a pin.

## Differences from libgpiod

The syntax and the output follow libgpiod 2.2.4 (`tools/gpioget.c`).

- Pins are numbers and have no names; `-c` is required.
- The pin keeps its level and its pull after the command ends. Linux promises nothing there.
- `-b as-is` is accepted; libgpiod 2.2.4 refuses it.
- Only the short options exist, and `--numeric` as the one long option. `--chip`, `-C`, `-p`,
  `-s`, `-v`, `--unquoted` and the others are refused by name.
- Options may also come after the pins, where libgpiod stops reading options at the first pin.
