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
nothing. What makes it sleep is not settled by a source this repository could reach: the cycle that
wrote this had no network, so M5Stack's M5Bala firmware, `src/utility/Power.cpp` of the M5Stack
Arduino library and the IP5306 datasheet were **not read**. Two hypotheses fit what was seen, and
`bala` implements both, selected by the `keep_mode` key of `bala.conf` (bit 0 and bit 1, default 3,
both), at the period `keepalive_ms` (default 500 ms, 0 turns both off), from the control thread, in
every mode: idle, fallen, with the motors off, during the gyro calibration and during the retry
waits.

| `keep_mode` bit | Action | Hypothesis |
| --- | --- | --- |
| 1 | The ordinary motor write to the base with both PWM at what the controller last asked for (0 when it is not driving) | The base's controller counts only writes. Source: none, the base's register map is the bench measurement in `m5bala.h` |
| 2 | `m5bala_boost_keep_on()`: a read-modify-write of one bit of the power chip, checked by a read-back, asserted again every period and put back by the thread's last act when this run had to set it | The IP5306 switches its boost off under light load |

The power chip's values are **from memory, not fetched, and not confirmed**: I2C address `0x75`,
register `0x00` (SYS_CTL0), bit `0x02` (boost keep-on), as M5Stack's `setPowerBoostKeepOn()` is
recalled to use them (a read-modify-write of that bit). Each constant in `sdk/motor/libm5bala.c`
carries a `source:` comment saying so. The bench session confirms them, and which of the two
actions the base needs: leave the robot fallen and idle for longer than the base took to fall
asleep with `keep_mode` 1, then 2, then 3, then 0. What stays awake and what does not decides
the key's default; the other action can then be removed. Writing the power chip is a risk (a wrong
bit could stop charging or cut power), which is why only that bit is written, the write is read
back, and `keep_mode = 1` or `0` leaves the chip alone.
