# i2cset

Writes a register of a device on an I2C bus.

## Example

Write `0xff` to register `0x10` of the device at `0x34`, then a 16-bit value:

```text
$ i2cset -y 0 0x34 0x10 0xff
$ i2cset -y 0 0x34 0x10 0x1234 w
```

It prints nothing when it works.

## Usage

```text
i2cset [-f] [-y] [-a] BUS ADDR REG [VALUE...] [MODE]
```

| Argument | What it does |
| --- | --- |
| `-y` | Go ahead without asking. Required: a command has no prompt to ask on |
| `-a` | Allow every address, `0x00` to `0x7f`. Without it `0x08` to `0x77` |
| `-f` | Accepted and ignored: no driver claims an address here |
| `BUS`, `ADDR`, `REG`, `VALUE` | Decimal, or hexadecimal with `0x` |
| `MODE` | `b` one byte (default), `w` one 16-bit word sent low byte first, `c` the register alone with no value, `i` up to 32 bytes |

When the write fails it prints `Error: Write failed` and ends with status 1. A refused line
prints the reason and ends with status 1; nothing is sent.

> **Warning:** writing to the wrong device or register can change how a device behaves, and
> some chips on the board are not meant to be touched, a charger or a power chip above all.
> Read before you write.

## Differences from i2c-tools

The syntax, the texts and the statuses follow i2c-tools 4.4 (`tools/i2cset.c`).

- `-y` is required, and a bus is a number, never a name. A number with a leading `0` is octal, as in i2c-tools: write `0x` for hexadecimal.
- Mode `s`, the `p` suffix and the options `-m`, `-r`, `-V` and `-h` are refused by name.
- A refusal prints one line, not the usage block that follows it in i2c-tools.
