# input

Shows the key presses and wheel turns the board receives, to check that the keys work.

## Example

```text
$ input
[reading events -- press ESC to stop]
KEY  'a'      press
KEY  'a'      release
KEY  ENTER     press
KEY  ENTER     release
REL  wheel    +1
```

Press a key and its name appears, with `press`, `release` or `repeat`. A letter
or digit is shown between quotes; the special keys by name (`ENTER`, `ESC`, `TAB`,
`BACKSPACE`, `DELETE`, `CTRL`, `SHIFT`, `ALT`, `OPT`, `FN` and the four arrows).
Any other key is shown as a hexadecimal code, like `0x81`. A turn of a wheel or
knob prints `REL  wheel` with `+` or `-` and the number of steps.

## Usage

```text
input
```

`input` takes no argument. Press **ESC** to stop. If the board has no input device
it says `/dev/input/event0 not available` and returns 1.

It shows the keys and wheel turns of the first input device
(`/dev/input/event0`), not the actions apps receive such as select or back.
