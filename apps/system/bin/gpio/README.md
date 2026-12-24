# gpio

Reads and sets the pins of the board.

## Example

Light an LED wired to pin 4:

```text
$ gpio mode 4 out
gpio4 mode = out
$ gpio set 4 1
gpio4 <= 1
```

Read a button wired between pin 5 and ground:

```text
$ gpio mode 5 in
gpio5 mode = in
$ gpio pull 5 up
gpio5 pull = up
$ gpio get 5
gpio5 = 1
```

`0` means the button is pressed.

> **Warning:** the board uses some pins itself, for its screen or its memory card.
> Check the pinout of your board before you change a pin.

## Usage

| Command | What it does |
| --- | --- |
| `gpio info` | Shows how many pins there are |
| `gpio mode PIN in` | Uses a pin as an input |
| `gpio mode PIN out` | Uses a pin as an output |
| `gpio get PIN` | Reads a pin: `0` or `1` |
| `gpio set PIN 1` | Sets a pin high. `0` sets it low |
| `gpio pull PIN up` | Turns on the pull-up resistor. Also `down` and `none` |

`PIN` is the chip's pin number.

## Get and set change the pin's direction

`gpio get` first makes the pin an input, then reads it. `gpio set` first makes the
pin an output, then sets it. So neither needs `gpio mode` before it.

> **Warning:** `gpio get` on a pin that something holds low as an output (for
> example a speaker amplifier switched off by its pin) releases it, because the
> pin becomes an input. The amplifier can then wake up and make noise. Do not read
> such a pin.

A bad subcommand or a missing argument prints a message and returns 1.
