# Motor base (M5Bala)

`<duneos/m5bala.h>` drives the M5Stack Balance base: two DC motors with encoders behind an
I2C controller at address `0x56`. It is a userspace library over `/dev/i2c-N` and the
[SMBus helper](sensors-battery.md); it needs no `board.yaml` key, because the base is an
accessory a user plugs in.

## Linking

```yaml
permissions: ...        # includes I2C
sources:
  - $SDK/i2c/smbus.c
  - $SDK/motor/libm5bala.c
```

## Protocol

| Operation | On the wire |
| --- | --- |
| Set motors | write `00 m0lo m0hi m1lo m1hi` (two little-endian `int16`, PWM, +-255) |
| Read counts | write `04`, then read 4 bytes: two little-endian `int16` encoder counts since the last read, cleared by the read |

The counts are encoder ticks, not a speed: divide by the time since the previous read. The
two channels are mirrored: the same PWM sign on both motors drives the robot in one
direction and gives opposite count signs. The base ignores the register pointer otherwise,
and keeps its last motor command when nobody talks to it, even across a reset of the
host board.

## API

```c
int  m5bala_set_motors(int fd, int m0, int m1);      /* clamped to +-255 */
int  m5bala_read_counts(int fd, int *e0, int *e1);   /* -EIO on an implausible reply */
int  m5bala_probe(int fd);                           /* 0 when the base acknowledges */
bool m5bala_reply_plausible(const uint8_t raw[4]);
int  m5bala_stop(int fd);                            /* zero, up to 3 tries */
```

All return 0 or `-errno`. A reply of four `0xFF` bytes, or a count above
`M5BALA_COUNT_BOUND`, is not counts and is refused with `-EIO` with the outputs untouched.
`m5bala_stop` returns 0 at the first success, else the last error. `m5bala_probe` tells
whether a base is plugged in: it returns 0 when something at `0x56` answers a read, whatever
it says, and clears the counts.

## Example

```c
int fd = open("/dev/i2c-0", O_RDWR);
int e0, e1;
if (m5bala_read_counts(fd, &e0, &e1) == 0)
    m5bala_set_motors(fd, 60, 60);
m5bala_stop(fd);
```

Always zero the motors on every exit path of an app that drives them.

## Keeping the base awake

The base goes to sleep after a while without traffic, and a run that sits fallen and idle wakes
nothing. `bala` therefore writes to the base at least every `keepalive_ms` (default 500 ms, 0 is
off) from its control thread, in every mode: idle, fallen, with the motors off, during the gyro
calibration and during the retry waits. The write is the ordinary motor write with both PWM at the
value the controller last asked for (0 when it is not driving), so it changes nothing the base is
doing.

What makes the base sleep, and which register or traffic keeps it awake, is **not settled by a
source available to this repository**: the M5Stack firmware, `Power.cpp` and the IP5306 datasheet
that would name it are not in the tree, and `sdk/sensor/libip5306.c` cites only the read registers
(`0x70`, `0x71`, `0x78`). No IP5306 register is written, because no register may be written
without a cited source. The periodic write is the one mechanism implemented; whether it is what
keeps the base up (against a boost keep-on on the power chip) is decided by leaving the robot idle
on the bench for longer than the base took to fall asleep, with `keepalive_ms` at its default and
at 0.
