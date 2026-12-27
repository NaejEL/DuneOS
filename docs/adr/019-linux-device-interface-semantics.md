# ADR 019 — Linux-faithful device interface semantics

**Status:** Accepted · 2026-06-06

## Context

DuneOS exposes hardware to apps through POSIX device nodes (`/dev/i2c-0`,
`/dev/gpiochip0`, `/dev/spidev1.0`, `/dev/input/event0`, …) driven by `open` /
`read` / `write` / `ioctl`. The *shape* of each interface — ioctl numbers,
argument structs, transfer models — was historically invented per-driver, and
some of it leaked ESP-IDF vocabulary into the app-facing ABI:

- I²C used `ioctl(I2C_SET_ADDR, &addr)` + a bespoke `i2c_rdwr_t { tx, txlen, rx,
  rxlen }`, and the kernel core was named `i2c_bus_write_read()` /
  `i2c_bus_probe()` — clearly modelled on `i2c_master_bus` from ESP-IDF.

This matters because the device ABI is the surface app authors learn and code
against. If it mirrors Linux, then knowledge, muscle memory, and large amounts
of existing app/driver code transfer directly; if it mirrors ESP-IDF, DuneOS
inherits a vocabulary that is unfamiliar outside the Espressif ecosystem and
contradicts the project's "partial POSIX layer" goal.

## Decision

**DuneOS userspace device interfaces mirror Linux semantics and naming.** When
a Linux equivalent exists (i2c-dev, gpio chardev, spidev, termios, evdev), the
DuneOS interface copies its structs, ioctl numbers, and transfer model as
closely as the architecture allows. New invention is reserved for things Linux
has no equivalent for.

Concretely, the contract per subsystem:

- **I²C** → Linux `i2c-dev`: `struct i2c_msg { addr, flags, len, buf }` with
  `I2C_M_RD`; `ioctl(I2C_SLAVE, addr)` and `ioctl(I2C_RDWR,
  struct i2c_rdwr_ioctl_data*)`; kernel core primitive named `i2c_transfer()`.
  A zero-length write message is an address probe (i2cdetect-style). **Done.**
- **GPIO** → Linux GPIO chardev line-events: arm a line with edge detection,
  then `read()` timestamped edge events. **Done** (`GPIOCHIP_SET_IRQ` +
  `gpio_event_t`); the broader `gpiod` line-request model is a later refinement.
