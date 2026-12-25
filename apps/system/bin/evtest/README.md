# evtest

Shows every key press and wheel turn the board receives, to check that the controls work.

## Example

```text
$ evtest
```

It prints a few lines about the input device, then `Testing ... (interrupt to exit)`. Press a key, and
each event is one line:

```text
Event: time 1.234000, type 1 (EV_KEY), code 13 (KEY_ENTER), value 1
Event: time 61.005000, type 1 (EV_KEY), code 97 (KEY_A), value 0
Event: time 2.000000, type 2 (EV_REL), code 8 (REL_WHEEL), value -1
```

- For a key, `value` is `1` when it goes down, `0` when it comes up and `2` while it repeats.
- For a wheel or a knob (`EV_REL`), `value` is the number of steps, negative the other way.
- A key with no name here is shown as `?` with its code.

Ctrl-C stops it.

## Usage

```text
evtest [DEVICE]
```

Without a device it reads `/dev/input/event0`, where all the keys, buttons and wheels of a board
arrive. If the board has no input device, it prints the reason and ends with status 1.

It shows the raw events. Apps receive actions such as select or back, worked out from these events and
the controls of the board. The key names are those of Linux, the code numbers are not.
