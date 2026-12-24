# i2cdetect

Lists the devices that answer on an I2C bus, with their addresses.

## Example

You have wired a sensor and want its address:

```text
$ i2cdetect -y 0
     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f
00:          -- -- -- -- -- -- -- -- -- -- -- -- --
10: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --
20: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --
30: -- -- -- -- 34 -- -- -- -- -- -- -- -- -- -- --
40: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --
50: -- 51 -- -- -- -- -- -- -- -- -- -- -- -- -- --
60: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --
70: -- -- -- -- -- -- -- --
```

Two devices answer on bus 0, at `0x34` and `0x51`. `--` means nobody answered at that address.
Nothing at all usually means a loose wire or a device without power.

## Usage

```text
i2cdetect -y BUS
i2cdetect -l
```

| Option | What it does |
| --- | --- |
| `-y` | Probe without asking. It is required: this command cannot ask a question |
| `-l` | List the buses of the board |

It probes addresses `0x03` to `0x77` by calling each one without sending data. On Linux some
addresses are probed by reading instead; here they are not, so a device that only answers to a
read is not seen.

A bus the board does not have, or a wrong option, prints the reason and ends with status 1.
