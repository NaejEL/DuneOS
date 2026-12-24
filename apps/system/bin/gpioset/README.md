# gpioset

```
$ gpioset -t0 -c gpiochip0 4=1 5=0
$ gpioset -c gpiochip0 4=active &
```

`gpioset -c CHIP [-b BIAS] [-l] [-t0] LINE=VALUE...`, values `0/1`, `inactive/active`, `off/on`. As in libgpiod v2, without `-t0` the command holds the lines until Ctrl-C or `kill`; with `&` it is a job.

Deviations: only the short flags exist (`--chip` and the other long options are refused by name); the pin keeps its level and pull after the command ends; `-t0` is the only toggle period. Never set a pin the kernel drives (screen, flash, radio, the M5Stack Core's amplifier on line 25).
