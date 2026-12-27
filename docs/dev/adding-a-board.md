# Adding a board

Board support in DuneOS is **declarative**. You describe the board once in YAML,
and a generator turns that into the C header, the Kconfig fragment, the
partition table, and the target file the build needs. You never hand-write those
derived files.

## The source of truth: `board.yaml`

Each board lives under `boards/<name>/` with a hand-edited `board.yaml`. It
opens with the board identity and then describes the peripherals. For the
M5Stack CardPuter (`boards/m5stack-cardputer/board.yaml`):

```yaml
board:
  name: "m5stack-cardputer"
  arch: xtensa-esp32s3
  sdk: esp-idf
  cpu: esp32s3
  flash_size_mb: 8
  console: none
  psram_size_mb: 0
  main_task_stack: 5120
  uart:
    - id: 1
      tx_pin: 2
      rx_pin: 1
```

Each peripheral section (uart, i2c, spi, gpio, display, battery, usb, input, …)
declares pins and parameters. The presence of a section is what enables the
corresponding kernel driver for that board.

A couple of CardPuter-specific points that illustrate why the YAML matters:

- `console: none` disables ESP-IDF's early-boot serial console. It does **not**
  mean "no logs" — DuneOS redirects `ESP_LOG*` output to USB CDC at runtime.
  This is the correct choice when TinyUSB owns the USB pins, and it keeps UART0
  (GPIO43/44, which has no header on this board) free.
- `psram_size_mb: 0` because the ESP32-S3FN8 has no external PSRAM; bspgen emits
  `CONFIG_SPIRAM=n` from the absence of PSRAM.

## The generator: `duneos-bspgen.py`

`tools/duneos-bspgen.py` reads `board.yaml` and generates four files into the
board directory:

| Generated file | Contents |
| --- | --- |
| `board_config.h` | pin assignments and peripheral parameters as C macros |
| `sdkconfig.board` | a Kconfig fragment (`CONFIG_DUNEOS_DRV_*=y`, SPIRAM, console, …) |
| `partitions.csv` | the flash partition table |
| `idf_target.txt` | the `IDF_TARGET` for this board |

Run it directly:

```bash
python tools/duneos-bspgen.py boards/m5stack-cardputer/board.yaml
```

or through the tool wrapper: `python tools/dbt.py bspgen`.

