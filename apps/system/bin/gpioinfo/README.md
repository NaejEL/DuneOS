# gpioinfo

```
$ gpioinfo -c gpiochip0
gpiochip0 - 49 lines:
	line   0:	unnamed         	input
	line   4:	unnamed         	output consumer="unknown"
$ gpioinfo -c gpiochip0 4
gpiochip0 4	unnamed         	output consumer="unknown"
```

`gpioinfo [-c CHIP] [LINE...]`: one row per line, with its direction, bias and whether it is in use. libgpiod v2 syntax: the name is padded to 16 columns, and a line asked by offset starts with the chip name and the offset.

Deviations: only `-c` exists, no long option; lines have no names, and it cannot say which program uses a line: a used line shows `consumer="unknown"`. It does not know the pins the kernel drives itself (screen, flash, radio): do not read or set those.
