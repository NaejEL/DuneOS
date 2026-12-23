# bqinfo

Prints the registers of the BQ27220 battery fuel gauge, and of the charger when the board has one.

## Example

Type it in a shell on a board that has a BQ27220, such as the T-Embed. It only reads, and it writes nothing to the chip:

```text
$ bqinfo

--- bqinfo begin ---
  bus=/dev/i2c-0 addr=0x55
  0x04 AtRateTimeToEmpty      65535 min  (0xFFFF)
  0x08 Voltage                 3900 mV  (0x0F3C)
  0x0C Current                  -85 mA
  0x2C RelativeStateOfCharge     72 %  (0x0048)
  0x3C DesignCapacity           800 mAh  (0x0320)
  BatteryStatus: DSG BATTPRES
  OperationStatus: SEC=UNSEALED INITCOMP
--- bqinfo end ---
```

The list is shorter here than the real one. Each line is the command number, its name, its value and its unit. Words such as `DSG` (discharging) and `BATTPRES` (battery present) are the status bits that are set.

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

* [`i2c`](../../system/bin/i2c/README.md) reads any register of any device on the bus.
