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
  main_task_stack: 4608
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

!!! danger "Never hand-edit the generated files"
    `board_config.h`, `sdkconfig.board`, `partitions.csv`, and `idf_target.txt`
    are all generated. If something is wrong, fix `board.yaml` or
    `duneos-bspgen.py` and re-run — do not edit the output. They are also
    gitignored on most checkouts, so a hand-edit would silently disappear on the
    next generation. A couple of concrete traps the generator exists to avoid:
    inline comments in `partitions.csv` are parsed as flags by ESP-IDF, and
    `IDF_TARGET` is read from `idf_target.txt` so it must not be set by hand.

## Selecting the active board

The build selects a board from `.duneos_board`, a gitignored one-line file at
the repo root that each developer sets:

```bash
echo m5stack-cardputer > .duneos_board
```

`CMakeLists.txt` always reads this file; a `-DDUNEOS_BOARD=` on the CMake command
line is **ignored**. (In VS Code, keep `idf.cmakeAdditionalArgs` empty — a
`-DDUNEOS_BOARD=` there is silently overridden.) Because the root `sdkconfig`
caches board-specific settings, you must do a full clean (`idf.py fullclean`)
when switching boards.

## New board, start to finish

1. Create `boards/<name>/board.yaml` and describe the hardware.
2. Run `python tools/duneos-bspgen.py boards/<name>/board.yaml`.
3. `echo <name> > .duneos_board` (and `idf.py fullclean` if switching).
4. Write `boards/<name>/init.yaml` with the boot services the board starts.
5. Build and flash — see [Build and flash](build-and-flash.md).

If the board uses an architecture that does not exist yet, see
[Adding an architecture](adding-an-architecture.md) first.
