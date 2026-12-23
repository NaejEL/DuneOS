# i2c

Finds the devices on an I2C bus, reads them and writes to them.

## Example

Find the address of your sensor, then read one of its registers:

```text
$ i2c scan
0x68
found 1 device(s)
$ i2c read 0 0x68 0x75
71
```

`0` is the bus, `0x68` the device, `0x75` the register. The answer is in hexadecimal.

## Usage

| Command | What it does |
| --- | --- |
| `i2c scan [BUS]` | Lists the devices that answer. `BUS` defaults to 0 |
| `i2c read [-w16] BUS DEVICE REGISTER [COUNT]` | Reads one or more bytes |
| `i2c write [-w16] BUS DEVICE REGISTER BYTE...` | Writes one or more bytes |
| `i2c watch [-w16] BUS DEVICE [REGISTER] [COUNT] [EVERY_MS] [SECONDS]` | Keeps reading and prints only what changes |

Write numbers in decimal, or in hexadecimal with `0x`. The limits:

| What | Allowed |
| --- | --- |
| `BUS` | 0 to 7 (a bus the board does not have fails to open) |
| `DEVICE` | `0x08` to `0x77`, the addresses I2C allows for devices. `scan` tries each of them |
| `REGISTER` | 0 to 255, or 0 to `0xFFFF` with `-w16` |
| `COUNT`, number of bytes to write | 1 to 32 |

`read` prints the bytes as two-digit hexadecimal, separated by spaces. `write`
confirms with `wrote N byte(s) to 0x68 reg 0x6B`. A failure prints the reason and
returns 1.

## Watch a device

```text
$ i2c watch 0 0x68 0x3B 2
t=0 ACK 3F 10
t=250 ACK 3F 12
t=400 ACK 40 0A
watch: 600 poll(s), 600 ack(s)
```

This reads two bytes every 50 ms for 30 seconds. Each line shows the time in
milliseconds since the start, `ACK` (the device answered) and the bytes, and a line
is printed only when the bytes change. The first reading is always printed. The
last line counts the reads and how many were answered. Ctrl-C stops it earlier.

The defaults are 1 byte, every 50 ms, for 30 seconds. `EVERY_MS` goes up to 60000
and `SECONDS` up to 3600.

Without a register, `watch` does not read: it only tells you when the device
appears (`ACK`) or disappears (`NACK`), one line at each change. It is a quick way
to find a loose wire.

## 16-bit registers

Some devices, such as touch controllers, use 16-bit register numbers. Add `-w16`:

```text
$ i2c read -w16 0 0x5A 0xd000 4
```

The register is sent high byte first, so `0xd000` goes out as `D0 00`. With
`watch`, `-w16` needs a register.

> **Warning:** writing to the wrong device or register can change how a device
> behaves, and some chips on the board are not meant to be touched. Read before you
> write.

`-w16` can stand anywhere after the subcommand, but not with `scan`. It is the
only option; any other is refused.
