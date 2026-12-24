# i2ctransfer

Sends reads and writes to an I2C device as one transfer.

## Example

Read the 16-bit register `0x010f` of the device at `0x29`: write the two register bytes, then read two:

```text
$ i2ctransfer -y 0 w2@0x29 0x01 0x0f r2
0x4a 0x12
```

A write followed by a read at the same address goes out as one combined transfer, with a
repeated start between them, which most devices with 16-bit registers need. Any other sequence
(two writes, a read first, two addresses, three messages) is sent message by message, with a stop
between them: this system's I2C driver combines only that one pair. i2c-tools sends every
message of the line with repeated starts.

## Usage

```text
i2ctransfer [-f] [-y] [-a] BUS {r|w}LENGTH[@ADDR] [DATA...]...
```

| Argument | What it does |
| --- | --- |
| `-y` | Go ahead without asking. Required: a command has no prompt to ask on |
| `-a` | Allow every address, `0x00` to `0x7f`. Without it `0x08` to `0x77` |
| `-f` | Accepted and ignored: no driver claims an address here |
| `rN` | Read `N` bytes, 1 to 32 |
| `wN` | Write `N` bytes, given after it |
| `@ADDR` | The device. Left out, the previous message's address is used; the first message needs one |
| `DATA` | One byte, decimal or `0x` hexadecimal. A trailing `=` repeats it to the end of the message |

Up to 8 messages. Every read prints one line of bytes, `0x4a 0x12`, in the order given. When the
transfer fails it prints `Error: Sending messages failed: REASON` and ends with status 1. A
refused line prints the reason and ends with status 1; nothing is sent.

> **Warning:** a write goes to the device as it is. Some chips on the board are not meant to be
> touched, a charger or a power chip above all.

## Differences from i2c-tools

The syntax, the output and the statuses follow i2c-tools 4.4 (`tools/i2ctransfer.c`).

- `-y` is required, and a bus is a number, never a name.
- The data suffixes `+`, `-` and `p`, a `?` length, the options `-b`, `-v`, `-V` and `-h`, and
  an empty read (`r0`) are refused by name. An empty write (`w0@ADDR`) is accepted, as in i2c-tools:
  it probes the address.
- Only a write followed by a read at one address is a combined transfer; see Usage.
- A number with a leading `0` is octal, as in i2c-tools (`010` is 8); write `0x` for hexadecimal.
- A refusal prints one line, without the `faulty argument` line of i2c-tools.
