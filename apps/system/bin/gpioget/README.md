# gpioget

```
$ gpioget -c gpiochip0 4
"4"=active
$ gpioget --numeric -c gpiochip0 4 5
1 0
$ gpioget -b pull-up -c gpiochip0 4
```

`gpioget -c CHIP [-a] [-b as-is|disabled|pull-up|pull-down] [-l] [--numeric] LINE...`. `-a` leaves the direction alone. `CHIP` is `gpiochip0`, `0` or `/dev/gpiochip0`. libgpiod v2 syntax; any other flag is refused by name.

Deviations: a pin keeps its last level and pull after the command ends (Linux promises nothing there). `-c` is required. Lines are numbers.
