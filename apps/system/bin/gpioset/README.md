# gpioset

Sets one or more pins high or low.

## Example

Light an LED wired to the Grove port of an M5Stack Cardputer (GPIO1 and GPIO2 in its `board.yaml`),
on pin 1, and leave it lit:

```text
$ gpioset -t0 -c gpiochip0 1=1
```

Hold pin 1 high until you stop the command, as libgpiod does without `-t0`:

```text
$ gpioset -c gpiochip0 1=active &
[1] 31
$ kill %1
```

## Usage

```text
gpioset -c CHIP [-b BIAS] [-l] [-t0] LINE=VALUE...
```

| Option | What it does |
| --- | --- |
| `-c CHIP` | The chip: `gpiochip0`, `0` or `/dev/gpiochip0`. Required |
| `-b BIAS` | `as-is`, `disabled`, `pull-up` or `pull-down` |
| `-l` | Active low: `1` sets the pin low |
| `-t0` | Return at once. Without it the command holds the pins until Ctrl-C or `kill` |

`VALUE` is `0`, `1`, `inactive`, `active`, `off` or `on`. Several pins go in one request:
`gpioset -t0 -c gpiochip0 1=1 2=0`. A refused option, a bad pair or a failed request prints
`gpioset: REASON` and ends with status 1.

A command that holds the pins keeps the prompt. End the line with `&` to make it a job.

> **Warning:** never set a pin the board uses (screen, memory card, flash, radio, power,
> amplifier): the system does not refuse them, and setting one can switch the board off or
> damage it. On the LilyGO T-Embed, GPIO15 powers the board; on the M5Stack Core, GPIO25 feeds the
> speaker amplifier. See which pins are used in the `boards/<name>/board.yaml` of your board, in
> the DuneOS source tree, and check the pinout before you wire anything.
A pin named twice is refused (`unable to request lines: Invalid argument`), as the kernel does.

## Differences from libgpiod

The syntax follows libgpiod 2.2.4 (`tools/gpioset.c`).

- Pins are numbers and have no names; `-c` is required.
- The pin keeps its level and its pull after the command ends. Linux promises nothing there.
- `-t0` is the only toggle period. `-t` with another period, `-p`, `-i`, `-z`, `-C`, `-v` and
  the long options are refused by name.
- `true` and `false` are not values. `-b as-is` is accepted.
- Options may also come after the pins, where libgpiod stops reading options at the first pin.
