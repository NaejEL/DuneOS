# battery

Shows the battery voltage, its charge and whether it is charging.

## Example

```text
$ battery
voltage: 3920 mV  charge: 71%  status: discharging
```

`status` is `charging`, `full` or `discharging`.

## Usage

```text
battery
```

`battery` takes no argument; a wrong one prints the usage line and returns 1.

It reads the figures from the battery service when one is running, and otherwise
from the board's battery input. When neither exists (a board with no battery
measurement) it says `no source available` and returns 1.
