# i2c_watch

Polls one I2C address and prints only what changes, to find a loose wire.

## Example

```text
$ i2c_watch 0 0x68 0x3b 2
t=0 ACK 3F 12
t=250 ACK 3F 13
watch: 600 poll(s), 600 ack(s)
```

## Usage

```text
i2c_watch [-w16] BUS ADDR [REG [COUNT [INTERVAL_MS [SECONDS]]]]
```

Each line is the time in milliseconds since the start, `ACK` (the device answered) with its bytes in hexadecimal
(`NACK` when it did not), and a line is printed only when it changes. The first reading is always printed. The
last line counts the reads and how many were answered. Ctrl-C stops it earlier.

| Argument | What it does |
| --- | --- |
| `REG` | The register to read. Without it nothing is read: the command only tells when the device appears (`ACK`) or disappears (`NACK`) |
| `COUNT` | Bytes to read, 1 to 32. Default 1 |
| `INTERVAL_MS` | Time between reads, up to 60000. Default 50 |
| `SECONDS` | How long to run, up to 3600. Default 30 |
| `-w16` | A 16-bit register, sent high byte first. Needs `REG` |

Numbers are decimal, or hexadecimal with `0x`; a leading `0` makes them octal, as in i2c-tools. The bus is 0 to 7 and the address `0x08` to `0x77`.

```text
$ i2c_watch -w16 0 0x5a 0xd000 4 20 5
```

## Why the name is not a Linux one

`i2c_watch` is a DuneOS tool, not part of i2c-tools, and no i2c-tools program has an underscore.
The closest on Linux is `watch -n 0.1 i2cget ...`, which starts a program at each poll and keeps no
history, so it cannot show when a wire drops for a moment. See "Names with no Linux counterpart" in
[ADR 083](../../../../docs/adr/083-linux-userland-names-and-formats.md).
