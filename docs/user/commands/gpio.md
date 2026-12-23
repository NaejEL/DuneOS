# gpio

Read and set the pins of the board.

## Example

Light an LED wired to pin 4:

```text
$ gpio mode 4 out
$ gpio set 4 1
```

Read a button wired between pin 5 and ground:

```text
$ gpio mode 5 in
$ gpio pull 5 up
$ gpio get 5
gpio5 = 1
```

`0` means the button is pressed.

!!! warning
    The board uses some pins itself, for its screen or its memory card. Check the
    pinout of your board before you change a pin.

## Usage

| Command | What it does |
| --- | --- |
| `gpio info` | Show how many pins there are |
| `gpio mode PIN in` | Use a pin as an input |
| `gpio mode PIN out` | Use a pin as an output |
| `gpio get PIN` | Read a pin: `0` or `1` |
| `gpio set PIN 1` | Set a pin high. `0` sets it low |
| `gpio pull PIN up` | Turn on the pull-up resistor. Also `down` and `none` |
