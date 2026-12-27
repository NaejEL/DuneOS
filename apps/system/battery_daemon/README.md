# battery_daemon

Reads the battery gauge of the board every two seconds, for the status bar and the apps. While the gauge
does not answer it asks less and less often, down to once a minute.

It is for boards that have a gauge chip, and starts at boot.

## Example

If the status bar shows no battery level, check that the service runs, then what it reads:

```text
$ service battery_daemon status
$ cat /sys/class/power_supply/battery/capacity
$ service battery_daemon restart
```

`capacity` is the charge in percent.

## What it gives

It fills the same files as Linux, in `/sys/class/power_supply/battery`:

| File | What it holds |
| --- | --- |
| `capacity` | The charge, in percent |
| `voltage_now` | The voltage, in microvolts |
| `status` | `Charging`, `Discharging` or `Full` |
| `present`, `type` | That there is a battery |

When the board has a charger chip, the charger decides between charging and full, because it knows best.

At start-up it also writes the capacity of the board's battery into the gauge, without which the percentage is
wrong. [`bqprov`](../../user/bqprov/README.md) does that by hand.

## Usage

```text
battery_daemon
```

It takes no argument. If the gauge does not answer it ends with status 2.

To support another gauge chip, see [the sensor library](../../../sdk/sensor/README.md).
