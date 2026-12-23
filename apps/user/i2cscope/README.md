# i2cscope

Finds the chips on the board's I2C bus, reads and writes their registers, watches the bus traffic and runs small scripts that read a chip and show the values. It works on the board's first I2C bus and is opened from the launcher; it asks for no particular board, because it reads the bus pins from the board it runs on.

## Example

Open **i2cscope** and pick **Scan bus**. The title reads `scan  2 found` and the list shows each address that answered:

```text
0x24
0x55
```

Pick `0x55`. A prompt `reg: ` appears. Type a register in hexadecimal, and optionally how many bytes to read in decimal (16 if you leave it out, at most 128):

```text
reg: 08 2
08: 6A 0F
```

The line shows the register number and the bytes read. Back returns to the list. The addresses and values here are an example; yours depend on the chips on your bus.

## The menu

| Entry | What it does |
| --- | --- |
| **Scan bus** | Probes the addresses 0x08 to 0x77 and lists those that answer. Pick one to read its registers. The action menu has **Rescan** (`r` on a keyboard). |
| **Xfer bus** | One line runs one transaction: `<addr> [byte ...] [rN]`. The address and bytes are hexadecimal, `rN` is how many bytes to read back (decimal). |
| **Sniff bus** | Listens to the clock and data lines without taking part, decodes what it hears and can save it. |
| **Scenarios** | Runs a script that reads some registers of one chip and shows them with names and units. |

### Xfer examples

| You type | What happens |
| --- | --- |
| `6B 2A r2` | Writes `2A` to the chip at `6B`, then reads 2 bytes back in the same transaction. |
| `24 r4` | Only reads 4 bytes from `24`. |
| `50 00 AA` | Only writes `00 AA` to `50`. |

Each result is a coloured line: the address, the bytes written, the bytes read, and a green `+` or a red `-` for success or failure.

### Sniff bus

Select starts a capture and Back stops it. The capture holds up to 768 changes on the two lines and stops by itself when it is full. The result lists each transaction on one row: `S` and `P` for start and stop, the address with `/W` or `/R`, the data bytes, and for each byte a green `+` (acknowledged) or a red `-`. **Save VCD** in the action menu writes the raw capture to `/sd/i2csniff-000.vcd`, or the lowest free number after it, so captures pile up instead of overwriting each other. Open them with [waves](../waves/README.md) or with PulseView on a computer. It needs a board that offers the logic input.

### Scenarios

A scenario is a small text file in `share/i2cscope/`, named `<name>.scn`. The shipped ones are in the board's flash; the same file name in `/sd/share/i2cscope/` wins over them. Drop a file there and the chip is supported, with no rebuild. The list holds up to 24 files, and a file up to 16 reads. Pick one and select runs it; **Run again** repeats it.

```text
name BQ27220
addr 0x55
word  0x08 mV Voltage
word  0x2C %  Charge
sword 0x0C mA Current
hex   0x0A -  Flags
```

Blank lines and lines starting with `#` are ignored. After `name` (free text) and `addr`, each line is `<type> <register> <unit> <label>`, where the unit is `-` for none and the type is one of:

| Type | Reads |
| --- | --- |
| `byte` | one byte, 0 to 255 |
| `word` | two bytes, little-endian |
| `sword` | two bytes, little-endian, signed |
| `hex` | two bytes, shown as `0xXXXX` |
| `temp` | two bytes in tenths of a kelvin, shown in degrees C |

On a board without a keyboard, the hexadecimal prompts use an on-screen keyboard, and the actions that have a letter on a keyboard are in the action menu.

The same bus can be explored from the shell with [i2c](../../system/bin/i2c/README.md).
