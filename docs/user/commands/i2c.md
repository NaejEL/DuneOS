# i2c

Find the devices on an I2C bus, read them and write to them.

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
| `i2c scan [BUS]` | List the devices that answer |
| `i2c read BUS DEVICE REGISTER [COUNT]` | Read one or more bytes |
| `i2c write BUS DEVICE REGISTER BYTE...` | Write one or more bytes |
| `i2c watch BUS DEVICE [REGISTER] [COUNT] [EVERY_MS] [SECONDS]` | Keep reading, and print only what changes |

Write numbers in decimal, or in hexadecimal with `0x`.

## Watch a device

```text
$ i2c watch 0 0x68 0x3B 2
```

This reads two bytes every 50 ms for 30 seconds, and prints a line when they change.
Ctrl-C stops it.

Without a register, `watch` only tells you when the device appears (`ACK`) or
disappears (`NACK`). It is a quick way to find a loose wire.

## 16-bit registers

Some devices, such as touch controllers, use 16-bit register numbers. Add `-w16`:

```text
$ i2c read -w16 0 0x5A 0xd000 4
```
