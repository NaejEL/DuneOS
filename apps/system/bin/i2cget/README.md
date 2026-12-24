# i2cget

Reads a register of a device on an I2C bus.

## Example

Read the identity register of a motion sensor at address `0x68`, then six bytes from register `0x3b`:

```text
$ i2cget -y 0 0x68 0x75
0x71
$ i2cget -y 0 0x68 0x3b i 6
0x00 0x01 0x02 0x03 0x04 0x05
$ i2cget -y 0 0x55 0x08 w
0x0fa0
```

## Usage

```text
i2cget [-f] [-y] [-a] BUS ADDR [REG [MODE [LENGTH]]]
```

| Argument | What it does |
| --- | --- |
| `-y` | Go ahead without asking. Required: a command has no prompt to ask on |
| `-a` | Allow every address, `0x00` to `0x7f`. Without it `0x08` to `0x77` |
| `-f` | Accepted and ignored: no driver claims an address here |
| `BUS`, `ADDR`, `REG` | Decimal, or hexadecimal with `0x` |
| `MODE` | `b` one byte (default), `w` one 16-bit word, `c` write the register then read a byte, `i` a block |
| `LENGTH` | With mode `i`, 1 to 32 bytes. 32 when left out |

A word is printed as one number, the low byte first on the wire, as SMBus defines: bytes `34 12`
print `0x1234`. Without a register the command reads one byte from the device.

When the device does not answer, it prints `Error: Read failed` and ends with status 2. A refused
line prints the reason and ends with status 1; nothing is sent.

A device that takes a 16-bit register, such as a touch controller, is read with
[`i2ctransfer`](../i2ctransfer/README.md). To find an address, use [`i2cdetect`](../i2cdetect/README.md).

> **Warning:** some chips on the board are not meant to be touched, and reading a register can
> change one. Check the datasheet.

## Differences from i2c-tools

The syntax, the output and the statuses follow i2c-tools 4.4 (`tools/i2cget.c`).

- `-y` is required, and a bus is a number, never a name. A number with a leading `0` is octal, as in i2c-tools: write `0x` for hexadecimal.
- Mode `s` (SMBus block), the `p` suffix (PEC) and the options `-V` and `-h` are refused by name.
- A refusal prints one `Error:` line, not the usage block that follows it in i2c-tools.
- A bus the board does not have says ``Could not open file `/dev/i2c-N'``, without the second name i2c-tools tries.