- **SPI** → Linux `spidev`: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`,
  `SPI_IOC_WR_MODE` / `WR_MAX_SPEED_HZ` / `WR_BITS_PER_WORD`, one node per
  chip-select (`/dev/spidev<B>.<C>`). **Done.**
- **UART/serial** → POSIX `termios` (`tcgetattr`/`tcsetattr`, `cfsetspeed`),
  over Linux's `TCGETS`/`TCSETS` ioctls on `/dev/ttyS*` and `/dev/ttyGS0`.
  **Done.**

### Where the line sits

Linux semantics apply at the **device node + kernel-core layer** — the part
apps and in-kernel consumers see. The **HAL** (`arch/<arch>/hal/hal_*.c`)
remains the SDK bridge and keeps its `duneos_hal_*` names and the underlying
SDK's idioms ([[ADR-009]] driver boundary). The kernel core translates between
the Linux-shaped device interface and the HAL. So `i2c_transfer()` (core) calls
`duneos_hal_i2c_write_read()` / `_probe()` (HAL → ESP-IDF `i2c_master_*`); the
ESP-IDF vocabulary stops at the HAL and never reaches the app ABI.

### Deviations are allowed, but named

Exact Linux fidelity is not always possible (no MMU, no `anon_inode` fd from
ioctl, different DMA constraints). Where DuneOS must deviate (e.g. GPIO events
delivered on the chip fd rather than a per-request event fd), the deviation is
documented in the interface header and kept as close to the Linux model as the
constraint permits.

## Consequences

- App authors can lean on Linux man pages and port Linux userspace device code
  with minimal change.
- Each subsystem migration is an ABI change for that device interface (old
  bespoke structs disappear). In-tree consumers are migrated in the same change;
  out-of-tree `.dap`s built against the old interface must be rebuilt. This does
  not necessarily bump `DUNEOS_ABI_VERSION` (the function table is unchanged) —
  it is a device-protocol change, versioned per interface header.
- A systematic pass audited and migrated the remaining interfaces (SPI and
  UART, and a review of input/fb). Tracked on the roadmap as "Linux
  device-interface alignment".

## Status of the rollout

| Interface | Linux model | State |
| --- | --- | --- |
| I²C | i2c-dev (`i2c_msg`, `I2C_SLAVE`/`I2C_RDWR`) | ✅ done |
| GPIO events | gpio chardev line-events | ✅ done (chip-fd delivery) |
| I/O multiplexing | POSIX `select()` | ✅ `select()` on `/dev` (esp_vfs bridge, per-driver `readable`); `poll()` pending (no esp_vfs poll), native impl is Phase 27 |
| SPI | spidev (`spi_ioc_transfer`, `SPI_IOC_MESSAGE`) | ✅ done. `/dev/spidev<B>.<C>`, one node per chip-select the board declares; the old `/dev/spi-N` and `SPI_SET_*` are gone, with no compatibility period. The named deviations (`cs_change` ignored, one chip-select cycle per transfer, modes 0-3 and 8 bits only, `rx_buf` checked against the caller's memory) are in `spidev.h` |
| UART | termios | ✅ done. `TCGETS`/`TCSETS`/`TCSETSW`/`TCSETSF`/`TCFLSH`/`TCSBRK` carry a `struct termios` with Linux's values (`B115200` is `010002`, custom rates through `BOTHER` + `c_ospeed`), and libdune implements `tcgetattr`, `tcsetattr`, `cf*speed`, `cfmakeraw`, `tcflush`, `tcdrain` over them. Named deviations in `termios.h`: the ioctl carries the libc-level struct (no `termios2` split), only the line is applied, `VMIN`/`VTIME` are stored but a read still returns within 100 ms, `/dev/ttyGS0` accepts a termios with no wire effect |
| Addressable LEDs | none: Linux has no userspace character device for WS2812/SK6812 strips | ✅ done, a named invention ([077](077-addressable-led-strip-node.md)): `/dev/ledstrip<N>`, `write()` of linear R,G,B triplets, `LEDSTRIP_GET_INFO`, one opener, a black frame at `close()` |
| GPIO v2 | gpio chardev uAPI v2 (`GPIO_V2_GET_LINE_IOCTL`, line-request fd, `gpio_v2_line_event`) | ✅ done ([084](084-sysfs-and-proc-attribute-tree.md)). Replaces the chip-fd rows above: the `GPIOCHIP_*` ioctls and `gpio_req_t` are gone. Event timestamps are monotonic µs × 1000; a line has one owner (`EBUSY`). Named deviation: the SPI-display library holds DC, RST and BL as one exclusive line request, so on a board with no `/dev/fb0` (the CardPuter) a second display app started while the first still has the panel open fails with `EBUSY` where the old per-pin ioctls let two apps share it; g_shell, which keeps the panel open, therefore cannot launch a display app there |
| Battery | `/sys/class/power_supply/battery/{type,status,capacity,voltage_now,present}` | ✅ done (084). `/dev/battery0` and `BATTERY_GET_INFO` are gone. Named deviation: on a board with a fuel-gauge chip the gauge daemon writes the attributes, the kernel serves them only for an ADC battery |
| Backlight | `/sys/class/backlight/backlight0/{brightness,max_brightness,actual_brightness}` | ✅ done (084). `/dev/backlight0` is gone; `max_brightness` is 100 on a dimmable panel and 1 on a switch-only one |
| Kernel log | `/dev/kmsg` (`pri,seq,ts;text` records) | ✅ done (084). `/dev/klog` is gone, no alias. Named deviations: the timestamp is the monotonic time of the line, kept at 1 ms resolution (microseconds are the milliseconds times 1000) in the ring line itself, ROM panic output taking the time of the line before it; this boot's lines only, the previous boot's being in `/sys/fs/pstore/console-ramoops-0`; a ` TAG=<tag>` continuation line carries the tag. A caught-up read blocks, or answers `EAGAIN` with `O_NONBLOCK`, as on Linux: the in-tree readers open it non-blocking, but `dmesg -w` |
| USB serial gadget | `/dev/ttyGS0` | ✅ done (084). `/dev/ttyUSB0` is gone, no alias (the host-side name of a USB adapter keeps it) |
| Ethernet | `/dev/eth0` and `ETH_GET_*` (audit #15), Ethernet link attributes | Not part of this change: NET-CORE-02a decides them, and this table refers to that decision rather than repeating it |
| Default route | `/proc/net/route` | ✅ done (084). `DUNEOS_SIOCGDEFROUTE` is gone |
| SD card | `mount`, `umount`, `mkfs.vfat` over `/dev/sdctl` | ✅ done ([055](055-sd-card-administration.md) addendum); `lsblk` and `/sys/block` show the card, whose device names nothing can open |
| input / fb | evdev / fbdev | 🔍 reviewed, drift recorded below; nothing changed now |
| Infrared | LIRC mode2 (`/dev/lircN`, `LIRC_MODE2_*` samples, `LIRC_GET_FEATURES`/`GET_REC_MODE`/`SET_REC_TIMEOUT`, `write()` + `LIRC_SET_SEND_CARRIER`/`SET_SEND_DUTY_CYCLE`) | ✅ receive done (IR-01); ✅ transmit done (IR-02): one node carries both directions, as Linux does. The ioctl encoding and the tagged-word `write()` buffer are named deviations in `lirc_ioctl.h`. IR-03 addendum: the node follows what the board declares. An `ir:` with only `tx_pin` (the CardPuter) reports `LIRC_CAN_SEND_PULSE` and not `LIRC_CAN_REC_MODE2`, links no receiver and no ring, and an `open()` that asks for read access (`O_RDONLY`, `O_RDWR`) fails with `ENODEV`, as Linux's `lirc` refuses a mode the device lacks; a write-only open succeeds. A mode2 run longer than 32 767 us (the RMT's 15-bit duration) is sent as several symbols of the same level, never clamped, so a gap of 50 000 us is 50 000 us of idle. Receive wakes its reader mid-frame (every 128 words of a 256-word ring), so a raw capture of up to 1024 runs reaches the reader without a `LIRC_MODE2_OVERFLOW`; a line that fills the ring with noise still ends the frame with one overflow marker |

### evdev / fbdev drift review

Each gap against `<linux/input.h>` and `<linux/fb.h>`, with the decision. "Later"
means a separate change owns it; the intents layer ([[ADR-042]]) already keeps
apps from depending on key codes.

| # | Gap | Decision |
| --- | --- | --- |
| E1 | `input_event_t` is `{time_ms, type, code, value}`, not `struct input_event` with a `timeval` | later: a full input ABI rewrite together with E2 and E3 (the keyboard and button daemons, `sdk/input`, `sdk/game`, `g_shell`, `bin/input`) |
| E2 | Key codes use Linux names with other values (`KEY_ENTER` 0x0d, not 28): a ported program compiles and misreads keys | later, the one silent hazard: renaming the colliding macros is its own change |
| E3 | No `EV_SYN`/`SYN_REPORT` frame delimiter | later, with E1 |
| E4 | No `EVIOCGNAME`/`EVIOCGBIT`/`EVIOCGID`/`EVIOCGRAB`; capabilities come from `INPUT_GET_TOPOLOGY` (DuneOS intents) | later: the topology answer is what apps use, and Linux's queries need E2 first |
| E5 | ioctl numbers are bare 0x01-0x04, not `_IOC('E', …)` | later, with E4 |
| E6 | Injection is `INPUT_INJECT_EVENT` on `event0`, Linux has a separate `/dev/uinput` | later: the uinput item is open and disputed |
| E7 | One merged `/dev/input/event0`, Linux has one node per device | later, with E1 |
| E8 | `INPUT_GET/SET_SCREEN_OFF_S` on the input node has no Linux equivalent | now: kept, a named DuneOS extension ([[ADR-051]]) |
| E9 | `EV_KEY`/`EV_REL`/`EV_ABS`, `REL_WHEEL`, `ABS_X`/`ABS_Y`/`ABS_PRESSURE`, `INPUT_VAL_REPEAT` match Linux | now: nothing to do |
| F1 | `FB_GET_INFO` returns `fb_info_t`, not `FBIOGET_VSCREENINFO`/`FBIOGET_FSCREENINFO` | later: it pays off with a memory-mapped panel |
| F2 | Write cursor plus `FB_SET_POS`, no `mmap`, no `lseek` | later, with F1 |
| F3 | Explicit `FB_FLUSH`/`FB_FLUSH_RECT`: the panel is on SPI, not memory-mapped | now: kept, a named deviation; Linux gets implicit scan-out from deferred I/O |
| F4 | `/dev/fb0` exists only on PSRAM boards; the CardPuter draws from userspace ([[ADR-058]]) | now: kept, there is no Linux equivalent to align with |
| F5 | `FB_*` ioctl numbers are bare 0x01-0x04, not `FBIOGET_*` (0x46xx) | later, with F1 |
| F6 | Host-endian RGB565, as Linux's | now: nothing to do |

> Note: the exported `select` is now esp_vfs's (works on `/dev` fds **and**
> sockets), replacing the previous NET-gated `lwip_select` which only handled
> lwIP sockets. ESP-IDF/FreeRTOS primitives used by the event drivers
> (drv_gpio, drv_input: `xSemaphore`, `portMUX`) stay until Phase 26 (OSAL)
> abstracts them — they're inside the kernel, not the app ABI.

## Cross-references

- [[ADR-009]] — driver boundary (HAL keeps SDK vocabulary; this ADR governs the
  layer above it).
- [[ADR-006]] — manifest extensibility (additive-change rule).
- Linux references: `<linux/i2c.h>`, `<linux/i2c-dev.h>`, `<linux/gpio.h>`,
  `<linux/spi/spidev.h>`, `<termios.h>`.

## Addendum 2026-12-24: the commands over these interfaces

`gpioinfo`, `gpioget` and `gpioset` drive `/dev/gpiochipN` through the GPIO v2 requests this ADR describes, with libgpiod v2's syntax ([ADR 083](083-linux-userland-names-and-formats.md)). `i2cget`, `i2cset` and `i2ctransfer` drive `/dev/i2c-N` with `I2C_RDWR`, one combined transfer per command.
