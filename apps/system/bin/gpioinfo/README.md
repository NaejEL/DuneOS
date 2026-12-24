# gpioinfo

```
$ gpioinfo -c gpiochip0
gpiochip0 - 49 lines:
	line   0:	unnamed	input
	line   4:	unnamed	output consumer="unknown"
```

`gpioinfo [-c CHIP] [LINE...]`: one row per line, with its direction, bias and whether it is in use. libgpiod v2 syntax.

Deviations: lines have no names, and it cannot say which program uses a line: a used line shows `consumer="unknown"`. It does not know the pins the kernel drives itself (screen, flash, radio): do not read or set those.