The `DUNEOS_*` values that both bspgen (the kernel's `board_config.h`) and the
app-side `<duneos/board.h>` need are computed once, in `tools/dbt/board_facts.py`;
add a new shared macro there, not in both generators.

!!! danger "Never hand-edit the generated files"
    `board_config.h`, `sdkconfig.board`, `partitions.csv`, and `idf_target.txt`
    are all generated. If something is wrong, fix `board.yaml` or
    `duneos-bspgen.py` and re-run — do not edit the output. They are also
    gitignored on most checkouts, so a hand-edit would silently disappear on the
    next generation. A couple of concrete traps the generator exists to avoid:
    inline comments in `partitions.csv` are parsed as flags by ESP-IDF, and
    `IDF_TARGET` is read from `idf_target.txt` so it must not be set by hand.

## `board.yaml` schema reference

Everything lives under the top-level `board:` key. bspgen rejects any key it
does not recognise — a typo like `main_task_stac:` is a hard error, not a
silent no-op — so the set below is exhaustive. A peripheral is enabled purely by
the **presence** of its section; there is no `enabled: true` flag (the one
exception is `wifi`, which is opt-in by value).

### Identity and toolchain

| Key | Type | Notes |
| --- | --- | --- |
| `name` | string | Board identifier; must match the directory name, no spaces. **Required.** |
| `cpu` | string | `esp32`, `esp32s2`, `esp32s3`, `esp32c3`, `esp32c6`, `esp32p4`, … **Required.** |
| `arch` | string | e.g. `xtensa-esp32s3` or `riscv32`; read by `dbt`'s toolchain plugin. |
| `sdk` | string | e.g. `esp-idf`; selects the toolchain plugin. |
| `qemu` | bool | Enable the QEMU smoke target (Xtensa CPUs only). |

### Memory, flash and boot

| Key | Type | Notes |
| --- | --- | --- |
| `flash_size_mb` | int | Drives the generated partition table. |
| `psram_size_mb` | int | `0` if none; bspgen emits `CONFIG_SPIRAM=n` when absent. |
| `psram_type` | string | `opi` or `qspi` on an ESP32-S3, `hex` on an ESP32-P4 (its only mode and its default, 200 MHz); the other pairings are refused. Ignored when `psram_size_mb: 0`. |
| `chip_rev_min` | string | ESP32-P4 only: the oldest silicon revision the firmware accepts, `"0.0"`, `"0.1"`, `"1.0"`, `"3.0"` or `"3.1"`. Left out, ESP-IDF's default (v3.1) applies and an older chip refuses to boot before any DuneOS line prints; read the revision from `esptool chip-id` and set it. |
| `sysbin_size_kb` | int | The sysbin partition's size in KiB, a multiple of 4, at least 1024 (the default). A board that ships a companion chip's firmware image in flash raises it; userdata gives the room back to flash size, and keeps at least 1 MiB. |
| `psram_app_exec` | bool | `true` runs app code from PSRAM instead of the internal IRAM exec pool (ESP32-S3 with PSRAM only, default `false`): frees the 64 KiB pool, slows code larger than the instruction cache and stalls on flash writes, so a board opts in only after testing it on the hardware ([ADR 057](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/057-app-code-in-psram.md)). |
| `psram_kernel_exec` | string | `flash` or `psram` (OPI only, default `psram`); `flash` runs the kernel from the flash cache instead of copying code into PSRAM. |
| `main_task_stack` | int | Bytes for `main_task` on this board, a multiple of 4. A **per-board measurement**, never a project default — see [ADR 040](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/040-config-layering.md). |
| `flash_mode` | string | `quad` or `octal` (ESP32-S3 only): how the flash chip is wired. `quad` leaves the octal flash driver out of the kernel and returns about 2.8 KB of internal RAM; `octal` selects octal flash. Leave it out when unsure: the driver stays. See [Internal RAM](internal-ram.md). |
| `flash_driver` | string | `rom` or `idf` (ESP32-S3 only, quad or dual flash). `rom` runs the SPI flash driver from the chip ROM; omitted keeps ESP-IDF's. See [Internal RAM](internal-ram.md). |
| `dcache_kb` | int | `16`, `32` or `64` (ESP32-S3 only): the data cache size. Omitted keeps ESP-IDF's default. See [Internal RAM](internal-ram.md). |
| `flash_read`, `flash_mhz` | string, int | How fast the flash is read. See [Speed and size](#speed-and-size). |
| `optimize`, `asserts` | string | How the kernel is compiled. See [Speed and size](#speed-and-size). |
| `wifi_min_free_internal` | int | Internal RAM, in bytes, below which the WiFi driver refuses to start. A **per-board measurement** (the board's first driver init and lwIP start plus a margin); omit it and the driver keeps 56320 B. Needs `wifi`. |
| `console` | string | `none`, `uart`, or `usb_jtag`. `none` disables the ESP-IDF early console (logs still go to USB CDC at runtime). |
| `pwr_enable_pin` | int | GPIO enabling a switched peripheral 3V3 rail, raised at boot (T-Embed: CC1101, WS2812, IR, speaker amp). |
| `recovery_pin` | mapping | `pin:` + `active_low:` — hold at power-on to boot `/init.yaml.safe`. |
| `hold_low_pins` | list of int | GPIOs the kernel drives low, as outputs, right after the early console and before the file systems or any bus comes up. For a pin that feeds an amplifier: undriven, it picks up bus noise as clicks and beeps (the M5Stack Core's GPIO25). Accepted on `cpu: esp32` only. Refused: an empty list, a duplicate, a pin another section claims, a pin outside 0..33, a flash pin (6..11) and a strapping pin (0, 2, 5, 12, 15). A later `gpioget -c gpiochip0 <pin>` makes the pin an input again and releases the hold. |

### Speed and size

Most of the kernel runs from flash, through a cache: how fast the flash is read decides how fast a system call is. Four optional keys, for the boards built with ESP-IDF; without a key the board keeps ESP-IDF's default.

| Key | Values | What it does | Price |
| --- | --- | --- | --- |
| `flash_read` | `dio` (default), `qio` | reads the flash on two or four data lines | no RAM; the chip and the board must have the four lines wired |
| `flash_mhz` | `40` (default of the ESP32), `80` (default of the others) | the flash clock | no RAM; the wiring must follow |
| `optimize` | `debug` (default), `size`, `speed` | compiles the kernel with `-Og`, `-Os` or `-O2` | `size` and `speed` take larger stack frames: measure `main_task_stack` again |
| `asserts` | `full` (default), `short`, `off` | what a failed check of the kernel does | see below |

On an ESP32 at 160 MHz, `qio` at 80 MHz makes a socket `recv` 2.2 times faster than `dio` at 40. `size` with `short` makes the image about 15 % smaller, gives back IRAM and heap, and is a little faster again.

A flash chip that refuses four lines is read on two by the bootloader. Nothing catches a clock the wiring cannot follow: the board does not start, and a corrected kernel is flashed from the ROM's download mode. Know how to enter that mode on the board before trying.

With `short`, a failed check still stops and restarts the board, and the log gives an address where `full` gives the file, the line and the condition. The kernel's ELF (`build-<board>/duneos.elf`) turns the address into a line, so keep the one of each image you give away; a [release](release.md) carries it. `off` removes the checks: the kernel runs on after a fault and may write anywhere, so no board of the tree uses it.

`duneos-bspgen.py` refuses a value the chip cannot take, and a raw `kconfig:` entry for the same options.

### Buses

Each bus is a list; one I²C bus **must** carry `id: 0` (the kernel I²C stack is
single-bus and names `/dev/i2c-0` literally).

| Section | Key fields |
| --- | --- |
| `uart` | `id`, `tx_pin`, `rx_pin`, `default_baud`, `pin_group`. Exposed as `/dev/uartN`. `default_baud` is the rate the port boots at; a program changes it at run time with `tcsetattr` and the change lasts until reboot, except on a port in a pin group, which returns to `default_baud` at each fresh open. |
| `i2c` | `id`, `sda_pin`, `scl_pin`, `freq_hz`, `pin_group`. Enables `CONFIG_DUNEOS_DRV_I2C`. |
| `spi` | `id` (2=SPI2_HOST, 3=SPI3_HOST), `mosi_pin`, `miso_pin`, `clk_pin`, `cs_pin`, `max_freq_hz`, `role`. `role: raw` makes the bus available to userspace drivers: each device the board declares on it with a chip-select (`lora:` with `spi_id` and `cs_pin`, and a `display:` the kernel does not drive) becomes one node, `/dev/spidev<B>.<C>`, where `B` counts the raw buses from 1 in declaration order and `C` ranks the devices on that bus by ascending chip-select. Two devices on one chip-select are refused. A raw bus with no declared device gets no node. `role: master` is kernel-internal (e.g. the SD card). |

#### A port that is a UART or an I2C bus: pin groups

A connector whose two pins are a UART for one app and an I2C bus for another is declared once as a group. `pin_groups` maps a group name to its properties, and each member names it with `pin_group`:

```yaml
pin_groups:
  grove:
    idle_pull: none        # none (default), up or down

uart:
  - { id: 1, tx_pin: 2, rx_pin: 1, default_baud: 256000, pin_group: grove }
i2c:
  - { id: 0, sda_pin: 2, scl_pin: 1, freq_hz: 400000, pin_group: grove }
```

Both nodes, `/dev/uart1` and `/dev/i2c-0`, exist from boot, and neither takes the pins until an app opens it. The first open sets the pins up with the baud rate or frequency from the board file; the last close hands them back, as inputs with `idle_pull`. While one function is open, an open of the other fails with `EBUSY` and one line in `klog` names the group, the node asked for and the node that holds it. Several opens of the same node, from one app or several, share it. Killing an app closes what it opened, so a kill frees the port. A UART opened again starts with the board file's settings, not the ones the last user set with `tcsetattr`.

`/dev/logic0`, the bus sniffer, may look at a group beside its I2C function: the pull-up it puts on a channel matches an idle I2C line. Beside the UART it is refused, both ways, because the pull-up would cut the UART's TX.

bspgen refuses:

- a `pin_group` naming a group `pin_groups` does not declare, and a group with fewer than two members;
- `pin_group` on any section but `uart` and `i2c`, on a console UART (id 0), or on an I2C bus that the kernel itself uses (`audio.codec.i2c_id`, a `gpio_expanders` entry);
- a group pin that another section claims, and two `uart` or `i2c` entries on one pin that do not name the same group;
- an `idle_pull` other than `none`, `up` or `down`.

A service in `init.yaml` that opens a group's node holds the group for as long as it runs, so the other function is unavailable until that service stops. Leave such a service out of the board's boot list.

#### A plain ESP32: put the SPI bus on the host whose IOMUX pins you use

On the plain ESP32 the VSPI pins (GPIO18 clock, 19 MISO, 23 MOSI) belong to `id: 3`.
Declared on `id: 2`, the same pins go through the GPIO matrix, which refuses 40 MHz
with MISO: the first device added to the bus fails with `ESP_ERR_NOT_SUPPORTED`. A failed
add also costs one of the host's three chip-select slots, so after three failures every
later add returns `ESP_ERR_NO_MEM`. Pick the host from the pins, and keep a bus that
carries a display and an SD card on one host.

### Storage

| Key | Type | Notes |
| --- | --- | --- |
| `sd_card` | mapping | `interface: spi` (the default), `spi_id:` (references a `spi[].id`), `cd_pin:` (`-1` if none), optional `freq_khz:` (20000 default, or 40000: the SD host clock, which is not the bus's `max_freq_hz`). `interface: sdmmc` (cpu `esp32p4` only) replaces `spi_id` with `slot:` (0 or 1), `width:` (1 or 4), `clk_pin:`, `cmd_pin:`, `d0_pin:` (and `d1_pin:`..`d3_pin:` at width 4), and `ldo_chan:` (1..4) with `ldo_mv: 3300` when the card is powered from an on-chip LDO channel; bspgen refuses a missing or repeated pin, a width other than 1 or 4, an SPI key, and `has_sd: false` beside the section. Any other section's `cs_pin` declared on the SD's SPI host (the display's host included, in either declaration form) is driven high before the SD mount. |
| `has_sd` | bool | Default `true`; set `false` on boards with no card slot, or whose slot the kernel cannot drive yet (the kernel mounts a card over SPI only, so an SDMMC slot declares `has_sd: false`). The system image of a board with a display and `has_sd: false` carries the launcher's icons, which a card holds otherwise. |

### USB

| Key | Type | Notes |
| --- | --- | --- |
| `usb.mode` | string | `otg` (TinyUSB owns the connector), `jtag` (USB-Serial/JTAG console only). |
| `usb.vid`, `usb.pid` | int | The identifiers of the running board; the S3 boards use `0x303A` / `0x4DAE`, which `dbt` selects on. |
| `usb.mtp` | mapping | `backend: sd` serves `/sd` over MTP. `usb.msc` replaces it and is exclusive. |
| `usb.cdc` | mapping | `enabled: true` adds the serial port the `usb_shell` uses. |
| `usb.otg_port` | mapping | ESP32-P4 only, and required by `usb.mode: otg` there: `speed: full` and `phy: 0`, each cited. The P4 has two full-speed PHYs (PHY 0 on GPIO24/25, PHY 1 on GPIO26/27) and a high-speed controller; USB-Serial/JTAG is on PHY 0 by default, so the board must say which port its connector is. bspgen refuses any other value, the key on another cpu, `mode: otg` without it, and another section that claims GPIO24 or GPIO25. It emits `DUNEOS_USB_OTG_PHY` and puts the CDC bulk transfer at one packet. |

A board with `usb.otg_port` shares its connector between the OTG controller and the chip's USB-Serial/JTAG unit: the kernel takes PHY 0 for TinyUSB and gives it back before every restart ([USB MTP](usb-mtp.md)). It keeps `console: none` and starts both `usb_shell` (`restart: always`) and `jtag_shell` in its profile.

### Capability facts in `/board.info`

Four keys of the kernel's `/board.info` come straight from board.yaml, with no
extra field to write:

| `/board.info` key | board.yaml | `board_config.h` |
| --- | --- | --- |
| `sd_slot` | `has_sd` (default `true`) | `DUNEOS_HAS_SD` |
| `battery` | a `battery:` section of any type | `DUNEOS_HAS_BATTERY` |
| `wifi` | `wifi: true` | `DUNEOS_HAS_WIFI` |
| `backlight` | `display:` with `bl_pin` >= 0 | `DUNEOS_HAS_BACKLIGHT` |

The app-side `<duneos/board.h>` also carries `DUNEOS_HAS_PSRAM` (`psram_size_mb` above 0): the
resident shells build as a thin line runner on a board with PSRAM and keep the whole interpreter
on one without.

### Display and input

| Section | Key fields |
| --- | --- |
| `display` | `driver` (`st7789`, `ili9341`, …), `width`, `height`, `spi_id`/`spi_host`, `cs_pin`, `dc_pin`, `rst_pin`, `bl_pin`, `backlight` (`mode: pwm\|pulse\|switch`, `active_low`, `pwm_freq_hz`: see below), `freq_hz`, `rotation`, `madctl`, `invert`, `col_offset`, `row_offset`, `corner_radius` (pixels, for a panel with rounded corners: the title and bottom bars then keep their text clear of them). `invert` (bool, default `true`) is the panel's colour inversion: the ST7789 IPS panels need it on, the M5Stack Core's ILI9342C shows a negative image with it, so that board says `invert: false` and the driver sends INVOFF after the init sequence. A non-bool value is refused, and so is `invert` on a MIPI-DSI display. On PSRAM boards a kernel `/dev/fb0` driver is built; without PSRAM the panel is driven from userspace over its `/dev/spidev<B>.<C>` node. A MIPI-DSI panel (ESP32-P4 only, needs PSRAM) says `bus: mipi_dsi`, `driver: st7701s` and: `panel_width`/`panel_height` (the panel's native size), `width`/`height` (the size of `/dev/fb0` after `rotation`), `rotation` (clockwise quarter turns, 0..3, the one place the panel-to-screen transform is declared; 0 needs no rotating copy (the DPI buffers are flipped on vsync), any other value costs one), `lanes` (1 or 2), `lane_rate_mbps`, `dpi_clock_hz`, the six `hsync_*`/`vsync_*` porch and pulse values, `phy_ldo_channel` and `phy_ldo_mv`, `rst_pin`, `bl_pin`, `backlight`. bspgen refuses an unknown key, a lane count outside 1..2, a missing LDO value, a rotation outside 0..3, and a `width` x `height` that is not the panel turned by `rotation`; the touch controller maps its coordinates through the same `rotation`. |

| `keyboard_matrix` | `type` (`ioMatrix`), `row_select_pins`, `col_pins`, `matrix_rows`, `matrix_cols`. Scanned by the userspace `kb_iomatrix` daemon. |
| `keyboard` | `i2c_id`, `i2c_addr` — for an I²C keyboard controller. |
| `buttons` | list of `pin`, `active_low`, `pull_up`, `intent` (the portable meaning, e.g. `VALIDATE`/`BACK`; the key code it injects is derived — see [ADR 042](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/042-input-intents-in-the-sdk.md)), and optionally `intent_long` with `long_ms` (the intent of a long press). The kernel arms each pin on an interrupt with a 10 ms debounce; `active_low` (default true) selects the pressed level and the pull follows it. `pull_up` (bool, default `true`) says whether the kernel enables the pin's internal pull; `pull_up: false` is for an input-only pad with an external pull-up (the plain ESP32's GPIO34..39 have no internal one). A non-bool value is refused. `pin: boot` is the BOOT key of an RP2350, no GPIO: the kernel looks at it every 15 ms and sends a short press (`intent`), a long one (`intent_long`) and two in a row (`intent_double`) as three keys. |
| `encoder` | `a_pin`, `b_pin`, `axis`, `reversed`, `counts_per_detent`, `counts_per_step`, `glitch_filter_ns`. Enables `CONFIG_DUNEOS_DRV_INPUT_ENCODER`. |
| `touch` | `type` (`ft6236`, which is also the FT6336, or `cst3530`), `i2c_id`, `int_pin`, and `rst_pin` where the reset line is wired. Emits `BTN_TOUCH`, `ABS_X` and `ABS_Y` in screen pixels, turned with `display.rotation`. On an I²C bus other than 0 the driver owns the bus and there is no `/dev/i2c-<N>` for it. Apps get `DUNEOS_HAVE_TOUCH`. |
| `logic` | bare key, no value — presence enables the `/dev/logic0` bus sniffer (ADR 020). |

Any input section builds `CONFIG_DUNEOS_DRV_INPUT` and feeds
`/dev/input/event0`.

`display.backlight` ([ADR 056](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/056-backlight-brightness.md))
needs `bl_pin >= 0` and picks how `/sys/class/backlight/backlight0` drives the line. Omitted it means `mode: switch`,
active-high: an on/off line.

| Key | Meaning |
| --- | --- |
| `mode` | `pwm`: LEDC duty on the pin (the CardPuter). `pulse`: an AW9364-class driver that steps 16 levels by counting pulses on its enable pin (the T-Embed). `switch`: on/off only, `max_brightness` reads 1. |
| `active_low` | `true` when a low level lights the panel. Default `false`. |
| `pwm_freq_hz` | `mode: pwm` only, 100-20000, default 1000. Lower it if the screen whines. |

bspgen refuses an unknown key, an unknown mode, a non-bool `active_low`, an out-of-range or misplaced
`pwm_freq_hz` and a `backlight:` block without a `bl_pin`. It emits `DUNEOS_DISPLAY_BL_MODE_*`,
`DUNEOS_DISPLAY_BL_ACTIVE_LOW` and `DUNEOS_DISPLAY_BL_PWM_FREQ_HZ` into the kernel's `board_config.h`
and `CONFIG_DUNEOS_DRV_BACKLIGHT=y` into `sdkconfig.board`; apps get no macro and ask the node at run time.

### Audio

`audio` has three blocks. `speaker` (`type: i2s`, `bclk_pin`, `ws_pin`, `dout_pin`, `chip`) enables
`/dev/dsp` playback. A PDM `mic` (`type: pdm`, `clk_pin`, `data_pin`) is validated and not served yet.

A board whose speaker and mic sit behind a codec adds all of these together:

| Key | Meaning |
| --- | --- |
| `speaker.mclk_pin` | The master clock the kernel sends to the codec (256 x the sample rate). |
| `speaker.pa_pin`, `speaker.pa_active` | The power-amplifier enable and its polarity, `high` (default) or `low`. The kernel raises it only while a stream plays. |
| `mic` | `type: codec`, `din_pin` (the codec's data out), `chip`. No clock pins: the mic uses the speaker's. It enables `open("/dev/dsp", O_RDONLY)` capture. |
| `codec` | `chip` (`es8311`), `i2c_id` (0: the kernel I2C stack has one bus, and the board must declare it) and `addr` (7-bit, 0x08..0x77). |

bspgen refuses a codec on a bus the board does not declare, an address out of range, an unknown chip, a
codec mic without a codec or with its own clock pins, a PDM mic with `din_pin`, an `mclk_pin` or `pa_pin`
without a codec, and any audio pin another section owns. It emits `DUNEOS_AUDIO_MCLK_PIN`,
`DUNEOS_AUDIO_PA_PIN`, `DUNEOS_AUDIO_PA_ACTIVE_HIGH`, `DUNEOS_AUDIO_DIN_PIN` and the
`DUNEOS_AUDIO_CODEC_*` facts into the kernel's `board_config.h`, plus `CONFIG_DUNEOS_DRV_I2S_CODEC=y`,
only for a board that declares them. Apps still see `requires: {audio: i2s}` and `DUNEOS_AUDIO_DEV`.

### Power

| Section | Key fields |
| --- | --- |
| `battery` | `type` (`adc_simple`, `bq27220`, `max17043`, `ip5306`, `axp202`, …). For `adc_simple`: `adc_unit`, `adc_channel`, `vdiv_factor`, `full_mv`, `empty_mv`, `chrg_gpio`. I²C/SPI fuel gauges carry `i2c_id`, `gauge_addr`, `design_capacity_mah`, `taper_current_ma` and are served by the userspace `battery_daemon` — no kernel driver. |
| `pmic` | `type` (`axp202`), `i2c_id` (0), `irq_pin`: exactly these. The kernel switches the panel's supply with the screen and reads the power key as a button (BACK, MENU when held). It writes nothing else in the chip, and apps can only read it through `/dev/i2c-0`. |
| `power` | `screen_off_s`: seconds without input before the screen turns off, 0 disables it. Optional; a board without the key has no screen policy. Needs `display:` and an input source when above 0, unknown sub-keys are refused. Emits `DUNEOS_POWER_SCREEN_OFF_S`; apps can change it at runtime with `INPUT_SET_SCREEN_OFF_S` ([ADR 051](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/051-screen-idle-policy.md)). `wake_pin`: `{pin, active_low}`, the RTC GPIO that wakes the board from deep sleep ([ADR 067](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/067-wake-locks-and-deep-sleep.md)). A board without it cannot deep-sleep (`power sleep` answers `ENOTSUP`); bspgen refuses a pin that is not an RTC GPIO of the chip (0-21 on the ESP32-S3) and emits `DUNEOS_POWER_WAKE_PIN` and `DUNEOS_POWER_WAKE_ACTIVE_LOW`. Use a real button, never a pin the keyboard matrix scans. If the pin is also the `recovery_pin` nothing else is needed: the boot skips the recovery check after a deep-sleep wake. |
| `charger` | `type` (e.g. `bq25896`), `i2c_id`, `addr`, `charge_voltage_mv`, `charge_current_ma`, `termination_current_ma`. |

The IP5306 power chip of the M5Stack Core has no voltage readout: it reports the charge in
quarters and whether it is charging, so the battery shows 0, 25, 50, 75 or 100 %.

```yaml
battery:
  type: ip5306
  i2c_id: 0
  gauge_addr: 0x75
```

### Sensors

| Section | Key fields |
| --- | --- |
| `imu` | `type` (`mpu9250` today), `i2c_id` (a declared I²C bus), `addr` (7-bit, `0x08..0x77`), and optionally `axes`. A board fact for SDK libraries: bspgen emits nothing into the kernel, and an app that declares `capabilities: [imu]` gets `DUNEOS_IMU_DRIVER`, `DUNEOS_IMU_I2C_DEV` and `DUNEOS_IMU_ADDR` in `<duneos/board.h>`, with `sensor/imu.c` and `sensor/lib<type>.c` linked (the app lists `$SDK/i2c/smbus.c` itself). `axes` maps each board axis to the chip axis it reads, signed: `axes: { x: "-z", y: "+x", z: "+y" }`. It must be a permutation of x/y/z, each chip axis used once; `DUNEOS_IMU_AXES_INIT` (the chip axis index and sign of X, Y and Z) is emitted only when it is declared, and without it the board frame is the chip frame. Measure it with the board laid flat (the axis that reads +1 g is the board's Z) and by tilting it. Unknown sub-keys, a missing or unknown `type`, an undeclared `i2c_id`, an out-of-range `addr` and an `axes` map that is not a signed permutation (named by field, e.g. `imu.axes.y`) are refused. |

### Radios and tags

Networking is generated; the sub-GHz and NFC blocks are **declared but not
modelled** by any generator yet — the apps that use them read the pins from the
generated header and drive the chip in userspace.

| Section | Key fields |
| --- | --- |
| `wifi` | opt-in. `wifi: true` builds `CONFIG_DUNEOS_DRV_WIFI` on the chip's own radio. A mapping (`transport: esp_hosted_sdio`, `companion: esp32c6`, `slot`, `width`, `clk_khz` or `freq_khz`, the six data pins and `reset_pin`) declares a radio on a companion chip behind the SDMMC controller's slot 1 (ESP32-P4 only): scan, join and the IP stack work, the access-point mode and raw frames answer `-ENOTSUP`. The companion shares the controller with the SD card. Absence leaves the radio off. |
| `network` | list of Ethernet interfaces: `type` (`lan8720`, `ksz8081`, `rtl8201`, `ip101`), `phy_addr`, `phy_mdc_pin`, `phy_mdio_pin`, `clk_mode`, `interface: rmii`. Builds `CONFIG_DUNEOS_DRV_ETH` (plain ESP32 only). `clk_mode` says who makes the 50 MHz clock: `ETH_CLOCK_GPIO0_IN` (an oscillator or the PHY, on GPIO0), `ETH_CLOCK_GPIO16_OUT` or `ETH_CLOCK_GPIO17_OUT` (the ESP32, inverted on GPIO17). On a new board choose `GPIO0_IN`: the ESP32's own clock is unstable while WiFi runs (Espressif's errata for the ESP32, item 3.22, every revision). Any PHY with the standard registers works; the four names differ only in what the driver does beyond them, today for the LAN87xx family alone. |
| `lora` | sub-GHz radio (e.g. `cc1101`): `spi_id`, `cs_pin`, `gdo0_pin`, `gdo2_pin`, `sw1_pin`, `sw2_pin`, `pwr_enable_pin`. Note: CC1101 is sub-GHz, not LoRa. |
| `rfid` | NFC reader (e.g. `pn532`): `i2c_id`, `irq_pin`, `reset_pin`, `addr`. |

### LEDs and escape hatch

| Section | Key fields |
| --- | --- |
| `leds` | list of `id` (unique), `pin`, `type` (`gpio`, `ws2812` or `sk6812`), `active_high` (a plain LED's polarity; a strip has none, so `false` on a strip is refused), and for a strip `size` (1 to 512 pixels, default 1), `order` (the wire order of the colours: `grb` by default, or `rgb`, `brg`, `rbg`, `gbr`, `bgr`), `max_brightness` (1 to 255, default 255) and `max_ma` (the current budget in milliamps, 1 to 65535, default 100). Each strip entry gives the board a `/dev/ledstrip<N>` node, numbered in declaration order, up to four strips. The strip's data pin must not be claimed by another section. A strip may also list `segments:` (up to 8, each `name` `[a-z][a-z0-9_]*`, `start`, `len`, `reverse`; segments stay inside `size` and do not overlap): a board fact for apps, which get `DUNEOS_LEDSTRIP_SEG_<NAME>_START`, `_LEN` and `_REVERSE`; the kernel ignores them. RGBW chips are not supported. A strip that circles the encoder adds `ring: {around: encoder, offset: 0, direction: cw}` (`offset` is the pixel under the zero detent, `direction` the way the pixels count; `cw` or `ccw`; one ring per encoder, at most 16 pixels), which turns on the kernel's input feedback. See [LED strips and colour maths](../../sdk/led/README.md). |
| `gpio_expanders` | list of `type` (`sx1509`, `pcf8574`, `mcp23017`), `i2c_addr`, `i2c_id`, `pins`, `direction` (`input`/`output`). |
| `kconfig` | list of raw `CONFIG_*=...` lines, emitted verbatim. The untyped escape hatch for Kconfig bspgen does not model — prefer a typed key (e.g. `main_task_stack`) when one exists, since only those are validated. |

## Selecting the active board

The build selects a board from `.duneos_board`, a gitignored one-line file at
the repo root that each developer sets:

```bash
echo m5stack-cardputer > .duneos_board
```

`CMakeLists.txt` always reads this file; a `-DDUNEOS_BOARD=` on the CMake command
line is **ignored**. (In VS Code, keep `idf.cmakeAdditionalArgs` empty — a
`-DDUNEOS_BOARD=` there is silently overridden.) `dbt flash kernel` builds each
board in its own `build-<board>/` with its own `sdkconfig`, so switching boards
needs no clean; only a raw `idf.py` (or the VS Code extension) in `build/` still
needs `idf.py fullclean`.

## New board, start to finish

1. Create `boards/<name>/board.yaml` and describe the hardware.
2. Run `python tools/duneos-bspgen.py boards/<name>/board.yaml`.
3. `echo <name> > .duneos_board` (no clean needed with `dbt`).
4. Write `boards/<name>/init.yaml` with the boot services the board starts.
5. Build and flash — see [Build and flash](build-and-flash.md).

If the board uses an architecture that does not exist yet, see
[Adding an architecture](adding-an-architecture.md) first.
