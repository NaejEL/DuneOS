# bqinfo

Prints the registers of the BQ27220 battery fuel gauge, and of the charger when the board has one.

## Example

Type it in a shell on a board that has a BQ27220, such as the T-Embed. It only reads, and it writes nothing to the chip:

```text
$ bqinfo
```

It prints a block that starts with `--- bqinfo begin ---` and ends with `--- bqinfo end ---`. Between them, the bus and address of the gauge, then one line per gauge command: its number, its name, its value and its unit. The lines for the battery and operation status are followed by the names of the status bits that are set, such as `DSG` (discharging) and `BATTPRES` (battery present).

## What it shows

* The bus and address of the gauge.
* Sixteen gauge commands: time to empty, temperature (in tenths of a kelvin), voltage, status, current, remaining and full-charge capacity, cycle count, charge percentage, health, charge voltage and current, operation status and the design capacity.
* If the board has a charger chip: its state, whether input power is present, the charge target, the charge current and the current at which it stops.

A value of `ERR` with a negative number on a line means that command could not be read.

## Why you would use it

* To check that the **design capacity** matches the real battery. The gauge works out the charge percentage from it, and a gauge with the factory value shows a confident number that has nothing to do with the cell. If it is wrong, run [`bqprov`](../bqprov/README.md).
* To see why a battery never reaches 100 percent, by reading the gauge and the charger side by side.

## Exit status

0 on success. 2 if the bus cannot be opened.

## See also

* [`i2cget`](../../system/bin/i2cget/README.md) and [`i2ctransfer`](../../system/bin/i2ctransfer/README.md) read any register of any device on the bus.
