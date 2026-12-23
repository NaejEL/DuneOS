# Sensors & battery

Reads the battery, the charger and the LD2450 radar from an app.
This page covers the `sdk/sensor/` libraries: the chip-agnostic **battery** and
**charger** APIs with their I2C fuel-gauge backends, the **LD2450** mmWave radar
parser, and the pattern that lets a board swap a gauge chip without touching a
line of app or kernel code.

All of this is userspace. A fuel gauge or charger speaks a register-level
protocol over I2C and has exactly one client at a time, so it belongs on the app
side of the [driver boundary](../../docs/dev/adding-a-driver.md), not in the kernel. (ADC
voltage-divider batteries are the exception — the ADC unit is a shared
peripheral, so those stay in the kernel behind `/dev/battery0`.) An app pulls a
sensor library in through its manifest's `capabilities` and `sources` lists,
exactly like the other [SDK libraries](../../docs/dev/the-sdk.md#sdk-libraries).

## The battery API

`<duneos/battery.h>` is three calls and a fixed struct:

```c
#include <duneos/battery.h>

battery_handle_t *h = battery_open();
if (h) {
    battery_info_t info;
    if (battery_read(h, &info) == 0)
        printf("%u mV, %u%%\n", info.voltage_mv, info.percent);
    battery_close(h);
}
```

`battery_info_t` (declared in `<duneos/battery_ioctl.h>`, shared with the
kernel ADC path) is deliberately small and binary:

| Field | Type | Meaning |
| --- | --- | --- |
| `voltage_mv` | `uint16_t` | raw cell voltage, millivolts |
| `percent` | `uint8_t` | 0–100 state of charge |
| `status` | `uint8_t` | `BATTERY_DISCHARGING` / `_CHARGING` / `_FULL` |

The app never names the chip. The capability resolver (`capabilities.py`) reads
the active board's `battery.type` and links the matching backend; the backend
reads its I2C device path and address from the generated `<duneos/board.h>`.
Declaring `capabilities: [battery]` is the whole of it.

## The charger API

A gauge and a charger are two different chips doing two different jobs, and the
difference is load-bearing. **The gauge measures what the cell holds; the
charger decides when to stop filling it.** Ask the gauge "is it full?" and you
get an inference drawn from a current taper it may never have witnessed; ask the
charger and you get the fact.

> **Warning: The 96% bug**
> On the T-Embed the charger terminated at 256 mA while the gauge's taper
> threshold was 100 mA, so the charge current fell straight from 256 mA to
> zero without ever crossing the gauge's threshold. The gauge's `FC` flag
> never set and the indicator sat at 96% forever, on a cell the charger had
> already finished with. This is why `battery_daemon` lets the charger
> overrule the gauge on the charge phase (below).

`<duneos/charger.h>` mirrors the battery API — `charger_open` / `charger_read` /
`charger_close`, plus `charger_state_name()` for logs — over a richer
`charger_info_t`:

| Field | Meaning |
| --- | --- |
| `state` | `CHARGER_NOT_CHARGING` / `_PRECHARGE` / `_CHARGING` / `_DONE` / `_UNKNOWN` |
| `input_power_good` | a usable source is attached |
| `charge_enabled` | the charger is allowed to charge |
| `otg_enabled` | boost mode — supplying 5 V, not charging |
| `target_mv` | the voltage it charges **to** |
| `recharge_mv` | falls below this and a new cycle begins |
| `charge_current_ma` | fast-charge current limit |
| `term_current_ma` | stops when current falls below this |

## The `*_backend_ops_t` pattern

Both APIs use the same two-layer split as `libdisp` (ADR 014 + ADR 015
Pattern 2):

- **The dispatch layer** — `libbattery.c` / `libcharger.c` — is a handful of
  one-line forwarders. Every public call goes through a single vtable symbol:
  `duneos_battery_ops` / `duneos_charger_ops`. This layer never changes as chips
  are added.
- **The backend** — `lib<chip>.c` — defines that vtable and does the
  register-level work. It is the only file that knows the chip.

```c
typedef struct {
    battery_handle_t *(*open)(void);                       /* NULL on failure */
    int               (*read)(battery_handle_t *, battery_info_t *);  /* 0 / -errno */
    void              (*close)(battery_handle_t *);
} battery_backend_ops_t;

extern const battery_backend_ops_t duneos_battery_ops;   /* each backend defines this */
```

Errors follow [ADR 001](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/001-error-convention.md):
0 (or `>= 0`) on success, `-errno` on failure. `open()` returns `NULL` on
failure — and a good backend **refuses to open a chip that is not answering**
rather than hand back a handle whose first read is a plausible lie (`bq25896`
probes the read-only status register in `open()` for exactly this reason).

### Provisioning — the one call outside the vtable

`duneos_battery_provision()` and `duneos_charger_configure()` bring the chip's
own configuration into line with what `board.yaml` declares, returning `1` if
anything changed, `0` if it was already right, `-errno` on error. Both are
**weak no-ops by default** — a backend with nothing to provision links without
writing a stub — and both are **deliberately kept out of the ops vtable**:

> A diagnostic must not reconfigure hardware as a side effect of being run.

The vtable is what every app holding the `battery`/`charger` capability reaches
through; provisioning may *write* the chip, so only `battery_daemon` (or a tool
whose declared purpose is reconfiguration) should call it.

#### Why it is a startup check, not one-shot provisioning

On the BQ27220 the configuration lives in **RAM** and reverts to ROM defaults
whenever the gauge loses power. So the correct value has to be re-established
after every battery disconnect — hence `ensure`, not `set`: provision reads
first and writes only on a mismatch.

## The two backends

### `libbq25896.c` — the charger

A TI BQ25896 single-cell Li-ion charger. The chip does the hard part by itself —
constant current until the cell nears target, then constant voltage while the
current tapers — so nothing in software ramps anything down. What the host
chooses is only *how much* current, *to what voltage*, and *when to call it
finished*; those three are properties of the soldered cell, so `board.yaml`
states them and `duneos_charger_configure()` applies them (rounding to the
nearest representable register step, then clamping).

`read()` decodes `CHRG_STAT` into the `charger_state_t`, and the VREG/ICHG/ITERM
registers back into the millivolt/milliamp fields of `charger_info_t`.

### `libbq27220.c` — the fuel gauge

A TI BQ27220 I2C gas gauge. `read()` is three 16-bit little-endian register
reads — `Voltage()`, `BatteryStatus()`/`Flags()`, `RelativeStateOfCharge()` —
mapping `FC`/`DSG` flags to the status field.

`duneos_battery_provision()` is the involved part: it writes **Design Capacity**
(data-memory `0x929F`) through the gauge's CONFIG UPDATE sequence, because the
gauge computes state-of-charge against that number and TI's factory default of
3000 mAh is not any real board's cell.

> **Note: Wrong rows of the right table**
> Three of the register addresses were off by one row for a long time. The
> gauge answered every read, so nothing *failed* — voltage and charge simply
> came back as time-to-empty values, and room-temperature *temperature*
> (~0x0BA6) happened to have the `FC` bit set, so the driver reported a full
> battery, always. A plausible answer from the wrong register is why it
> survived. When adding a gauge, verify against a known physical state, not
> just "the read returned something".

## The `/tmp/battery` ambient snapshot

Apps do **not** open the I2C bus to read the battery. `battery_daemon`
(`apps/system/battery_daemon`) owns the gauge, samples it every 2 s, and
publishes a `battery_info_t` to the tmpfs file `/tmp/battery`. Everyone else
reads that file.

```mermaid
flowchart LR
    GAUGE[BQ27220 gauge<br/>I2C] --> DAEMON
    CHARGER[BQ25896 charger<br/>I2C] --> DAEMON
    DAEMON[battery_daemon<br/>sole I2C client] -->|write battery_info_t| SNAP["/tmp/battery"]
    SNAP -->|read| BAR[ui_statusbar_top]
    SNAP -->|read| BIN[bin/battery, …]
```

This is [ADR 027](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/027-ambient-system-state.md)
— *ambient system state* — the `/run` + `/sys` model applied to a small OS:
producers publish a well-known path, consumers read it, nobody couples to anyone
else. The reasons apps read the snapshot and not the bus:

- **Exactly one I2C client.** Two tasks poking the gauge would race the bus; one
  daemon owns it and everyone else reads a file.
- **No locking, no torn reads.** The payload is a small fixed binary struct, and
  a single `write()` of that size is effectively atomic on tmpfs. A reader does
  one `open`/`read`/`close` and never needs a mutex.
- **Missing file = feature off.** A reader that cannot open the path renders the
  slot as absent — no battery glyph on a board with no gauge.
- **No extra always-on daemon for the bar.** The status bar is a *library*
  (`ui_statusbar_top` in `libui`) linked only by apps that want it, which
  matters on the no-PSRAM CardPuter's RAM budget.

`/tmp/battery` predates the ADR and is **grandfathered** at that path rather than
`/tmp/state/battery`, so as not to break existing readers; newer ambient signals
(`ambient_wifi_t`, `ambient_kbd_t`) live under `/tmp/state/`. All of them share
one header, `<duneos/ambient.h>`, so a producer and a consumer can never
disagree on layout.

`battery_daemon` also opens the charger when the board has one (guarded by
`#ifdef DUNEOS_CHARGER_DRIVER`, declared `optional_capabilities: [charger]`) and
lets it overrule the gauge's charge phase — the fix for the 96% bug above.

### Reading the snapshot

Any app can read the file directly, without the status-bar widget:

```c
#include <fcntl.h>
#include <unistd.h>
#include <duneos/ambient.h>        /* AMBIENT_BATTERY_PATH, "/tmp/battery" */
#include <duneos/battery_ioctl.h>  /* battery_info_t, BATTERY_* */

battery_info_t b;
int fd = open(AMBIENT_BATTERY_PATH, O_RDONLY);
if (fd >= 0) {
    if (read(fd, &b, sizeof(b)) == (ssize_t)sizeof(b))
        printf("%u%% (%u mV), %s\n", b.percent, b.voltage_mv,
               b.status == BATTERY_FULL ? "full" :
               b.status == BATTERY_CHARGING ? "charging" : "discharging");
    close(fd);
}
```

This needs only `FS_READ` — no `battery` capability, no I2C bit.

## The LD2450 mmWave radar

`<duneos/ld2450.h>` drives an HLK-LD2450 24 GHz presence radar (UART, 256000 8N1,
~10 Hz). It tracks up to three moving targets and reports each one's position and
radial speed. The library is split into two deliberately separate layers.

**Pure decoding (no I/O).** A report frame is 30 bytes — header `AA FF 03 00`,
three 8-byte target blocks, tail `55 CC`:

| Field | Units | Encoding |
| --- | --- | --- |
| `x_mm` | mm | `+` right / `-` left of boresight |
| `y_mm` | mm | distance ahead of the sensor |
| `speed_cms` | cm/s | radial, `+` moving away / `-` closing |
| `res_mm` | mm | distance-gate resolution |
| `present` | — | `false` when the slot is 8 zero bytes |

X/Y and speed use the LD2450 sign-flag int16: bit 15 set means positive
(magnitude in the low 15 bits), bit 15 clear means negative of the raw value.
`ld2450_decode_frame()` validates header and tail (`-EINVAL` otherwise) and fills
an `ld2450_frame_t`. `ld2450_parser_feed()` is a byte-at-a-time state machine
that **resynchronises on the header**, so it survives a garbage prefix or a
mid-stream ACK frame — which makes both testable on a plain byte vector.

**Serial I/O.** `ld2450_open()` opens the UART node and sets it to 256000 8N1 raw
through `tcsetattr`, so the link does not depend on the board's `default_baud`
(`ld2450_line_config()` is that termios, host-tested). `ld2450_set_multi_target()`
sends the enable-config → multi-target → end-config command sequence, and
`ld2450_read()` reads whatever the UART holds (bounded by the HAL's ~100 ms read
timeout — it never spins) and runs it through the parser, returning `1` when a
complete frame was decoded.

```c
int fd = ld2450_open("/dev/uart1");
ld2450_set_multi_target(fd);

ld2450_parser_t p;  ld2450_frame_t f;
ld2450_parser_init(&p);
for (;;) {
    if (ld2450_read(fd, &p, &f) == 1)
        for (int i = 0; i < LD2450_MAX_TARGETS; i++)
            if (f.target[i].present)
                /* f.target[i].x_mm, .y_mm, .speed_cms … */ ;
}
```

`apps/user/radar` is the worked example: a spawned-mode app (the reader runs in
its own pthread, forbidden in a captured run) that draws a PPI scope, and falls
back to a synthesised demo stream when `/dev/uart1` is absent. When the node exists but another function of its port holds it (`EBUSY`, as with the I2C bus on the CardPuter's Grove port), the app shows `/dev/uart1 busy`, stays out of demo mode and retries about once a second, so it switches to live data as soon as the holder exits. Demo mode is the `d` toggle, or the fallback when the node is absent. The scope wedge is
composed in an offscreen canvas where the display is not banded (T-Embed, from a
PSRAM pool) and drawn straight into each band on a board with no PSRAM (CardPuter),
where a canvas does not fit the largest free block.

## How-to: adding a battery backend

Shipping a new gauge chip is a userspace change with **zero kernel edits and
zero daemon edits** — the daemon and the dispatch layer are already chip-blind.

1. **Write `sdk/sensor/lib<chip>.c`.** Implement the three `battery_backend_ops_t`
   callbacks (`open`/`read`/`close`) and export the vtable as
   `const battery_backend_ops_t duneos_battery_ops`. Read the I2C device path and
   address from `<duneos/board.h>` (`DUNEOS_BATTERY_I2C_DEV`,
   `DUNEOS_BATTERY_GAUGE_ADDR`) — never hard-code them. If the chip has
   configuration to keep in step with the board, define
   `duneos_battery_provision()` strongly to override the weak no-op. Use
   `libbq27220.c` as the reference.

2. **Declare it on a board.** In `boards/<board>/board.yaml`:

    ```yaml
    battery:
      type: <chip>
      i2c_id: 0
      gauge_addr: 0xNN
      # any chip-specific keys your provision() reads, e.g.:
      design_capacity_mah: 1300
    ```

    Re-run `python tools/duneos-bspgen.py boards/<board>/board.yaml` to emit the
    `<duneos/board.h>` macros.

3. **Wire the daemon.** Add `battery_daemon.dap` to `boards/<board>/init.yaml`
   with `restart: always`.

The capability resolver pulls `lib<chip>.c` into any app declaring
`capabilities: [battery]` automatically — because the active board's
`battery.type` names it. Adding a charger chip is the identical shape against
`charger_backend_ops_t` / `duneos_charger_ops` and the board's `charger:`
section.

> **Tip: Keep read buffers off the file scope**
> A backend that reads into a buffer should use a **stack** buffer rather
> than a file-scope `static` one. The restriction applies to a **captured**
> run only, which only the QEMU payload makes: there,
> static BSS lives in the app's heap pool, outside the shell slot's bounds,
> and the kernel's `read()` pointer validation rejects it with `EFAULT`. A
> spawned app has its own slot, so its static buffers are inside it.

## See also

- [The SDK](../../docs/dev/the-sdk.md) — libdune, capabilities, captured vs spawned.
- [Adding a driver](../../docs/dev/adding-a-driver.md) — the kernel/userspace boundary a
  sensor sits on.
- [ADR 027 — ambient system state](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/027-ambient-system-state.md)
- [ADR 009 — kernel/userspace boundary](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/009-kernel-userspace-boundary.md)
