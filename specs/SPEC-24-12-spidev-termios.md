Status: PROPOSED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/drv_spi.c, kernel/duneos_kernel/src/drivers/drv_uart.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c, kernel/duneos_kernel/include/duneos/spi_ioctl.h, kernel/duneos_kernel/include/duneos/spidev.h, kernel/duneos_kernel/include/duneos/termios*.h, kernel/duneos_kernel/include/sys/termios.h, kernel/duneos_kernel/include/duneos/hal_spi.h, kernel/duneos_kernel/include/duneos/hal_uart.h, kernel/duneos_kernel/include/duneos/input_ioctl.h, kernel/duneos_kernel/include/duneos/fb_ioctl.h, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_spi.c, arch/xtensa_esp32s3/hal/hal_uart.c, libdune/src/**, sdk/display/libst7789.c, sdk/radio/**, sdk/sensor/libld2450.c, sdk/sensor/include/duneos/ld2450.h, apps/user/subghz_scan/**, apps/user/subghz_replay/**, apps/user/uart_echo/**, boards/*/board.yaml, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/board_facts.py, tools/dbt/magic.py, tools/dbt/posix_profile.yaml, tools/dbt/posix_probe.json, tools/dbt/tests/**, tests/host/**, docs/adr/019-linux-device-interface-semantics.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/adr/README.md, docs/dev/**, docs/user/**, ROADMAP.md, CLAUDE.md, CHANGELOG.md
Depends on: none (sequencing note: the VFS-NATIVE-01 stages still in flight touch devfs, not these drivers; see Risks)
Priority: 2
Delivered when: on the M5Stack CardPuter and the LilyGO T-Embed CC1101, each flashed from the PR branch, the board checks AC22-AC25 pass and are recorded in the PR and in ROADMAP.md §6 "Pending board runs". AC22 and AC25 need the owner (eyes on the panel, a jumper wire on the Grove port). AC23/AC24 need the owner to launch the apps and read the screen when the result is not in klog.

# SPEC — 24-12-spidev-termios: SPI to spidev, UART to termios, evdev/fbdev drift review (Phase 24.12)

## Context

ADR 019 (`docs/adr/019-linux-device-interface-semantics.md`) decides that app-facing `/dev` interfaces copy Linux structs, ioctl numbers and transfer models. I2C and GPIO events are done. SPI, UART and the input/fb review are the three open items (`ROADMAP.md:384-386`). They moved to the "Finished Xtensa product" milestone, item 5 (`ROADMAP.md:2010-2015`), because "app-facing contracts must break before a public `.dap` catalogue exists".

**SPI today.**
- `/dev/spi-N` is one node per raw bus. It has a homemade ioctl set (`kernel/duneos_kernel/include/duneos/spi_ioctl.h:27-36`): `SPI_SET_MODE` 0x01, `SPI_SET_SPEED` 0x02, `SPI_SET_CS` 0x03 (a raw GPIO number) and `SPI_TRANSFER` 0x04 with `spi_xfer_t {tx_buf, rx_buf, len}`.
- `drv_spi.c` keeps a pool of up to 8 ESP-IDF devices per bus, keyed by CS pin and refcounted (`drv_spi.c:40-61`, `:153-192`). Mode and speed are last-writer-wins on the shared entry (`:33-34`).
- Defaults are mode 0 and 1 MHz (`:65-66`). The node name buffer is 8 bytes (`:52`). The bus max transfer is 4096 B (`:300`).
- Neither the transfer nor `write`/`read` validates app pointers (`:225-253`). The kernel has `duneos_supervisor_check_app_writable_ptr` (`supervisor.c:2730`).
- In-tree users:
  - `sdk/display/libst7789.c:48-59` opens `/dev/spi-<DUNEOS_DISPLAY_DEV_INDEX>`, sets mode, speed and CS, then uses `write()` in 2048 B chunks (`:82-94`).
  - `sdk/radio/libcc1101.c:367-372` uses `SPI_TRANSFER`, and `:393-413` sets mode, speed and CS. Callers are `apps/user/subghz_scan` and `apps/user/subghz_replay`.
  - The host test `tests/host/test_cc1101.c` builds against `spi_ioctl.h` (`tests/host/Makefile:444-450`).
- Generated macros: `DUNEOS_DISPLAY_DEV_INDEX` (`tools/dbt/boardgen.py:64-67`, `tools/duneos-bspgen.py:797`) and `DUNEOS_RADIO_SPI_DEV "/dev/spi-N"` (`boardgen.py:326-328`).
- Boards:
  - CardPuter: display on raw bus id 3, CS 37 (`boards/m5stack-cardputer/board.yaml:84-90`, `:145-146`).
  - T-Embed: one shared bus id 2 for SD (kernel), panel (kernel `/dev/fb0`) and CC1101 (`lora:` `spi_id: 2`, `cs_pin: 12`, `boards/lilygo-t-embed-cc1101/board.yaml:79-86`, `:152-155`).
  - The DevKitC raw bus has `cs_pin: -1` and relies on `SPI_SET_CS` per transfer (`boards/esp32s3-devkitc/board.yaml:30`).
- Permission row: `fs_perm.c:70` maps `spi-<N>` to the SPI bit.

**UART today.**
- `drv_uart.c` has no ioctl. Each port's rate is the build-time `DUNEOS_UARTn_BAUD` (`drv_uart.c:47-54`, `:70-77`), from `board.yaml` `default_baud`.
- The HAL fixes 8N1 with no flow control (`hal_uart.c:26-33`). `hal_uart.h` has no reconfiguration entry point.
- A read returns 0 after 100 ms of silence (`hal_uart.c:84-90`). ADR 060's DEVREAD-01 addendum relies on this bound so a UART reader reaches a stop safe point.
- Nodes:
  - CardPuter `/dev/uart1` at 256000, the LD2450 radar link (`board.yaml:67-70`).
  - T-Embed `/dev/uart0` at 115200 on GPIO43/44 (`board.yaml:68-72`), registered with `use_as_console = true` (`drv_uart.c:53`).
  - `/dev/ttyUSB0`, the TinyUSB CDC (`drv_usb_cdc.c:214`). On it the rate is only the host's line-coding value.
- Users: `apps/user/radar` via `sdk/sensor/libld2450.c:110-112` (relies on the board default rate), `apps/user/uart_echo`, `apps/system/uart_shell`, the QEMU payloads (`/dev/uart0`), `usb_shell` and `nfc_bridge` (`/dev/ttyUSB0`).
- No termios exists anywhere. `<termios.h>` from PicoLibc includes `<sys/termios.h>`, which PicoLibc does not ship. Apps get only `-isystem <picolibc>/include` (`tools/dbt/toolchain/esp_idf.py:118-142`), so `#include <termios.h>` does not compile in an app today. ESP-IDF's own `esp_libc/platform_include/sys/termios.h` uses non-Linux values (`B115200` = 17, `BOTHER` = 1<<10) and is on the kernel's include path.
- The POSIX inventory lists `isatty` as absent and no termios name at all. termios is POSIX_DEVICE_SPECIFIC, which is not in PSE51/PSE52 (`tools/dbt/posix_profile.yaml:11-24`).

**ioctl numbers.**
- The devfs callback takes `int cmd` (`dev_driver.h:53`, `vfs_backend.h:50`, `vfs_dev.c:213-219`). The exported `ioctl` takes `unsigned long` and passes the 32-bit pattern through (`api.c:358`, `libdune_fs.c:103-110`).
- LIRC chose to drop the `_IOC` direction and size bits (`lirc_ioctl.h:29-32`). I2C kept Linux's small numbers (`i2c_ioctl.h:57-58`).
- `SPI_IOC_MESSAGE(n)` carries `n` in the `_IOC` size field, so spidev needs the full encoding.

**evdev / fbdev drift.** The concrete gaps against `<linux/input.h>` and `<linux/fb.h>`, from `input_ioctl.h` and `fb_ioctl.h`:

| # | Gap | Today | Linux |
| --- | --- | --- | --- |
| E1 | Event struct layout | `input_event_t {uint32_t time_ms; uint8_t type; uint16_t code; int32_t value}` | `struct input_event {struct timeval time; __u16 type; __u16 code; __s32 value}` |
| E2 | Key code namespace | ASCII plus private `KEY_*` with Linux names but other values (`KEY_ENTER` 0x0d, `KEY_UP` 0x84, `KEY_FN` 0xff). A ported Linux program compiles and silently misreads keys. | `KEY_ENTER` 28, `KEY_UP` 103 |
| E3 | Frame delimiting | no `EV_SYN`/`SYN_REPORT` | every report ends with `SYN_REPORT` |
| E4 | Capability queries | `INPUT_GET_TOPOLOGY` (DuneOS intents, ADR 042) only | `EVIOCGNAME`, `EVIOCGBIT`, `EVIOCGID`, `EVIOCGRAB` |
| E5 | ioctl encoding | bare 0x01-0x04 | `_IOC('E', …)` |
| E6 | Injection | `INPUT_INJECT_EVENT` on event0 itself | a separate `/dev/uinput` (the uinput item is already "disputed", CLAUDE.md) |
| E7 | Node topology | one merged `/dev/input/event0` | one node per input device |
| E8 | Power knob on the input node | `INPUT_GET/SET_SCREEN_OFF_S` (ADR 051) | no equivalent |
| E9 | Matches | `EV_KEY`/`EV_REL`/`EV_ABS` = 1/2/3, `REL_WHEEL` = 8, `ABS_X`/`ABS_Y`/`ABS_PRESSURE` = 0/1/24, `INPUT_VAL_REPEAT` = 2 | same |
| F1 | Screen info | `FB_GET_INFO` → `fb_info_t {width, height, bpp, stride}` | `FBIOGET_VSCREENINFO`/`FBIOGET_FSCREENINFO` |
| F2 | Pixel addressing | write cursor + `FB_SET_POS`; no `mmap`, no `lseek` | `mmap`, or `write` + `lseek` |
| F3 | Scan-out | explicit `FB_FLUSH`/`FB_FLUSH_RECT` (SPI panel, not memory-mapped) | implicit scan-out (deferred I/O / damage in DRM) |
| F4 | Availability | `/dev/fb0` only on PSRAM boards; the CardPuter draws from userspace (ADR 058) | — |
| F5 | ioctl encoding | bare 0x01-0x04 | `FBIOGET_*` 0x46xx |
| F6 | Pixel format | host-endian RGB565 | same as Linux RGB565 |

## Scope

1. **spidev.**
   - A new header `duneos/spidev.h` replaces `spi_ioctl.h`. It holds `struct spi_ioc_transfer` in Linux's 32-byte layout, the `_IOC` macros, and `SPI_IOC_MESSAGE(n)`, `SPI_IOC_RD/WR_MODE`, `_LSB_FIRST`, `_BITS_PER_WORD`, `_MAX_SPEED_HZ` and `_MODE32` with Linux values.
   - Mode bits: `SPI_CPHA`, `SPI_CPOL`, `SPI_MODE_0..3`.
   - Every named deviation sits in one comment block, as `lirc_ioctl.h` does.
2. **One node per bus+CS**, named `/dev/spidev<B>.<C>`.
   - B is today's raw-bus index (the `N` of `/dev/spi-N`, so `1` on both boards).
   - C is the device's rank on that bus (Q2).
   - The node's CS is fixed by the board, so no ioctl names a GPIO.
   - All opens of one node share one HAL device. Mode and speed are per device, as in Linux spidev.
   - `/dev/spi-N`, `SPI_SET_*`, `SPI_TRANSFER` and `spi_xfer_t` are removed in the same change. ADR 019's rule: no compatibility period (Q1).
3. **Board facts.** bspgen derives the node list from the sections that already name a raw bus and a CS (`display:` when served from userspace, `lora:`), per Q2. It emits the kernel's node table into `board_config.h`. boardgen emits `DUNEOS_DISPLAY_SPI_DEV` and `DUNEOS_RADIO_SPI_DEV` as `"/dev/spidevB.C"` strings, replacing `DUNEOS_DISPLAY_DEV_INDEX` and the `/dev/spi-N` string.
4. **Migration of in-tree SPI users** in the same change:
   - `libst7789.c`: path, `SPI_IOC_WR_MODE`, `SPI_IOC_WR_MAX_SPEED_HZ`, and still `write()`, which Linux spidev also supports.
   - `libcc1101.c`: `SPI_IOC_MESSAGE(1)`, no CS ioctl.
   - `cc1101.h` and the two subghz apps.
   - `tests/host/test_cc1101.c` and `test_sub_file`.
   - The `fs_perm.c` row, `magic.py:260-263`, the `Kconfig:83` help text and the board.yaml comments that name `SPI_SET_CS`.
5. **termios on `/dev/uart*` and `/dev/ttyUSB0`.**
   - The drivers gain Linux `TCGETS`/`TCSETS`/`TCSETSW`/`TCSETSF`/`TCFLSH`/`TCSBRK` ioctls carrying a DuneOS `struct termios`. It uses Linux values (Q4) and includes `c_ispeed`/`c_ospeed`, so `BOTHER` covers 256000.
   - libdune implements `tcgetattr`, `tcsetattr`, `cfgetispeed`, `cfgetospeed`, `cfsetispeed`, `cfsetospeed`, `cfsetspeed`, `cfmakeraw`, `tcflush` and `tcdrain` on top of them (Q3).
   - A `sys/termios.h` reachable from the app include path makes `#include <termios.h>` compile.
   - The UART HAL gains a runtime reconfiguration entry point: rate, data bits, parity, stop bits, RTS/CTS. ESP-IDF vocabulary stays in `hal_uart.c` (ADR 009/019).
   - The board's `default_baud` stays the boot value. A set value lives until reboot.
   - The read bound stays at or under 100 ms per call (ADR 060), whatever `VMIN`/`VTIME` say (Q5).
6. **Migration of UART users.** `libld2450` sets 256000 8N1 itself through termios at open, so it no longer depends on the board default. The other users are unchanged.
7. **evdev / fbdev review.**
   - ADR 019's rollout table and each header (`input_ioctl.h`, `fb_ioctl.h`) record the gaps E1-E8 and F1-F5 as named deviations, with a "now / later" decision per row.
   - This spec changes no evdev or fbdev struct, code or ioctl (Q6).
8. **POSIX catalog.** The termios names join `tools/dbt/posix_profile.yaml` (Q7), and `docs/dev/posix-conformance.md` is regenerated.
9. **Docs in sync.**
   - ADR 019: rollout table, SPI and UART rows.
   - ADR 047 table: the new node names.
   - `docs/dev/` and `docs/user/` pages that name `/dev/spi-1`: `architecture.md:17`, `usb-msc-shared-spi.md:97`, `adding-a-board.md:115` and the SDK pages.
   - ROADMAP rows and CHANGELOG.
   - Product docs carry no internal IDs.

## Acceptance criteria

- [ ] AC1 — `kernel/duneos_kernel/include/duneos/spidev.h` exists and `spi_ioctl.h` does not. `git grep -n "spi_ioctl.h\|SPI_SET_CS\|SPI_TRANSFER\|spi_xfer_t\|/dev/spi-" -- ':!specs' ':!ROADMAP.md' ':!docs/adr' ':!CHANGELOG.md'` returns nothing.
- [ ] AC2 — Linux layout. A new host test `tests/host/test_spidev_abi.c` checks the following and passes in `make -C tests/host test`:
  - `sizeof(struct spi_ioc_transfer) == 32`;
  - offsets `tx_buf` 0, `rx_buf` 8, `len` 16, `speed_hz` 20, `delay_usecs` 24, `bits_per_word` 26, `cs_change` 27, `tx_nbits` 28, `rx_nbits` 29, `word_delay_usecs` 30;
  - `SPI_IOC_MESSAGE(1) == 0x40206b00`, `SPI_IOC_WR_MODE == 0x40016b01`, `SPI_IOC_RD_MODE == 0x80016b01`, `SPI_IOC_WR_BITS_PER_WORD == 0x40016b03`, `SPI_IOC_WR_MAX_SPEED_HZ == 0x40046b04`;
  - `SPI_CPHA == 0x01`, `SPI_CPOL == 0x02`.
- [ ] AC3 — The command dispatch handles values with bit 31 set. The `_IOR` commands are negative as `int`, so the pure part of the driver (request decode and transfer validation) is host-tested with `SPI_IOC_RD_MODE`, `SPI_IOC_RD_MAX_SPEED_HZ` and `SPI_IOC_MESSAGE(n)` for n = 1, 2 and 16. Each decodes to the right command and count.
- [ ] AC4 — Transfer semantics. Host-tested on the pure validation part, and reviewed in the PR for the driver:
  - `SPI_IOC_MESSAGE(n)` returns the sum of the `len` fields.
  - A size field that is not a multiple of 32 → `-1`/`EINVAL`.
  - A message whose total length is above 4096 B → `-1`/`EMSGSIZE`.
  - `bits_per_word` other than 0 or 8 → `EINVAL`. `tx_nbits`/`rx_nbits` other than 0 or 1 → `EINVAL`.
  - `rx_buf` outside the caller's writable app memory (`duneos_supervisor_check_app_writable_ptr`) → `EFAULT`.
  - `cs_change` and per-transfer `speed_hz` follow Q8.
  - `delay_usecs` ≤ 1000 is honoured; above that → `EINVAL`.
  - Nothing is allocated in proportion to `n`, and no transfer array is copied onto the kernel stack.
- [ ] AC5 — Mode and speed ioctls:
  - `SPI_IOC_WR_MODE` accepts 0-3, and `SPI_IOC_RD_MODE` reads back the value set.
  - Any other mode bit (`SPI_CS_HIGH`, `SPI_LSB_FIRST`, `SPI_3WIRE`, `SPI_NO_CS`, …) → `EINVAL`.
  - `SPI_IOC_WR_MAX_SPEED_HZ` above the bus's `max_freq_hz` → `EINVAL`. `RD` reads back.
  - `SPI_IOC_WR_BITS_PER_WORD` accepts 0 or 8. `SPI_IOC_*_LSB_FIRST` reads 0 and accepts only 0.
  - The initial device state is mode 0, 8 bits, 1 000 000 Hz, today's defaults (`drv_spi.c:65-66`).
  - `read()` and `write()` on a node stay half-duplex transfers, as in Linux spidev.
- [ ] AC6 — Generated nodes, checked by a pytest that regenerates into `tmp_path` and reads no gitignored file (LEG-38):
  - CardPuter: exactly one node, `spidev1.0`, with CS 37.
  - T-Embed: exactly one node, `spidev1.0`, with CS 12. SD and panel are kernel-internal and get no node.
  - boardgen emits `DUNEOS_DISPLAY_SPI_DEV "/dev/spidev1.0"` for the CardPuter and `DUNEOS_RADIO_SPI_DEV "/dev/spidev1.0"` for the T-Embed. Neither emits `DUNEOS_DISPLAY_DEV_INDEX`.
  - bspgen refuses, naming the key, a `display:`/`lora:` CS on a raw bus that collides with another device's CS on that bus.
- [ ] AC7 — Permissions:
  - `fs_perm.c` maps `spidev<B>.<C>` to `DUNEOS_PERM_SPI`, and the `spi-<N>` row is gone.
  - `tests/host/test_fs_perm.c` `test_dev_nodes` has the `spidev1.0` row and a negative row (`spidev1`, `spidev.0`, `spidev1.0x` refused). `tools/dbt/tests/test_devfs_rows.py` passes.
  - An app without the SPI bit gets `-1`/`EACCES` on open. Covered by the host test.
- [ ] AC8 — In-tree SPI users:
  - `libst7789.c` opens `DUNEOS_DISPLAY_SPI_DEV` and issues only `SPI_IOC_WR_MODE` and `SPI_IOC_WR_MAX_SPEED_HZ` before writing.
  - `libcc1101.c` transfers through `SPI_IOC_MESSAGE(1)` and issues no CS ioctl.
  - `test_cc1101` and `test_sub_file` pass against the new header.
  - `python3 tools/dbt.py buildall` builds every app.
- [ ] AC9 — Device table headroom. Each board's boot klog shows `/dev/spidev1.0 registered` and no `driver table full` line (`vfs_dev.c:45-47`). `DUNEOS_DEV_MAX_DRIVERS` (`dev_driver.h:30`, 16) changes only if a board needs it, and the PR states each board's registered count.
- [ ] AC10 — termios header. `#include <termios.h>` compiles in an app built by `dbt build`, proved by a probe app or by the POSIX probe. The DuneOS `struct termios` and constants use Linux values: `NCCS` 32, `VTIME` 5, `VMIN` 6, `CSIZE` 060, `CS8` 060, `CSTOPB` 0100, `CREAD` 0200, `PARENB` 0400, `PARODD` 01000, `CLOCAL` 04000, `CRTSCTS` 020000000000, `BOTHER` 010000, `B9600` 015, `B115200` 010002. A host test asserts them. The kernel compiles against the same DuneOS definitions and not ESP-IDF's `sys/termios.h`. A `_Static_assert` on `sizeof` and on the `c_ispeed` offset is shared by the kernel and libdune.
- [ ] AC11 — The pure translation from termios to the HAL configuration is host-tested in `tests/host/test_termios.c`:
  - `CS5`..`CS8`, parity none/even/odd and 1 or 2 stop bits map to the HAL fields.
  - `B*` codes and `BOTHER` + `c_ospeed` give the numeric rate.
  - `CMSPAR`, mismatched input and output rates, and a rate of 0 → `EINVAL`.
  - `cfsetspeed(&t, B115200)` then `cfgetospeed(&t) == B115200`.
  - `cfmakeraw` gives what Linux's documented `cfmakeraw` gives.
- [ ] AC12 — UART runtime behaviour, reviewed in the PR and checked on the board at AC25:
  - `tcgetattr` on `/dev/uart1` (CardPuter) right after boot reports `CS8`, no `PARENB`, no `CSTOPB`, `BOTHER` with `c_ospeed` = 256000, `VMIN` 0, `VTIME` 1.
  - `tcsetattr(TCSANOW)` changes the live line rate. `TCSADRAIN` waits for TX completion within a bounded time. `TCSAFLUSH` and `tcflush(TCIFLUSH)` drop pending RX.
  - The rate survives close and reopen and is lost at reboot.
  - `tcgetattr` on `/dev/null` or `/dev/klog` → `-1`/`ENOTTY`.
- [ ] AC13 — The ADR 060 safe point holds. A read on `/dev/uart*` still returns within 100 ms with no data, whatever `VMIN`/`VTIME` were set (Q5). This is reviewed, and the deviation is documented in the termios header.
- [ ] AC14 — `/dev/ttyUSB0` accepts `tcgetattr`/`tcsetattr` (Q9). Setting a rate has no wire effect and does not trigger the host-touch reset path (`usb_touch`).
- [ ] AC15 — `libld2450` sets 256000 8N1 raw through `tcsetattr` after open. The radar app still reads frames, checked at AC25 if the owner has the sensor.
- [ ] AC16 — The termios functions resolve from libdune, with no new row in `kernel/duneos_kernel/src/symbols.c` and no change to `duneos_api_t` (`api.h`). `git diff origin/main -- kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/api.h` is empty. `DUNEOS_ABI_VERSION` follows Q1 (default: stays 8).
- [ ] AC17 — POSIX catalog. The termios names are in `tools/dbt/posix_profile.yaml` (Q7), and `python3 tools/dbt.py posix --check` passes on the regenerated `docs/dev/posix-conformance.md`. It shows them resolvable through libdune, `partial` where Q5's read bound applies.
- [ ] AC18 — evdev/fbdev review recorded:
  - ADR 019's rollout table has one row per gap E1-E8 and F1-F5 with "now" or "later" and the reason.
  - `input_ioctl.h` and `fb_ioctl.h` each carry a "Deviations from Linux" block naming them.
  - No evdev/fbdev struct, constant or ioctl value changes (Q6). `git diff origin/main` on those two headers shows comment lines only.
- [ ] AC19 — Builds: `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, and for every other board in CI's kernel matrix. `python3 tools/dbt.py buildall` passes.
- [ ] AC20 — Gates: `python3 tools/dbt.py test` is green and the pytest count floor is not lowered.
- [ ] AC21 — Memory: the PR records boot `heap_free` from `/board.info` on the CardPuter for `origin/main` and the branch. The drop is ≤ 512 B.
- [ ] AC22 — Board, CardPuter, owner's eyes:
  - the launcher, settings and a game draw normally through `/dev/spidev1.0`;
  - `g_shell` and `gfx_demo` running at the same time both keep drawing (the Phase 24.11 scenario), and klog shows no `conflict` line for GPIO 37;
  - screen-off and wake (ADR 051) still work.
- [ ] AC23 — Board, T-Embed:
  - `subghz_scan` opens the radio through `/dev/spidev1.0` and reads the same chip identity as `origin/main` does on that board;
  - during the scan the SD stays readable (`ls /sd`) and `/dev/fb0` apps still draw.
  - The owner reads the screen where the result is not in klog.
- [ ] AC24 — Board, both: `kill` of an app inside a running SPI user (subghz_scan on the T-Embed, gfx_demo on the CardPuter) stops at a safe point. klog shows no `forced after` line, and a relaunch works.
- [ ] AC25 — Board, CardPuter UART loopback, owner's hands. With the radar unplugged and a jumper between Grove G1 and G2, a test program (or `uart_echo` adapted) sets 9600, then 115200, then 256000 through `tcsetattr`. At each rate it reads back the bytes it wrote. If the owner has the LD2450, the radar app shows targets afterwards. The T-Embed `/dev/uart0` loopback is done only if Q10 says GPIO43/44 are reachable.
- [ ] AC26 — Docs:
  - ADR 019: SPI and UART rows done, deviations listed.
  - ADR 047 table and `docs/adr/README.md`.
  - `docs/dev/adding-a-board.md` (how SPI nodes are derived, and `default_baud` as the boot value).
  - `docs/dev/architecture.md:17`, `docs/dev/usb-msc-shared-spi.md:97`, and the SDK pages for display, radio and sensors.
  - `ROADMAP.md` (24.12 rows at `:384-386` and `:2012-2015`, §6 pending board runs), `CHANGELOG.md` (the removed `/dev/spi-N` interface), and CLAUDE.md's driver list and `/dev/spi-1` mentions, fixed everywhere they appear.
  - No internal ID under `docs/dev` or `docs/user`.

## Out of scope

- bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`). They are regenerated, never hand-edited.
- Any evdev/fbdev struct, key code or ioctl change (Q6). The intents layer (ADR 042) and `sdk/input` are untouched.
- The kernel panel path on the T-Embed (`drv_fb_st7789.c`, `st7789_hw.c`) and the SD SPI path. They use the HAL directly and get no spidev node.
- ADR 051's "SLPIN on the CardPuter, revisit with the spidev migration". The display stays owned by userspace. A kernel `SLPIN` there is its own item.
- `isatty`, `tcsendbreak`, `tcflow`, `tcgetsid`, job control, canonical-mode line discipline and echo in the driver. The shells keep their own line editor.
- ESP-IDF's console device paths (`/dev/uart/<N>`, `/dev/console`, ADR 062's whole-path mounts).
- SPI quad/dual I/O, `SPI_CS_HIGH`, `SPI_LSB_FIRST`, `SPI_3WIRE`, `SPI_NO_CS`, and bits per word other than 8.
- Any change to the VFS layers (`src/vfs/**`, `vfs_dev.c` beyond what a new node name needs), which VFS-NATIVE-01 owns.

## Risks

- **Silent break of out-of-tree `.dap`s.** An app built against `SPI_SET_CS` loads and gets `ENOENT` on `/dev/spi-1`, because the loader only refuses `required_abi_version > DUNEOS_ABI_VERSION` (`loader.c:1729`). A bump would not refuse it either (Q1). The CHANGELOG entry is the mitigation, before a public catalogue exists.
- **Device table at 16** (`dev_driver.h:30`). The T-Embed registers many nodes already (null, zero, klog, shellpipe, uart0, gpiochip0, i2c-0, the SPI node, input/event0, fb0, backlight0, shot0, dsp, lirc0, raw80211, sdctl, …). A node over the cap fails with a single klog line and the device is gone. AC9 makes the count explicit.
- **Negative `int` commands.** `_IOR` values have bit 31 set. Any `cmd < 0` or `cmd > 0xff` guard along the devfs path would eat them. AC3 covers the decode. The PR must grep the path for such guards.
- **Two `struct termios` definitions.** ESP-IDF's `sys/termios.h` is on the kernel include path with other values. If the kernel's ioctl handler includes it, kernel and app disagree silently. AC10's shared static asserts are the guard.
- **Console UART.** The T-Embed's `/dev/uart0` is also registered as the ESP-IDF console (`drv_uart.c:53`, `hal_uart.c:60-61`). Changing its rate at run time changes where early and panic text goes.
- **Shared SPI2 bus on the T-Embed** (SD, panel, CC1101). A CS-held multi-transfer message needs `spi_device_acquire_bus`, which cannot take a finite wait (CLAUDE.md, USB-04 lesson). Q8's default avoids holding the bus across transfers.
- **LEG-37.** This changes what both boards link on the display and radio paths and how deep a transfer goes. A two-board run is needed before merge, with `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed. In a captured context, an `rx_buf` that is a static buffer now gets `EFAULT` (CLAUDE.md lesson); no in-tree SPI user reads into one.
- **ADR 060 safe point.** A blocking UART read that honours `VMIN > 0` would remove the safe point DEVREAD-01 relies on (Q5).
- **Local tree.** The developer's `main` is 47 commits behind `origin/main`, and `main/main.c` is in a merge conflict. Build from `origin/main`.

## Open questions

- Q1 — ABI version and transition. (a) One-shot migration and no bump: ADR 019's "versioned per interface header", the ADR 051/056 precedent, no exported symbol or `duneos_api_t` change. (b) One-shot migration and a bump to 9, so the release minor signals the break. (c) A compatibility period keeping `/dev/spi-N` beside the new nodes.
  Default: (a). In-tree users are two libraries, migrated in the same change. A bump does not refuse old apps (`loader.c:1729`). The break goes in `CHANGELOG.md`. If PWR-03 lands an exported symbol first, it takes 9 for its own reason.
- Q2 — How nodes and C indices are derived. (a) From existing sections that name a raw bus and a CS (`display:` with `spi_id` when served from userspace, `lora:` with `spi_id`), with C = rank by ascending CS GPIO on that bus. (b) A new explicit `devices: [{cs_pin}]` list under each `role: raw` bus. (c) Both, (b) for generic buses.
  Default: (a). No board.yaml edit on the two bench boards. The DevKitC's generic raw bus (`cs_pin: -1`) then has no node, and gets a `devices:` list only when a user needs one.
- Q3 — termios functions provided.
  Default: `tcgetattr`, `tcsetattr`, `cfget/setispeed`, `cfget/setospeed`, `cfsetspeed`, `cfmakeraw`, `tcflush`, `tcdrain`, in libdune over ioctls, as musl does. `isatty` is out (out of scope).
- Q4 — termios constant values. (a) Linux values (`B115200` = 010002, `BOTHER` + `c_ispeed`/`c_ospeed`, `NCCS` 32). (b) ESP-IDF's (`B115200` = 17). (c) Numeric rates (`B115200` = 115200).
  Default: (a), ADR 019 fidelity. Custom rates such as 256000 go through `BOTHER`. The ioctl carries this libc-level struct directly, with no `termios2` split: a named deviation.
- Q5 — `VMIN`/`VTIME`.
  Default: stored and reported, but each `read()` still returns within 100 ms (0 bytes when idle), so ADR 060's safe point holds. The deviation is named in the header, and the inventory marks the read-timing functions `partial`. A blocking `VMIN > 0` read through the native waiter (DEVREAD-01 style, a `readable` callback on the UART) is a later item.
- Q6 — evdev/fbdev "now or later".
  Default: document every gap now, change nothing now. The intents layer already isolates apps from key codes. E1/E2/E3 together are a full input ABI rewrite (kb_iomatrix, btn_gpio, sdk/input, sdk/game, g_shell, bin/input). F1/F2 make sense with a memory-mapped panel (Phase 28 board). E2, Linux names with other values, is the one silent hazard. If the owner wants one change now, it is renaming the colliding `KEY_*` macros in its own spec.
- Q7 — Where the termios names go in the POSIX profile. (a) A new extension group (for example `EXT-TERMIOS`) under the "extended by need" procedure of the generated page. (b) Not listed.
  Default: (a), so the page measures what this spec delivers.
- Q8 — `cs_change` and per-transfer `speed_hz`. (a) Each transfer of a message is its own CS cycle, the message is atomic under the node lock, and `cs_change` is ignored: a named deviation. A non-zero `speed_hz` different from the device speed → `EINVAL`. (b) CS held across a message via a bus acquire. (c) Per-transfer reconfiguration.
  Default: (a). No in-tree user needs CS held across transfers (CC1101 and ST7789 use single transfers). (b) brings back an unbounded bus wait on the T-Embed's shared bus.
- Q9 — termios on `/dev/ttyUSB0`.
  Default: accepted and stored, no wire effect. `tcgetattr` returns what was last set (boot value `B115200`).
- Q10 — Are T-Embed GPIO43/44 reachable for a loopback wire?
  Default: assume not. The UART loopback is done on the CardPuter Grove port only.
