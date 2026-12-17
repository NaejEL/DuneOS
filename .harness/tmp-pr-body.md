## What

Phase 24.12 (`specs/SPEC-24-12-spidev-termios.md`, open-question defaults applied): the SPI and UART device interfaces follow Linux (ADR 019). The whole spec is delivered in one stage, as it defines none.

- **SPI**: `/dev/spi-N` and `SPI_SET_*`/`SPI_TRANSFER` are gone (no compatibility period). Each chip-select a board declares on a raw bus is `/dev/spidev<B>.<C>`, driven with `<duneos/spidev.h>` (`struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, `SPI_IOC_WR_MODE`, `SPI_IOC_WR_MAX_SPEED_HZ`, `_BITS_PER_WORD`, `_LSB_FIRST`, `_MODE32`). One HAL device per node, shared by every open; a message runs in place under the node lock, one chip-select cycle per transfer (`cs_change` ignored, Q8 default). `libst7789` and `libcc1101` migrated; bspgen derives the node table, boardgen emits `DUNEOS_DISPLAY_SPI_DEV` and `DUNEOS_RADIO_SPI_DEV`.
- **termios**: `TCGETS`/`TCSETS`/`TCSETSW`/`TCSETSF`/`TCFLSH`/`TCSBRK` on `/dev/uart*` and `/dev/ttyUSB0`, Linux values, `BOTHER` for 256000. `<termios.h>` compiles in an app (PicoLibc's header includes the new `<sys/termios.h>`), and libdune provides `tcgetattr`, `tcsetattr`, `cf*speed`, `cfmakeraw`, `tcflush`, `tcdrain` over `ioctl`. New `duneos_hal_uart_configure`/`flush_rx`/`drain`. `libld2450` sets 256000 8N1 itself; `uart_echo` gains a loopback check.
- **evdev/fbdev**: every gap recorded (ADR 019 table, "Deviations from Linux" blocks); nothing changed.
- POSIX catalogue: new `EXT-TERMIOS` group, probe record and `docs/dev/posix-conformance.md` regenerated.
- **No ABI bump** (Q1 a): no `symbols.c` or `api.h` change. A `.dap` built against `/dev/spi-N` loads and gets `ENOENT`: rebuild. CHANGELOG says so.

## Device table (AC9)

One `spidev` node replaces one `spi-1` node on each board, so each board registers the same number of drivers as on `main`; `DUNEOS_DEV_MAX_DRIVERS` (16) is unchanged. The DevKitC raw bus declares no device and registers no node (one driver fewer).

## Gates run (worktree, committed first)

- `python3 tools/dbt.py test`: pytest and host C green (new: `test_spidev_abi`, `test_spidev_msg`, `test_termios`, `test_ld2450` line config, `test_spidev_nodes.py`; `test_fs_perm`, `test_devfs_rows.py` rows).
- `flash kernel --build-only`: m5stack-cardputer, lilygo-t-embed-cc1101, kincony-A16, esp32s3-devkitc, esp32s3-qemu all rc 0, no new warning.
- `buildall`: CardPuter 76 ok / 11 skipped, T-Embed 86 ok / 1 skipped, 0 failed.
- `dbt posix --check` current. `system size` rc 0 for t-embed-default, t-embed-full, cardputer-default, cardputer-full.

## Board checks for the owner (the orchestrator runs them before merge)

LEG-37 applies: both boards, `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed.

- Both boards boot; klog shows `/dev/spidev1.0 registered`, no `driver table full`.
- CardPuter: launcher, settings and a game draw through `/dev/spidev1.0`; `g_shell` and `gfx_demo` together keep drawing, no GPIO 37 `conflict` line; screen-off and wake work. AC21: boot `heap_free` from `/board.info` against `main` (static RAM drops, the old 8-entry device pool is gone).
- T-Embed: `subghz_scan` starts and reads the same chip identity as `main`; `ls /sd` works during the scan and `/dev/fb0` apps draw.
- Both: `kill` of `gfx_demo` (M) and `subghz_scan` (T) leaves no `forced after` line; relaunch works.
- Owner's hands, CardPuter: radar unplugged, a jumper between Grove G1 and G2, run `uart_echo`: it prints ok at 9600, 115200, 256000. With the LD2450, the radar app shows targets. T-Embed `/dev/uart0` loopback only if GPIO43/44 are reachable.
- Pending rows are in ROADMAP §6.

🤖 Generated with [Claude Code](https://claude.com/claude-code)

https://claude.ai/code/session_01StfXDesRKu4ZVRNyTy7UWb
