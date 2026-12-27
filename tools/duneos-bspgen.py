#!/usr/bin/env python3
"""
duneos-bspgen — DuneOS Board Support Package Generator
=======================================================
Reads a board YAML descriptor and generates the board_config.h header that
DuneOS kernel components include to learn pin assignments and hardware options.

Usage:
    python duneos-bspgen.py boards/m5stack-cardputer/board.yaml
    python duneos-bspgen.py boards/esp32s3-devkitc/board.yaml

All outputs land in the same directory as board.yaml (boards/<name>/).
These files are gitignored — run bspgen once per board before building.

The output path defaults to  boards/<board_name>/board_config.h  next to the YAML.

YAML schema (all keys under the top-level 'board:' key).
Any top-level key not in KNOWN_BOARD_KEYS is a hard error — see that set.
  name          string   Board identifier (directory name, no spaces)
  cpu           string   esp32s3 | esp32 | esp32s2 | esp32c3 | rp2350 (header only)
  flash_size_mb int
  sysbin_size_kb int     Optional: the sysbin partition's size, a multiple of 4 and at least
                         1024 (default 1024). A board that carries a companion chip's firmware
                         image in flash needs the room.
  psram_size_mb int      0 if no PSRAM
  psram_type    string   opi | qspi | hex   (ignored if psram_size_mb == 0; hex is the
                         ESP32-P4's only mode and its default there, opi elsewhere)
  chip_rev_min  string   ESP32-P4 only: minimum silicon revision, '0.0' '0.1' '1.0'
                         '3.0' or '3.1'. Unset keeps ESP-IDF's default (v3.1)
  psram_kernel_exec string  flash | psram  (OPI only; default psram). 'flash'
                         runs the kernel from the flash cache instead of copying
                         code+rodata into PSRAM — faster, valid on DIO/QIO flash.
  psram_app_exec bool    true runs app code from PSRAM through the instruction-bus
                         alias instead of the internal IRAM exec pool (ESP32-S3 with
                         PSRAM only; default false). ADR 057.
  flash_mode    string   quad | octal  (ESP32-S3 only): how the flash chip is wired.
                         'quad' leaves ESP-IDF's octal flash driver out of the kernel;
                         'octal' selects octal flash. Omit it when unsure: the driver
                         stays, and a chip that needs it still boots.
  flash_driver  string   rom | idf  (ESP32-S3 only, not octal flash). 'rom' runs the SPI
                         flash driver from the chip ROM; omit to keep ESP-IDF's.
  dcache_kb     int      16 | 32 | 64  (ESP32-S3 only): data cache size; omit to keep
                         ESP-IDF's default.
  flash_read    string   dio | qio: two or four data lines when the flash is read.
  flash_mhz     int      40 | 80: the flash clock.
  optimize      string   debug | size | speed: the kernel's -Og, -Os or -O2.
  asserts       string   full | short | off: what a failed check of the kernel prints
                         (file and line, or an address), or no check at all.
                         These four: ESP-IDF boards only; omit to keep ESP-IDF's default.
  power:
    screen_off_s int     Seconds of input inactivity before the screen turns off
                         (0 disables). Needs a display and an input source.
    wake_pin     map     {pin: N, active_low: bool} — the RTC GPIO that wakes the
                         board from deep sleep (ADR 067). Without it the board
                         cannot deep-sleep. Xtensa chips only; the pin must be RTC-capable.
  main_task_stack int    Bytes for main_task on this board (multiple of 4).
                         Omit to keep the SDK default. Per-board measurement,
                         never a project-wide default — ADR 040.
  wifi_min_free_internal int  Internal RAM (bytes) below which the WiFi driver
                         refuses to start. A per-board measurement; omit it and
                         the driver keeps its 56320 B default. Needs `wifi`.
  wifi_min_largest_block int  Largest free internal block (bytes) below which the
                         WiFi driver refuses to start: the largest single bring-up
                         allocation measured on this board plus 4096 B. Omit it
                         and the driver keeps its 16384 B default. Needs `wifi`.
  wifi_static_rx_buffers int  ESP_WIFI_STATIC_RX_BUFFER_NUM (2..16, ESP-IDF's minimum): the receive
                         buffers the radio holds from start. A per-board RAM
                         choice; omit it and ESP-IDF's default stays. Needs `wifi`.
  exec_keep_bytes        int  Plain ESP32 only: the IRAM-only exec memory (bytes) kept in one
                         piece for the board's biggest app, so the small resident ones that
                         would break it up go to the 8-bit overflow first
                         (CONFIG_DUNEOS_EXEC_KEEP_BYTES). Omit it
                         and the IRAM-only part is simply used first.
  uart:
    - id: N
      tx_pin: N
      rx_pin: N
      default_baud: N
      pin_group: NAME  optional, see pin_groups below
  spi:
    - id: N             SPI host number (2=SPI2_HOST, 3=SPI3_HOST)
      mosi_pin: N
      miso_pin: N
      clk_pin: N
      cs_pin: N        (per-device CS; for SD the cs comes from sd_card section)
      max_freq_hz: N
  sd_card:
      interface: spi
      spi_id: N        references spi[].id
      cd_pin: N        -1 if not present
      An SDMMC card (cpu esp32p4 only) replaces spi_id with:
      interface: sdmmc
      slot: 0          SDMMC controller slot
      width: 4         1 or 4 data lines
      clk_pin / cmd_pin / d0_pin [/ d1_pin d2_pin d3_pin when width is 4]
      ldo_chan: N      on-chip LDO channel that powers the card (1..4)
      ldo_mv: 3300     the only voltage this port drives
  Either interface takes `freq_khz: N` (20000 default, or 40000): the SD host clock.
  On SPI it is the card's clock, not the bus's max_freq_hz, which can be higher.
  i2c:
    - id: N            One bus MUST carry id: 0 — the kernel I2C stack is
      sda_pin: N       single-bus and names bus 0 literally (i2c_bus.c,
      scl_pin: N       drv_i2c.c "/dev/i2c-0", vfs.c board.info).
      freq_hz: N
      pin_group: NAME  optional, see pin_groups below
  pin_groups:          ADR 082. Functions that share one port's pins: each takes
    NAME:              them on its first open and gives them back on its last
      idle_pull: none|up|down   close (a released pin is an input with this
                       pull, default none). A group has two or more members, the
                       `uart` entries and the `i2c` id 0 entry that name it with
                       `pin_group: NAME`; it may not name a console UART or an
                       I2C bus a kernel consumer (audio codec, gpio_expanders)
                       uses. Two uart/i2c sections claim one pin only inside a
                       group, and a group pin is claimed by nothing else.
  logic:               Bare key, no value. Presence enables /dev/logic0
                       (CONFIG_DUNEOS_DRV_LOGIC, ADR 020).
  audio:               ADR 049. `speaker` enables /dev/dsp (CONFIG_DUNEOS_DRV_I2S);
                       a PDM `mic` is validated, not modelled (no capture).
    speaker: { type: i2s, bclk_pin: N, ws_pin: N, dout_pin: N, chip: <text> }
    mic:     { type: pdm, clk_pin: N, data_pin: N, chip: <text> }
                       A codec board (ADR 049 addendum) adds, together:
    speaker: { ..., mclk_pin: N, pa_pin: N, pa_active: high|low }
    mic:     { type: codec, din_pin: N, chip: <text> }   (clocks are the speaker's)
    codec:   { chip: es8311, i2c_id: 0, addr: 0x18 }
                       and enables CONFIG_DUNEOS_DRV_I2S_CODEC and capture.
                       `chip` is a free-text note, never emitted. An audio pin
                       equal to a pin any other section declares, or to
                       another pin of its own block, is refused; mic and
                       speaker may share one (the CardPuter's G43).
  ir:                  Infrared receiver and/or emitter. Presence enables
      rx_pin: N        /dev/lirc0 (CONFIG_DUNEOS_DRV_IR), driven by the RMT.
      tx_pin: N        At least one of the two pins; rx_pin adds the
                       receiver (CONFIG_DUNEOS_DRV_IR_RX), tx_pin the emitter.
      active_low: bool Receiver output idles high and pulls low on a mark
                       (default true, a TSOP-style demodulator).
  lora:                CC1101 sub-GHz radio (userspace, sdk/radio). Its
      type: cc1101     `gdo2_pin` additionally enables /dev/lirc1
      gdo2_pin: N      (CONFIG_DUNEOS_DRV_SUBGHZ_RX): the RMT captures the
                       demodulated data on that pin (ADR 071). With `gdo0_pin`
                       too, write() on that node keys words out on it through
                       a second RMT channel. The other lora keys are read by
                       dbt's boardgen.
  wifi          bool   Opt-in: the radio is enabled only on `wifi: true`.
                       Every other peripheral block is presence-tested; this
                       key used to default to True and gave an ESP32-P4 a radio.
  wifi:                A radio on a companion chip (PORT-P4-05): a mapping instead of
      transport: esp_hosted_sdio   `true`, which stays the chip's own radio. The P4
      companion: esp32c6           reaches its ESP32-C6 through ESP-Hosted over the
      slot: 1                      SDMMC controller's slot 1; the mapping names the
      width: 1 | 4                 link and the C6's reset line, and bspgen turns it
      clk_pin / cmd_pin / d0_pin.. into the esp_hosted Kconfig. esp32p4 only.
      reset_pin: N                 `wifi: true` on an esp32p4 is refused.
      reset_active_high: bool
      freq_khz: 20000 | 40000
  companions:          Other chips whose firmware DuneOS ships and updates (PORT-P4-10): a list,
      - id: c6         each entry naming the link (`transport`, a declared block: `wifi`),
        chip: esp32c6  the update backend and the catalogue image and version
        role: radio    (firmware/catalogue.yaml; a name or version it does not carry is
        transport: wifi  refused). A `wifi.transport: esp_hosted_*` without its entry is
        update: esp_hosted_ota  refused. Emits CONFIG_DUNEOS_DRV_COMPANION and the
        image: esp_hosted_slave_c6_sdio  DUNEOS_COMPANION* facts; a board without the
        version: 2.11.7  key emits none of them. `max_size` (bytes) overrides the
        max_size: N    catalogue's slot size for this board.
  display:
      driver: st7789 | ili9341 | ...
      width: N
      height: N
      spi_host: SPI2_HOST | SPI3_HOST
      mosi_pin: N
      clk_pin: N
      cs_pin: N
      dc_pin: N
      rst_pin: N
      bl_pin: N
      backlight:             (optional; needs bl_pin >= 0)
          mode: pwm | pulse | switch   (default switch: on/off line)
          active_low: bool             (default false)
          pwm_freq_hz: N               (mode pwm only, 100..20000, default 1000)
      freq_hz: N
  keyboard:
      i2c_id: N
      i2c_addr: 0xNN
  battery:
      type: adc_simple | ip5306 | max17043 | bq27220
      adc_unit: 1             (adc_simple only — 1=ADC1, 2=ADC2; default 1)
      adc_channel: N         (adc_simple only — GPIO-to-channel mapping is chip-specific)
      full_mv: N             (adc_simple only, default 4200)
      empty_mv: N            (adc_simple only, default 3300)
      chrg_gpio: N           (adc_simple only, -1 if not wired)
  pmic:                The power chip: the panel's supply, and its power key read as a
      type: axp202     button (BACK, held MENU). Enables CONFIG_DUNEOS_DRV_AXP202.
      i2c_id: 0
      irq_pin: N
  touch:               The touch screen, read by the kernel into /dev/input/event0. On a bus
      type: ft6236 | cst3530     other than i2c 0 the driver owns the bus and apps get no node for it.
      i2c_id: N
      int_pin: N
      rst_pin: N         (cst3530 | ft6236; only where the reset line is wired)
  leds:
    - id: status | ...
      pin: N
      active_high: true|false
      type: gpio | ws2812 | sk6812   (optional, default gpio)
      size: N                (strips only, 1..512, default 1)
      order: grb | rgb | brg | rbg | gbr | bgr   (strips only, default grb)
      max_brightness: N      (strips only, 1..255, default 255)
      max_ma: N              (strips only, current budget, default 100)
      ring:                  (strips only, size >= 2; the strip is a ring around the encoder)
        around: encoder
        offset: N            (pixel under the knob's reference, 0..size-1, default 0)
        direction: cw|ccw    (which way pixel indices run for a clockwise turn, default cw)
                             A ws2812/sk6812 entry enables /dev/ledstrip<N>
                             (CONFIG_DUNEOS_DRV_LEDSTRIP), N in declaration order.
      segments:              (strips only, optional, at most 8) named runs of the strip, a
                             board fact for apps: the kernel ignores them. The first strip's
                             go into the apps' <duneos/board.h>.
        - { name: left, start: 0, len: 5, reverse: false }
                             name [a-z][a-z0-9_]*, start/len inside size, no overlap; pixel 0
                             of a segment (after reverse) is the end an app treats as its base.

Requirements:
    pip install pyyaml
The tool also generates two additional files alongside board_config.h:

  idf_target.txt       — single-line IDF_TARGET value read by CMakeLists.txt to
                          set the ESP-IDF target without hardcoding it in settings.

  sdkconfig.board      — Kconfig fragment appended to sdkconfig.defaults; selects
                          which DuneOS kernel drivers are compiled in for this board:
                            CONFIG_DUNEOS_DRV_NULL=y
                            CONFIG_DUNEOS_DRV_UART=y
                            CONFIG_DUNEOS_DRV_GPIO=y
                            CONFIG_DUNEOS_DRV_I2C=y
                            CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE=y
                            # etc.
                          (BQ27220 is served by apps/system/battery_daemon now,
                          not by a kernel driver — see 24-debt #1.)
"""

import argparse
import difflib
import re
import sys
from pathlib import Path
from datetime import datetime, timezone

# The intent vocabulary is shared with tools/dbt/boardgen.py: bspgen emits the
# kernel's map, boardgen derives the key code each button injects, and both must
# read the same table. This script lives in tools/, so tools/ is already on
# sys.path when it is run directly; the insert covers being loaded by path
# (tools/dbt/tests load it with spec_from_file_location).
sys.path.insert(0, str(Path(__file__).resolve().parent))
from dbt import board_facts, firmware  # noqa: E402
from dbt.input_map import (  # noqa: E402
    BATCH_CLAMP,
    BOOT_DOUBLE_MS,
    INTENT_TO_KEY,
    InputTopologyError,
    boot_key,
    button_codes,
    button_pull_ups,
    gpio_buttons,
    has_source,
    topology as input_topology,
    unreachable_intents,
)

try:
    import yaml
except ImportError:
    sys.exit(
        "ERROR: pyyaml not installed.\n"
        "Install it with:  pip install pyyaml\n"
        "Or in the ESP-IDF Python env:  python -m pip install pyyaml"
    )

# ---------------------------------------------------------------------------
# Validation helpers
# ---------------------------------------------------------------------------

REQUIRED_BOARD_KEYS = ["name", "cpu"]
VALID_CPUS = {"esp32", "esp32s2", "esp32s3",
              "esp32c2", "esp32c3", "esp32c5", "esp32c6",
              "esp32h2", "esp32p4"}

# Chips of the pico-sdk family. They have no ESP-IDF: sdkconfig.board holds only the kernel's own
# CONFIG_DUNEOS_* lines, partitions.csv is read by dbt and compiled into board_config.h, and there is
# no idf_target.txt.
ARM_CPUS = {"rp2350"}
ALL_CPUS = VALID_CPUS | ARM_CPUS

# Architecture classification (same sets used by dbt.py)
XTENSA_CPUS = {"esp32", "esp32s2", "esp32s3"}
RISCV_CPUS  = VALID_CPUS - XTENSA_CPUS

# Chips carrying a USB-Serial-JTAG unit, i.e. the only ones for which ESP-IDF
# defines CONFIG_ESP_CONSOLE_SECONDARY_*. esp32 and esp32s2 have none.
SECONDARY_CONSOLE_CPUS = {"esp32s3", "esp32c3", "esp32c5",
                          "esp32c6", "esp32h2", "esp32p4"}


# Every top-level key board.yaml may carry. An unknown key is an error, not a
# no-op: `main_task_stac: 4608` used to generate cleanly and leave the board on
# the SDK default, i.e. a typo that bricks a board with exit code 0. Keys are
# listed here even when bspgen itself ignores them, because other consumers read
# the same file (dbt's toolchain plugin reads `arch`/`sdk`, boardgen reads the
# peripheral blocks) and because a board may legitimately declare hardware no
# generator models yet.
KNOWN_BOARD_KEYS = {
    # identity / toolchain selection
    "name", "cpu", "arch", "sdk", "qemu",
    # memory and flash
    "flash_size_mb", "sysbin_size_kb", "psram_size_mb", "psram_type", "psram_kernel_exec", "psram_app_exec",
    "main_task_stack", "chip_rev_min", "wifi_min_free_internal",
    "wifi_min_largest_block", "wifi_static_rx_buffers", "exec_keep_bytes",
    "flash_mode", "flash_driver", "dcache_kb", *board_facts.SPEED_CHOICES,
    # console and boot
    "console", "recovery_pin", "pwr_enable_pin", "hold_low_pins",
    # buses and peripherals
    # `ir` is read by both generators: bspgen for the kernel's /dev/lirc0,
    # boardgen for the app-side `ir` capability (IR-01)
    "uart", "i2c", "pin_groups", "spi", "usb", "gpio_expanders", "logic", "audio", "ir",
    "sd_card", "has_sd", "display", "leds", "buttons", "encoder",
    "keyboard", "keyboard_matrix", "battery", "charger", "network", "wifi",
    "power", "companions", "pmic", "touch",
    # `lora`, `rfid` and `imu` are read by dbt's boardgen (the `radio`, `nfc`
    # and `imu` capabilities), not by bspgen
    "lora", "rfid", "imu",
    # untyped escape hatch (ADR 040)
    "kconfig",
}


def die(msg: str) -> None:
    print(f"ERROR: {msg}", file=sys.stderr)
    sys.exit(1)


def kconfig_symbol(entry) -> str:
    """Symbol name declared by a raw `kconfig:` entry, or "" if there is none.

    Entries are hand-written strings, so `CONFIG_X=y`, ` CONFIG_X = 8192 ` and
    `# CONFIG_X is not set` are all forms a board.yaml can legitimately contain
    and Kconfig accepts. A prefix match on the raw string misses every one but
    the first — which let a leading space smuggle an override past the
    collision guard below.
    """
    text = str(entry).strip()
    if text.startswith("#"):
        body = text.lstrip("#").strip()
        if body.endswith("is not set"):
            return body[: -len("is not set")].strip()
        return ""
    return text.split("=", 1)[0].strip()


WATCHDOG_POLICY_PREFIXES = (
    "CONFIG_ESP_TASK_WDT",
    "CONFIG_ESP_INT_WDT",
    "CONFIG_ESP_SYSTEM_PANIC",
)

# A longer interrupt-watchdog timeout cannot turn the watchdog off, and one board
# (kincony-A16) needs it, so it is the single member of the families that a
# board may still set.
WATCHDOG_POLICY_ALLOWED = frozenset({"CONFIG_ESP_INT_WDT_TIMEOUT_MS"})

# Legacy spellings Kconfig still accepts and maps onto the policy symbols: the
# esp_system component's sdkconfig.rename (ESP-IDF v6.1.1) and its per-chip
# sdkconfig.rename.esp32* files (CONFIG_ESP32_PANIC*, CONFIG_ESP32S2_PANIC*, ...).
KCONFIG_LEGACY_RENAMES = {
    "CONFIG_INT_WDT": "CONFIG_ESP_INT_WDT",
    "CONFIG_INT_WDT_TIMEOUT_MS": "CONFIG_ESP_INT_WDT_TIMEOUT_MS",
    "CONFIG_INT_WDT_CHECK_CPU1": "CONFIG_ESP_INT_WDT_CHECK_CPU1",
    "CONFIG_TASK_WDT": "CONFIG_ESP_TASK_WDT_INIT",
    "CONFIG_TASK_WDT_PANIC": "CONFIG_ESP_TASK_WDT_PANIC",
    "CONFIG_TASK_WDT_TIMEOUT_S": "CONFIG_ESP_TASK_WDT_TIMEOUT_S",
    "CONFIG_TASK_WDT_CHECK_IDLE_TASK_CPU0": "CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0",
    "CONFIG_TASK_WDT_CHECK_IDLE_TASK_CPU1": "CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1",
    "CONFIG_ESP_TASK_WDT": "CONFIG_ESP_TASK_WDT_INIT",
}
_CHIP_PANIC_RE = re.compile(r"^CONFIG_ESP32(?:S\d|C\d|H\d|P\d)?_PANIC")


def canonical_kconfig_symbol(sym: str) -> str:
    """The symbol Kconfig resolves `sym` to once sdkconfig.rename is applied."""
    if sym in KCONFIG_LEGACY_RENAMES:
        return KCONFIG_LEGACY_RENAMES[sym]
    return _CHIP_PANIC_RE.sub("CONFIG_ESP_SYSTEM_PANIC", sym)


def is_watchdog_policy_symbol(sym: str) -> bool:
    canon = canonical_kconfig_symbol(sym)
    return (canon.startswith(WATCHDOG_POLICY_PREFIXES)
            and canon not in WATCHDOG_POLICY_ALLOWED)


AUDIO_SECTIONS = ("speaker", "mic", "codec")
AUDIO_SPEAKER_PINS = ("bclk_pin", "ws_pin", "dout_pin")
AUDIO_SPEAKER_CODEC_PINS = ("mclk_pin", "pa_pin")
AUDIO_PDM_MIC_PINS = ("clk_pin", "data_pin")
AUDIO_CODEC_MIC_PINS = ("din_pin",)
AUDIO_CODEC_CHIPS = ("es8311",)
AUDIO_PA_ACTIVE = ("high", "low")
AUDIO_I2C_ADDR_RANGE = (0x08, 0x77)


def _declared_pins(node, owner: str):
    """(pin, owner) for every GPIO a board section declares: any `pin`,
    `gpio`, `*_pin`, `*_gpio`, `*_pins` or `*_gpios` key at any depth. -1 is
    "not wired" and skipped. A bare `pins` is a count (gpio_expanders), not a
    GPIO."""
    if isinstance(node, dict):
        for key, value in node.items():
            here = f"{owner}.{key}" if owner else str(key)
            name = str(key)
            if name in ("pin", "gpio") or name.endswith(("_pin", "_gpio")):
                if isinstance(value, int) and not isinstance(value, bool) and value >= 0:
                    yield value, here
            elif name.endswith(("_pins", "_gpios")) and isinstance(value, list):
                for i, pin in enumerate(value):
                    if isinstance(pin, int) and not isinstance(pin, bool) and pin >= 0:
                        yield pin, f"{here}[{i}]"
            else:
                yield from _declared_pins(value, here)
    elif isinstance(node, list):
        for i, item in enumerate(node):
            yield from _declared_pins(item, f"{owner}[{i}]")


def _has_subghz_rx(board: dict) -> bool:
    lora = board.get("lora")
    return (isinstance(lora, dict) and lora.get("type") == "cc1101"
            and "gdo2_pin" in lora)


def _audio_gpio(audio, block, key, yaml_path, optional=False):
    v = audio[block].get(key)
    if v is None and optional:
        return None
    if isinstance(v, bool) or not isinstance(v, int) or v < 0:
        die(f"'{yaml_path}' audio.{block}.{key} must be a GPIO number, got {v!r}")
    return v


def validate_audio(board: dict, yaml_path: Path) -> None:
    audio = board.get("audio")
    if audio is None:
        return
    if not isinstance(audio, dict) or not audio:
        die(f"'{yaml_path}' audio must map 'speaker', 'mic' and/or 'codec' to a block")
    unknown = sorted(set(audio) - set(AUDIO_SECTIONS))
    if unknown:
        die(f"'{yaml_path}' audio has unknown block(s) {', '.join(unknown)}; "
            f"valid: {', '.join(AUDIO_SECTIONS)}")
    for block in AUDIO_SECTIONS:
        if block in audio and not isinstance(audio[block], dict):
            die(f"'{yaml_path}' audio.{block} must be a mapping")

    spk = audio.get("speaker")
    mic = audio.get("mic")
    codec = audio.get("codec")

    pins: dict = {}   # block -> [key, ...] of the GPIOs it declares
    if spk is not None:
        extra = sorted(set(spk) - set(AUDIO_SPEAKER_PINS) - set(AUDIO_SPEAKER_CODEC_PINS)
                       - {"type", "chip", "pa_active"})
        if extra:
            die(f"'{yaml_path}' audio.speaker has unknown key(s) {', '.join(extra)}; "
                f"valid: type, {', '.join(AUDIO_SPEAKER_PINS)}, "
                f"{', '.join(AUDIO_SPEAKER_CODEC_PINS)}, pa_active, chip")
        if spk.get("type") != "i2s":
            die(f"'{yaml_path}' audio.speaker.type must be 'i2s', got {spk.get('type')!r}")
        keys = list(AUDIO_SPEAKER_PINS)
        for key in AUDIO_SPEAKER_PINS:
            _audio_gpio(audio, "speaker", key, yaml_path)
        for key in AUDIO_SPEAKER_CODEC_PINS:
            if key in spk:
                if codec is None:
                    die(f"'{yaml_path}' audio.speaker.{key} is only meaningful behind a "
                        f"codec: declare audio.codec or remove it.")
                _audio_gpio(audio, "speaker", key, yaml_path)
                keys.append(key)
        if "pa_active" in spk:
            if "pa_pin" not in spk:
                die(f"'{yaml_path}' audio.speaker.pa_active needs audio.speaker.pa_pin")
            if spk["pa_active"] not in AUDIO_PA_ACTIVE:
                die(f"'{yaml_path}' audio.speaker.pa_active must be one of "
                    f"{', '.join(AUDIO_PA_ACTIVE)}, got {spk['pa_active']!r}")
        pins["speaker"] = keys

    if mic is not None:
        mtype = mic.get("type")
        if mtype not in ("pdm", "codec"):
            die(f"'{yaml_path}' audio.mic.type must be 'pdm' or 'codec', got {mtype!r}")
        if mtype == "pdm":
            allowed = AUDIO_PDM_MIC_PINS
            if "din_pin" in mic:
                die(f"'{yaml_path}' audio.mic.din_pin belongs to a codec-backed mic; a "
                    f"PDM mic has clk_pin and data_pin.")
        else:
            allowed = AUDIO_CODEC_MIC_PINS
            for key in AUDIO_PDM_MIC_PINS:
                if key in mic:
                    die(f"'{yaml_path}' audio.mic.{key} is not allowed on a codec-backed "
                        f"mic: it takes the speaker's clocks and only needs din_pin.")
            if codec is None:
                die(f"'{yaml_path}' audio.mic of type codec needs an audio.codec block")
            if spk is None:
                die(f"'{yaml_path}' audio.mic of type codec needs audio.speaker: it "
                    f"shares the speaker's clocks")
        extra = sorted(set(mic) - set(allowed) - {"type", "chip"})
        if extra:
            die(f"'{yaml_path}' audio.mic has unknown key(s) {', '.join(extra)}; "
                f"valid: type, {', '.join(allowed)}, chip")
        for key in allowed:
            _audio_gpio(audio, "mic", key, yaml_path)
        pins["mic"] = list(allowed)

    if codec is not None:
        extra = sorted(set(codec) - {"chip", "i2c_id", "addr"})
        if extra:
            die(f"'{yaml_path}' audio.codec has unknown key(s) {', '.join(extra)}; "
                f"valid: chip, i2c_id, addr")
        if codec.get("chip") not in AUDIO_CODEC_CHIPS:
            die(f"'{yaml_path}' audio.codec.chip must be one of "
                f"{', '.join(AUDIO_CODEC_CHIPS)}, got {codec.get('chip')!r}")
        i2c_id = codec.get("i2c_id")
        declared = [b.get("id") for b in (board.get("i2c") or []) if isinstance(b, dict)]
        if isinstance(i2c_id, bool) or not isinstance(i2c_id, int) or i2c_id not in declared:
            die(f"'{yaml_path}' audio.codec.i2c_id {i2c_id!r} is not an i2c bus this board "
                f"declares (declared: {declared or 'none'})")
        if i2c_id != 0:
            die(f"'{yaml_path}' audio.codec.i2c_id must be 0: the kernel I2C stack is "
                f"single-bus")
        addr = codec.get("addr")
        lo, hi = AUDIO_I2C_ADDR_RANGE
        if isinstance(addr, bool) or not isinstance(addr, int) or not lo <= addr <= hi:
            die(f"'{yaml_path}' audio.codec.addr must be a 7-bit I2C address "
                f"{lo:#04x}..{hi:#04x}, got {addr!r}")
        if spk is None or "mclk_pin" not in spk:
            die(f"'{yaml_path}' audio.codec needs audio.speaker.mclk_pin: the kernel "
                f"sends MCLK to the codec")
        if mic is None or mic.get("type") != "codec":
            die(f"'{yaml_path}' audio.codec needs an audio.mic of type codec")

    for block, keys in pins.items():
        seen = {}
        for key in keys:
            pin = audio[block][key]
            if pin in seen:
                die(f"'{yaml_path}' GPIO{pin} is claimed by both "
                    f"audio.{block}.{seen[pin]} and audio.{block}.{key}; "
                    f"each signal needs its own pin.")
            seen[pin] = key

    others = list(_declared_pins({k: v for k, v in board.items() if k != "audio"}, ""))
    for block, keys in pins.items():
        for key in keys:
            pin = audio[block][key]
            for other_pin, owner in others:
                if other_pin == pin:
                    die(f"'{yaml_path}' GPIO{pin} is claimed by both "
                        f"audio.{block}.{key} and {owner}. Give the other "
                        f"section -1 or remove it; two peripherals cannot "
                        f"share one pin.")


def validate_usb(board: dict, yaml_path: Path) -> None:
    usb = board.get("usb")
    if not isinstance(usb, dict):
        return
    where = f"'{yaml_path}' usb"
    cpu = board["cpu"]
    port = usb.get("otg_port")
    mode = str(usb.get("mode", "")).lower()
    if port is None:
        if cpu in board_facts.USB_OTG_PORT_CPUS and mode in ("otg", "device"):
            die(f"{where}.mode: otg on cpu {cpu} needs usb.otg_port: the chip has two full-speed "
                f"PHYs and a high-speed controller, and the connector's PHY is a fact of the "
                f"board, not a default. Declare usb.otg_port with speed: "
                f"{board_facts.USB_OTG_PORT_SPEED} and phy: {board_facts.USB_OTG_PORT_PHY}.")
        return
    if cpu not in board_facts.USB_OTG_PORT_CPUS:
        die(f"{where}.otg_port is accepted on cpu {', '.join(board_facts.USB_OTG_PORT_CPUS)} only, "
            f"not '{cpu}': the other chips have one OTG port.")
    if mode not in ("otg", "device"):
        die(f"{where}.otg_port needs usb.mode: otg, got {usb.get('mode')!r}.")
    cdc = usb.get("cdc")
    if not (isinstance(cdc, dict) and cdc.get("enabled")):
        die(f"{where}.otg_port needs usb.cdc.enabled: true: the shell and the way back to the "
            f"USB-Serial-JTAG console go through it.")
    if not isinstance(port, dict) or sorted(port) != sorted(board_facts.USB_OTG_PORT_KEYS):
        die(f"{where}.otg_port must be a mapping with exactly "
            f"{', '.join(board_facts.USB_OTG_PORT_KEYS)}, got {port!r}.")
    if port["speed"] != board_facts.USB_OTG_PORT_SPEED:
        die(f"{where}.otg_port.speed must be {board_facts.USB_OTG_PORT_SPEED!r} (the high-speed "
            f"controller is not written), got {port['speed']!r}.")
    phy = port["phy"]
    if isinstance(phy, bool) or phy != board_facts.USB_OTG_PORT_PHY:
        die(f"{where}.otg_port.phy must be {board_facts.USB_OTG_PORT_PHY} (GPIO24/25; PHY 1 is "
            f"GPIO26/27 and is not written), got {phy!r}.")
    claim = board_facts.USB_OTG_PORT_PHY_PINS[phy]
    others = list(_declared_pins({k: v for k, v in board.items() if k != "usb"}, ""))
    for pin in claim:
        for other_pin, owner in others:
            if other_pin == pin:
                die(f"{where}.otg_port: GPIO{pin} (USB PHY {phy}) is also claimed by {owner}; "
                    f"two sections cannot share one pin.")


def validate_wifi(board: dict, yaml_path: Path) -> None:
    wifi = board.get("wifi")
    where = f"'{yaml_path}' wifi"
    cpu = board["cpu"]
    if wifi is None or isinstance(wifi, bool):
        if wifi is True and cpu in board_facts.WIFI_HOSTED_CPUS:
            die(f"{where}: `wifi: true` means the chip's own radio and cpu {cpu} has none. "
                f"Declare the companion's link as a mapping with wifi.transport "
                f"({', '.join(board_facts.WIFI_TRANSPORTS)}).")
        return
    if not isinstance(wifi, dict):
        die(f"{where} must be true, false or a mapping with wifi.transport, got {wifi!r}.")
    unknown = sorted(k for k in wifi if k not in board_facts.WIFI_HOSTED_KEYS)
    if unknown:
        hints = []
        for k in unknown:
            close = difflib.get_close_matches(str(k), board_facts.WIFI_HOSTED_KEYS, n=1, cutoff=0.6)
            hints.append(f"wifi.{k}" + (f" (did you mean 'wifi.{close[0]}'?)" if close else ""))
        die(f"{where} has unknown key(s): {', '.join(hints)}. "
            f"Valid: {', '.join(board_facts.WIFI_HOSTED_KEYS)}")
    transport = wifi.get("transport")
    if transport not in board_facts.WIFI_TRANSPORTS:
        die(f"{where}.transport must be one of {', '.join(board_facts.WIFI_TRANSPORTS)}, "
            f"got {transport!r}.")
    if cpu not in board_facts.WIFI_HOSTED_CPUS:
        die(f"{where}.transport {transport} is built and run on cpu "
            f"{', '.join(board_facts.WIFI_HOSTED_CPUS)} only, not '{cpu}'.")
    if wifi.get("companion") not in board_facts.WIFI_COMPANIONS:
        die(f"{where}.companion must be one of {', '.join(board_facts.WIFI_COMPANIONS)}, "
            f"got {wifi.get('companion')!r}.")
    if wifi.get("slot") != board_facts.WIFI_HOSTED_SLOT or isinstance(wifi.get("slot"), bool):
        die(f"{where}.slot must be {board_facts.WIFI_HOSTED_SLOT} (slot 0 is the SD card's), "
            f"got {wifi.get('slot')!r}.")
    width = wifi.get("width")
    if isinstance(width, bool) or width not in board_facts.WIFI_HOSTED_WIDTHS:
        die(f"{where}.width must be 1 or 4, got {width!r}.")
    keys = ("clk_pin", "cmd_pin", *board_facts.WIFI_HOSTED_DATA_PINS[:width], "reset_pin")
    pins = {}
    for key in keys:
        pin = wifi.get(key)
        if isinstance(pin, bool) or not isinstance(pin, int) or not 0 <= pin <= 54:
            die(f"{where}.{key} must be an integer GPIO in 0..54 for width {width}, "
                f"got {pin!r}.")
        pins[key] = pin
    seen: dict = {}
    for key, pin in pins.items():
        if pin in seen:
            die(f"{where}.{key} and {where}.{seen[pin]} are the same GPIO ({pin}).")
        seen[pin] = key
    if not isinstance(wifi.get("reset_active_high"), bool):
        die(f"{where}.reset_active_high must be true or false, "
            f"got {wifi.get('reset_active_high')!r}.")
    freq = wifi.get("freq_khz")
    if isinstance(freq, bool) or freq not in board_facts.WIFI_HOSTED_FREQS_KHZ:
        die(f"{where}.freq_khz must be one of "
            f"{', '.join(map(str, board_facts.WIFI_HOSTED_FREQS_KHZ))}, got {freq!r}.")
    others = list(_declared_pins({k: v for k, v in board.items() if k != "wifi"}, ""))
    mine = dict(pins)
    for reserved in board_facts.WIFI_HOSTED_RESERVED_PINS:
        mine[f"reserved GPIO{reserved}"] = reserved
    for key, pin in mine.items():
        for other_pin, owner in others:
            if other_pin == pin:
                label = key if key.startswith("reserved") else f"wifi.{key}"
                die(f"{where}: GPIO{pin} ({label}) is also claimed by {owner}. The companion's "
                    f"link pins and GPIO6 (C6_IO2) belong to the ESP32-C6 link; two "
                    f"peripherals cannot share one pin.")


def validate_companions(board: dict, yaml_path: Path) -> None:
    entries = board.get("companions")
    where = f"'{yaml_path}' companions"
    hosted = board_facts.wifi_hosted(board)
    if entries is None:
        if hosted:
            die(f"{where}: `wifi.transport: {hosted['transport']}` implies a companion chip "
                f"and the board declares no `companions:` entry for it. Add one with "
                f"transport: wifi, update and image from firmware/catalogue.yaml.")
        return
    if not isinstance(entries, list) or not entries:
        die(f"{where} must be a non-empty list of mappings, got {entries!r}.")
    if len(entries) > board_facts.COMPANION_MAX:
        die(f"{where} lists {len(entries)} entries, at most {board_facts.COMPANION_MAX}.")
    try:
        catalogue = firmware.load_catalogue()
    except firmware.CatalogueError as exc:
        die(str(exc))
    ids = set()
    seen_transports = {}
    for i, entry in enumerate(entries):
        at = f"{where}[{i}]"
        if not isinstance(entry, dict):
            die(f"{at} must be a mapping, got {entry!r}.")
        unknown = sorted(k for k in entry if k not in board_facts.COMPANION_KEYS)
        if unknown:
            hints = []
            for k in unknown:
                close = difflib.get_close_matches(str(k), board_facts.COMPANION_KEYS, n=1,
                                                  cutoff=0.6)
                hints.append(f"companions.{k}" + (f" (did you mean '{close[0]}'?)" if close else ""))
            die(f"{at} has unknown key(s): {', '.join(hints)}. "
                f"Valid: {', '.join(board_facts.COMPANION_KEYS)}")
        for key in board_facts.COMPANION_REQUIRED_KEYS:
            if not isinstance(entry.get(key), str) or not entry[key]:
                die(f"{at}.{key} is required and must be a string, got {entry.get(key)!r}.")
        cid = entry["id"]
        if not re.fullmatch(board_facts.COMPANION_ID, cid):
            die(f"{at}.id must match {board_facts.COMPANION_ID}, got {cid!r}.")
        if cid in ids:
            die(f"{at}.id '{cid}' is declared twice; each companion has its own id.")
        ids.add(cid)
        if entry["role"] not in board_facts.COMPANION_ROLES:
            die(f"{at}.role must be one of {', '.join(board_facts.COMPANION_ROLES)}, "
                f"got {entry['role']!r}.")
        transport = entry["transport"]
        if transport not in board_facts.COMPANION_TRANSPORTS:
            die(f"{at}.transport must name the block carrying the link, one of "
                f"{', '.join(board_facts.COMPANION_TRANSPORTS)}, got {transport!r}.")
        if not board.get(transport):
            die(f"{at}.transport names the block '{transport}' and the board does not "
                f"declare it.")
        if transport == board_facts.COMPANION_TRANSPORT_WIFI and not hosted:
            die(f"{at}.transport 'wifi' is a companion link only when the block is a "
                f"mapping with wifi.transport ({', '.join(board_facts.WIFI_TRANSPORTS)}).")
        if transport in seen_transports:
            die(f"{at}.transport 'wifi' is already carried by {seen_transports[transport]}: one "
                f"companion per transport link.")
        seen_transports[transport] = at
        if hosted and entry["chip"] != hosted.get("companion"):
            die(f"{at}.chip {entry['chip']!r} is not the chip wifi.companion names "
                f"({hosted.get('companion')!r}).")
        if entry["update"] not in board_facts.COMPANION_BACKENDS:
            die(f"{at}.update must be one of {', '.join(board_facts.COMPANION_BACKENDS)}, "
                f"got {entry['update']!r}.")
        image = catalogue.get(entry["image"])
        if image is None:
            die(f"{at}.image {entry['image']!r} is not in firmware/catalogue.yaml "
                f"({', '.join(sorted(catalogue))}).")
        if image["status"] != firmware.STATUS_SHIPPED:
            die(f"{at}.image {entry['image']!r} is only planned in the catalogue: it has no "
                f"image to update to.")
        if image["backend"] != entry["update"] or image["chip"] != entry["chip"]:
            die(f"{at}: image {entry['image']!r} is a {image['chip']} image for backend "
                f"{image['backend']}, the entry says chip {entry['chip']} and update "
                f"{entry['update']}.")
        if entry["version"] != image["version"]:
            die(f"{at}.version {entry['version']!r} differs from the catalogue's "
                f"{image['version']!r} for {entry['image']}: the pinned version and the "
                f"image move together.")
        if "max_size" in entry:
            size = entry["max_size"]
            if isinstance(size, bool) or not isinstance(size, int) or size <= 0:
                die(f"{at}.max_size must be a positive integer, got {size!r}.")
    if hosted and not any(e["transport"] == board_facts.COMPANION_TRANSPORT_WIFI
                          for e in entries):
        die(f"{where}: `wifi.transport: {hosted['transport']}` implies a companion chip and "
            f"no entry has transport: wifi.")


POWER_KEYS = {"screen_off_s", "wake_pin"}
SCREEN_OFF_MAX_S = 86400


def validate_wake_pin(board: dict, wp, yaml_path: Path) -> None:
    if not isinstance(wp, dict):
        die(f"'{yaml_path}' power.wake_pin must be a mapping "
            f"{{pin: N, active_low: bool}}, got {wp!r}.")
    unknown = sorted(str(k) for k in wp if k not in board_facts.WAKE_PIN_KEYS)
    if unknown:
        die(f"'{yaml_path}' power.wake_pin declares unknown key(s): "
            f"{', '.join(unknown)}. Valid: {', '.join(board_facts.WAKE_PIN_KEYS)}")
    pin = wp.get("pin")
    if isinstance(pin, bool) or not isinstance(pin, int):
        die(f"'{yaml_path}' power.wake_pin.pin must be an integer GPIO number, got {pin!r}.")
    if "active_low" in wp and not isinstance(wp["active_low"], bool):
        die(f"'{yaml_path}' power.wake_pin.active_low must be true or false, "
            f"got {wp['active_low']!r}.")
    cpu = board["cpu"]
    rtc = board_facts.RTC_WAKE_PINS.get(cpu)
    if rtc is None:
        die(f"'{yaml_path}' power.wake_pin is set but deep sleep is only implemented "
            f"for {', '.join(sorted(board_facts.RTC_WAKE_PINS))}, not '{cpu}'.")
    if pin not in rtc:
        die(f"'{yaml_path}' power.wake_pin.pin is {pin}, which is not an RTC GPIO on "
            f"{cpu}: a deep-sleep wake pin must be one of "
            f"{', '.join(str(p) for p in sorted(rtc))}.")


def validate_power(board: dict, yaml_path: Path) -> None:
    power = board.get("power")
    if power is None:
        return
    if not isinstance(power, dict):
        die(f"'{yaml_path}' board.power must be a mapping, got {power!r}.")
    unknown = sorted(k for k in power if k not in POWER_KEYS)
    if unknown:
        hints = []
        for k in unknown:
            close = difflib.get_close_matches(str(k), sorted(POWER_KEYS), n=1, cutoff=0.6)
            hints.append(f"power.{k}" + (f" (did you mean 'power.{close[0]}'?)" if close else ""))
        die(f"'{yaml_path}' declares unknown power key(s): {', '.join(hints)}. "
            f"Valid: {', '.join(sorted(POWER_KEYS))}")
    if "wake_pin" in power:
        validate_wake_pin(board, power["wake_pin"], yaml_path)
    if "screen_off_s" not in power:
        return
    v = power["screen_off_s"]
    if isinstance(v, bool) or not isinstance(v, int) or not 0 <= v <= SCREEN_OFF_MAX_S:
        die(f"'{yaml_path}' power.screen_off_s must be an integer in "
            f"0..{SCREEN_OFF_MAX_S} seconds (0 disables), got {v!r}.")
    if v > 0:
        if not board.get("display"):
            die(f"'{yaml_path}' power.screen_off_s is {v} but the board declares no "
                f"display: there is no screen to turn off.")
        if not has_source(board):
            die(f"'{yaml_path}' power.screen_off_s is {v} but the board declares no "
                f"keyboard_matrix, buttons or encoder: nothing could wake the screen.")


def validate_backlight(board: dict, yaml_path: Path) -> None:
    disp = board.get("display")
    if not isinstance(disp, dict) or "backlight" not in disp:
        return
    bl = disp["backlight"]
    if not isinstance(bl, dict):
        die(f"'{yaml_path}' display.backlight must be a mapping, got {bl!r}.")
    keys = board_facts.BACKLIGHT_KEYS
    unknown = sorted(k for k in bl if k not in keys)
    if unknown:
        hints = []
        for k in unknown:
            close = difflib.get_close_matches(str(k), sorted(keys), n=1, cutoff=0.6)
            hints.append(f"display.backlight.{k}"
                         + (f" (did you mean 'display.backlight.{close[0]}'?)" if close else ""))
        die(f"'{yaml_path}' declares unknown backlight key(s): {', '.join(hints)}. "
            f"Valid: {', '.join(sorted(keys))}")
    if board_facts.display_bl_pin(disp) < 0:
        die(f"'{yaml_path}' declares display.backlight but display.bl_pin is not set: "
            f"there is no backlight line to drive.")
    mode = bl.get("mode", board_facts.DEFAULT_BACKLIGHT_MODE)
    if mode not in board_facts.BACKLIGHT_MODES:
        die(f"'{yaml_path}' display.backlight.mode must be one of "
            f"{', '.join(board_facts.BACKLIGHT_MODES)}, got {mode!r}.")
    if "active_low" in bl and not isinstance(bl["active_low"], bool):
        die(f"'{yaml_path}' display.backlight.active_low must be true or false, "
            f"got {bl['active_low']!r}.")
    if "pwm_freq_hz" in bl:
        f = bl["pwm_freq_hz"]
        lo, hi = board_facts.BACKLIGHT_PWM_FREQ_MIN_HZ, board_facts.BACKLIGHT_PWM_FREQ_MAX_HZ
        if isinstance(f, bool) or not isinstance(f, int) or not lo <= f <= hi:
            die(f"'{yaml_path}' display.backlight.pwm_freq_hz must be an integer in "
                f"{lo}..{hi} Hz, got {f!r}.")
        if mode != "pwm":
            die(f"'{yaml_path}' display.backlight.pwm_freq_hz is set but "
                f"display.backlight.mode is {mode!r}: only mode pwm has a frequency.")


SD_INTERFACES = ("spi", "sdmmc")
SDMMC_CPUS = ("esp32p4",)
LDO_CPUS = ("esp32p4",)
SDMMC_FREQS_KHZ = (20000, 40000)
SDMMC_DATA_PINS = ("d0_pin", "d1_pin", "d2_pin", "d3_pin")


def validate_sd_card(board: dict, sd: dict, yaml_path: Path) -> None:
    where = f"'{yaml_path}' sd_card"
    if not isinstance(sd, dict):
        die(f"{where} must be a mapping, got {sd!r}.")
    if board.get("has_sd") is False:
        die(f"{where} is declared but has_sd is false: a board with an SD card has one.")
    interface = sd.get("interface", "spi")
    if interface not in SD_INTERFACES:
        die(f"{where}.interface must be one of {', '.join(SD_INTERFACES)}, got {interface!r}.")
    if "ldo_chan" in sd and board["cpu"] not in LDO_CPUS:
        die(f"{where}.ldo_chan: cpu '{board['cpu']}' has no on-chip LDO.")
    freq = sd.get("freq_khz", 20000)
    if isinstance(freq, bool) or freq not in SDMMC_FREQS_KHZ:
        die(f"{where}.freq_khz must be one of {', '.join(map(str, SDMMC_FREQS_KHZ))}, "
            f"got {freq!r}.")
    if interface == "spi":
        return
    if board["cpu"] not in SDMMC_CPUS:
        die(f"{where}.interface sdmmc is built and run on cpu {', '.join(SDMMC_CPUS)} only, "
            f"not '{board['cpu']}'.")
    if "spi_id" in sd:
        die(f"{where}.spi_id is an SPI key and does not belong with interface sdmmc.")
    width = sd.get("width")
    if isinstance(width, bool) or width not in (1, 4):
        die(f"{where}.width must be 1 or 4, got {width!r}.")
    slot = sd.get("slot")
    if isinstance(slot, bool) or slot not in (0, 1):
        die(f"{where}.slot must be 0 or 1, got {slot!r}.")
    pins = {"clk_pin": sd.get("clk_pin"), "cmd_pin": sd.get("cmd_pin")}
    for key in SDMMC_DATA_PINS[:width]:
        pins[key] = sd.get(key)
    for key, pin in pins.items():
        if isinstance(pin, bool) or not isinstance(pin, int) or not 0 <= pin <= 54:
            die(f"{where}.{key} must be an integer GPIO in 0..54 for width {width}, "
                f"got {pin!r}.")
    seen: dict = {}
    for key, pin in pins.items():
        if pin in seen:
            die(f"{where}.{key} and {where}.{seen[pin]} are the same GPIO ({pin}).")
        seen[pin] = key
    cd = sd.get("cd_pin", -1)
    if isinstance(cd, bool) or not isinstance(cd, int) or not -1 <= cd <= 54:
        die(f"{where}.cd_pin must be -1 or a GPIO in 0..54, got {cd!r}.")
    chan = sd.get("ldo_chan")
    if chan is not None:
        if isinstance(chan, bool) or not isinstance(chan, int) or not 1 <= chan <= 4:
            die(f"{where}.ldo_chan must be an LDO channel in 1..4, got {chan!r}.")
        if sd.get("ldo_mv") != 3300:
            die(f"{where}.ldo_mv must be 3300 (the card's VDD; no 1.8 V signalling here), "
                f"got {sd.get('ldo_mv')!r}.")
    elif "ldo_mv" in sd:
        die(f"{where}.ldo_mv is set without ldo_chan.")


def _dsi_int(disp: dict, key: str, yaml_path: Path, lo: int, hi: int) -> int:
    v = disp.get(key)
    if isinstance(v, bool) or not isinstance(v, int) or not lo <= v <= hi:
        die(f"'{yaml_path}' display.{key} must be an integer in {lo}..{hi}, got {v!r}.")
    return v


# Pins the plain ESP32 cannot be asked to drive low before the VFS is up:
# output-capable GPIOs are 0..33, 6..11 carry the flash, and the strapping
# pins decide the boot mode at reset.
HOLD_LOW_CPUS = ("esp32",)
ESP32_OUTPUT_PINS = range(0, 34)
ESP32_FLASH_PINS = range(6, 12)
ESP32_STRAPPING_PINS = (0, 2, 5, 12, 15)


def validate_wifi_min_free_internal(board: dict, yaml_path: Path) -> None:
    floor = board.get("wifi_min_free_internal")
    if floor is None:
        return
    where = f"'{yaml_path}' wifi_min_free_internal"
    if isinstance(floor, bool) or not isinstance(floor, int) or floor <= 0:
        die(f"{where} must be a positive integer number of bytes, got {floor!r}.")
    if not board_facts.has_wifi(board):
        die(f"{where} is declared on a board with no WiFi radio.")


def validate_wifi_threshold(board: dict, yaml_path: Path, key: str, low: int, high: int | None) -> None:
    value = board.get(key)
    if value is None:
        return
    where = f"'{yaml_path}' {key}"
    if isinstance(value, bool) or not isinstance(value, int) or value < low or \
            (high is not None and value > high):
        bound = f"between {low} and {high}" if high is not None else f"at least {low}"
        die(f"{where} must be an integer {bound}, got {value!r}.")
    if not board_facts.has_wifi(board):
        die(f"{where} is declared on a board with no WiFi radio.")


# sdkconfig.defaults tunes the radio through CONFIG_ESP_WIFI_*. On a chip with no radio of its
# own ESP-IDF derives those from the WIFI_RMT_* symbols of the remote radio, which would silently
# keep their own defaults and contradict sdkconfig.defaults at the next build. Same values, new names.
REMOTE_RADIO_LINES = (
    "CONFIG_WIFI_RMT_STATIC_RX_BUFFER_NUM=4",
    "CONFIG_WIFI_RMT_DYNAMIC_RX_BUFFER_NUM=8",
    "CONFIG_WIFI_RMT_DYNAMIC_TX_BUFFER_NUM=8",
    "CONFIG_WIFI_RMT_MGMT_SBUF_NUM=8",
    "# CONFIG_WIFI_RMT_AMPDU_TX_ENABLED is not set",
    "# CONFIG_WIFI_RMT_AMPDU_RX_ENABLED is not set",
    "# CONFIG_WIFI_RMT_IRAM_OPT is not set",
    "# CONFIG_WIFI_RMT_RX_IRAM_OPT is not set",
    "# CONFIG_WIFI_RMT_ENABLE_WPA3_OWE_SOFTAP is not set",
)

OCTAL_FLASH_SYMBOLS = ("CONFIG_ESPTOOLPY_OCT_FLASH", "CONFIG_ESPTOOLPY_FLASHMODE_OPI",
                       "CONFIG_ESPTOOLPY_FLASHMODE_OCT")
RAM04_SYMBOLS = ("CONFIG_SPI_FLASH_ROM_IMPL", "CONFIG_ESP32S3_DATA_CACHE_16KB",
                 "CONFIG_ESP32S3_DATA_CACHE_32KB", "CONFIG_ESP32S3_DATA_CACHE_64KB")
OCTAL_FLASH_DRIVER = "CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP"


def validate_flash_and_dcache(board: dict, yaml_path: Path) -> None:
    cpu = board.get("cpu")
    raw = [kconfig_symbol(kv) for kv in board.get("kconfig", [])]
    for sym in raw:
        if sym in RAM04_SYMBOLS:
            die(f"'{yaml_path}' sets {sym} through a raw kconfig entry: use the typed "
                "key (flash_driver, dcache_kb), which is validated against the target.")
        if sym == OCTAL_FLASH_DRIVER:
            die(f"'{yaml_path}' sets {sym} through a raw kconfig entry: use the typed "
                "key flash_mode. An octal flash without this driver never boots.")
    if "flash_mode" in board:
        fm = board["flash_mode"]
        if fm not in ("quad", "octal"):
            die(f"'{yaml_path}' flash_mode must be 'quad' or 'octal', got {fm!r}.")
        if cpu != "esp32s3":
            die(f"'{yaml_path}' sets flash_mode but cpu is {cpu!r}: only the ESP32-S3 "
                "runs from octal flash.")
        if fm == "quad" and any(sym in OCTAL_FLASH_SYMBOLS for sym in raw):
            die(f"'{yaml_path}' sets flash_mode: quad and an octal flash kconfig entry.")
        if fm == "octal" and board.get("flash_driver") == "rom":
            die(f"'{yaml_path}' sets flash_driver: rom on an octal flash (flash_mode: "
                "octal): the ROM driver does not support it.")
    if "flash_driver" in board:
        fd = board["flash_driver"]
        if fd not in ("rom", "idf"):
            die(f"'{yaml_path}' flash_driver must be 'rom' or 'idf', got {fd!r}.")
        if fd == "rom":
            if cpu != "esp32s3":
                die(f"'{yaml_path}' sets flash_driver: rom but cpu is {cpu!r}: only the "
                    "ESP32-S3 ROM carries the SPI flash driver this selects.")
            if any(sym in OCTAL_FLASH_SYMBOLS for sym in raw):
                die(f"'{yaml_path}' sets flash_driver: rom on an octal flash: the ROM "
                    "driver does not support it.")
    if "dcache_kb" in board:
        dc = board["dcache_kb"]
        if isinstance(dc, bool) or not isinstance(dc, int) or dc not in (16, 32, 64):
            die(f"'{yaml_path}' dcache_kb must be 16, 32 or 64, got {dc!r}.")
        if cpu != "esp32s3":
            die(f"'{yaml_path}' sets dcache_kb but cpu is {cpu!r}: the data cache size "
                "is an ESP32-S3 option.")


# The chips whose flash clock ESP-IDF divides to 40 and 80 MHz; the others have 60 or 64.
FLASH_MHZ_CPUS = VALID_CPUS - {"esp32c2", "esp32h2"}
# Same choices as the typed keys, other values included (QOUT, 26 MHz, -O0...).
SPEED_RAW = {
    "flash_read": re.compile(r"CONFIG_ESPTOOLPY_FLASHMODE(_(?:QIO|QOUT|DIO|DOUT))?"),
    "flash_mhz": re.compile(r"CONFIG_ESPTOOLPY_FLASHFREQ(_\w+)?"),
    "optimize": re.compile(r"CONFIG_COMPILER_OPTIMIZATION_(DEBUG|SIZE|PERF|NONE)"),
    "asserts": re.compile(r"CONFIG_COMPILER_OPTIMIZATION_ASSERTION(S_\w+|_LEVEL)"),
}
ESP32_PSRAM_80M = "CONFIG_SPIRAM_SPEED_80M"


def validate_speed_keys(board: dict, yaml_path: Path) -> None:
    cpu = board.get("cpu")
    raw = [kconfig_symbol(kv) for kv in board.get("kconfig", [])]
    for sym in raw:
        for key, pattern in SPEED_RAW.items():
            if pattern.fullmatch(sym):
                die(f"'{yaml_path}' sets {sym} through a raw kconfig entry: use the typed key {key}, "
                    "which is validated against the target.")
    for key, values in board_facts.SPEED_CHOICES.items():
        if key not in board:
            continue
        value = board[key]
        if not any(type(value) is type(v) and value == v for v in values):
            die(f"'{yaml_path}' {key} must be {' or '.join(str(v) for v in values)}, got {value!r}.")
        if cpu in ARM_CPUS:
            die(f"'{yaml_path}' sets {key} but cpu is {cpu!r}: that chip runs DuneOS's own flash driver, "
                "which finds the read mode itself, and one set of compiler flags.")
    if board.get("flash_read") == "qio" and (
            board.get("flash_mode") == "octal" or any(sym in OCTAL_FLASH_SYMBOLS for sym in raw)):
        die(f"'{yaml_path}' sets flash_read: qio on an octal flash (flash_mode: octal), which is read "
            "eight lines wide.")
    if "flash_mhz" in board:
        mhz = board["flash_mhz"]
        if cpu not in FLASH_MHZ_CPUS:
            die(f"'{yaml_path}' sets flash_mhz but cpu is {cpu!r}, whose flash clock is neither 40 nor 80 MHz.")
        if mhz == 80 and board.get("chip_rev_min") == "0.0":
            die(f"'{yaml_path}' sets flash_mhz: 80 with chip_rev_min \"0.0\": that ESP32-P4 revision reads "
                "its flash at 40 MHz at most.")
        if mhz == 40 and cpu == "esp32" and ESP32_PSRAM_80M in raw:
            die(f"'{yaml_path}' sets flash_mhz: 40 and {ESP32_PSRAM_80M}: on the ESP32 the PSRAM shares the "
                "flash clock, and runs at 80 MHz only with the flash at 80.")


def validate_exec_keep(board: dict, yaml_path: Path) -> None:
    value = board.get("exec_keep_bytes")
    if value is None:
        return
    where = f"'{yaml_path}' exec_keep_bytes"
    if isinstance(value, bool) or not isinstance(value, int) or not 1 <= value <= 131072:
        die(f"{where} must be an integer between 1 and 131072, got {value!r}.")
    if board["cpu"] != "esp32":
        die(f"{where} is declared on a board whose cpu is not the plain ESP32.")
PIN_GROUP_NAME_RE = re.compile(r"^[a-z][a-z0-9_]*$")
_SECTION_OWNER_RE = re.compile(r"^(uart|i2c)\[(\d+)\]")


def _find_pin_group_keys(node, owner: str):
    if isinstance(node, dict):
        for key, value in node.items():
            here = f"{owner}.{key}" if owner else str(key)
            if key == "pin_group":
                yield here
            else:
                yield from _find_pin_group_keys(value, here)
    elif isinstance(node, list):
        for i, item in enumerate(node):
            yield from _find_pin_group_keys(item, f"{owner}[{i}]")


def validate_pin_groups(board: dict, yaml_path: Path) -> None:
    where = f"'{yaml_path}'"
    decl = board.get("pin_groups")
    if decl is not None and not isinstance(decl, dict):
        die(f"{where} pin_groups must map a group name to its properties, got {decl!r}.")
    decl = decl or {}
    for name, props in decl.items():
        if not isinstance(name, str) or not PIN_GROUP_NAME_RE.match(name):
            die(f"{where} pin_groups: group name {name!r} must be lower case letters, "
                f"digits and underscores, starting with a letter.")
        if props is not None and not isinstance(props, dict):
            die(f"{where} pin_groups.{name} must be a mapping, got {props!r}.")
        extra = sorted(set(props or {}) - {"idle_pull"})
        if extra:
            die(f"{where} pin_groups.{name} has unknown key(s) {', '.join(extra)}; "
                f"valid: idle_pull")
        pull = (props or {}).get("idle_pull", "none")
        if pull not in board_facts.PIN_GROUP_PULLS:
            die(f"{where} pin_groups.{name}.idle_pull must be one of "
                f"{', '.join(board_facts.PIN_GROUP_PULLS)}, got {pull!r}.")

    for section in ("uart", "i2c"):
        for i, entry in enumerate(board.get(section) or []):
            if not isinstance(entry, dict) or "pin_group" not in entry:
                continue
            owner = f"{section}[{i}] (id {entry.get('id')})"
            group = entry["pin_group"]
            if group not in decl:
                die(f"{where} {owner} names pin_group {group!r}, which pin_groups does not "
                    f"declare (declared: {', '.join(decl) or 'none'}).")
            if section == "uart" and entry.get("id") == 0:
                die(f"{where} {owner} cannot join pin_group {group!r}: the kernel uses UART0 "
                    f"as its console and takes its pins at boot.")
            if section == "i2c" and entry.get("id") != 0:
                die(f"{where} {owner} cannot join pin_group {group!r}: the kernel I2C stack "
                    f"serves bus 0 only.")
            if section == "i2c":
                codec = (board.get("audio") or {}).get("codec")
                if isinstance(codec, dict) and codec.get("i2c_id") == entry.get("id"):
                    die(f"{where} {owner} cannot join pin_group {group!r}: audio.codec "
                        f"uses this bus from the kernel.")
                for k, exp in enumerate(board.get("gpio_expanders") or []):
                    if isinstance(exp, dict) and exp.get("i2c_id", 0) == entry.get("id"):
                        die(f"{where} {owner} cannot join pin_group {group!r}: "
                            f"gpio_expanders[{k}] uses this bus from the kernel.")

    for key, value in board.items():
        if key in ("uart", "i2c", "pin_groups"):
            continue
        for owner in _find_pin_group_keys(value, str(key)):
            die(f"{where} {owner}: pin_group is accepted on uart and i2c entries only.")

    claims: dict = {}
    for section in ("uart", "i2c"):
        for i, entry in enumerate(board.get(section) or []):
            if not isinstance(entry, dict):
                continue
            label = f"{section}[{i}] (id {entry.get('id')})"
            for pin, _ in _declared_pins(entry, ""):
                claims.setdefault(pin, []).append((label, entry.get("pin_group")))
    for pin, owners in sorted(claims.items()):
        for a in range(len(owners)):
            for b in range(a + 1, len(owners)):
                if owners[a][1] is None or owners[a][1] != owners[b][1]:
                    die(f"{where}: GPIO{pin} is claimed by {owners[a][0]} and {owners[b][0]} "
                        f"without a shared pin_group; two sections cannot share one pin "
                        f"unless both name the same group.")

    rest = {k: v for k, v in board.items() if k != "pin_groups"}
    for group in board_facts.pin_groups(board):
        if len(group["members"]) < 2:
            die(f"{where} pin_groups.{group['name']} has {len(group['members'])} member(s): "
                f"a group needs two or more uart/i2c entries naming it with "
                f"pin_group: {group['name']}.")
        for pin, owner in _declared_pins(rest, ""):
            if pin not in group["pins"]:
                continue
            m = _SECTION_OWNER_RE.match(owner)
            if m and (board.get(m.group(1)) or [])[int(m.group(2))].get("pin_group") == group["name"]:
                continue
            die(f"{where} pin_groups.{group['name']}: GPIO{pin} is also claimed by {owner}, "
                f"a section outside the group; a group's pins belong to its members alone.")


def validate_hold_low_pins(board: dict, yaml_path: Path) -> None:
    low = board.get("hold_low_pins")
    if low is None:
        return
    where = f"'{yaml_path}' hold_low_pins"
    cpu = board["cpu"]
    if cpu not in HOLD_LOW_CPUS:
        die(f"{where} is accepted on cpu {', '.join(HOLD_LOW_CPUS)} only, not '{cpu}': "
            f"that is the only pin table written.")
    if (not isinstance(low, list) or not low
            or not all(isinstance(p, int) and not isinstance(p, bool) for p in low)):
        die(f"{where} must be a non-empty list of GPIO numbers, got {low!r}.")
    if len(set(low)) != len(low):
        die(f"{where} lists a pin twice: {low!r}.")
    for pin in low:
        if pin not in ESP32_OUTPUT_PINS:
            die(f"{where}: GPIO{pin} is not an output-capable pin of the esp32 (0..33).")
        if pin in ESP32_FLASH_PINS:
            die(f"{where}: GPIO{pin} carries the flash on the esp32.")
        if pin in ESP32_STRAPPING_PINS:
            die(f"{where}: GPIO{pin} is a strapping pin of the esp32; driving it at boot "
                f"can stop the next boot.")
    others = list(_declared_pins({k: v for k, v in board.items() if k != "hold_low_pins"}, ""))
    for pin in low:
        for other_pin, owner in others:
            if other_pin == pin:
                die(f"{where}: GPIO{pin} is also claimed by {owner}; two sections "
                    f"cannot share one pin.")


def validate_display(board: dict, yaml_path: Path) -> None:
    disp = board.get("display")
    if not isinstance(disp, dict):
        return
    if board_facts.display_is_dsi(disp):
        if "invert" in disp:
            die(f"'{yaml_path}' display.invert is not accepted on a bus: mipi_dsi display.")
    else:
        board_facts.display_invert(disp)
    if "corner_radius" in disp:
        board_facts.display_corner_radius(disp)
    if "bus" not in disp:
        return
    bus = board_facts.display_bus(disp)
    if bus not in board_facts.DISPLAY_BUSES:
        die(f"'{yaml_path}' display.bus must be one of "
            f"{', '.join(board_facts.DISPLAY_BUSES)}, got {bus!r}.")
    if bus != board_facts.BUS_MIPI_DSI:
        return
    if board["cpu"] != "esp32p4":
        die(f"'{yaml_path}' display.bus is mipi_dsi on cpu {board['cpu']}: only the "
            f"esp32p4 has a MIPI-DSI host.")
    if int(board.get("psram_size_mb", 0) or 0) <= 0:
        die(f"'{yaml_path}' declares a mipi_dsi display but no psram_size_mb: the "
            f"logical back-buffer and the scan-out buffer live in PSRAM.")
    keys = board_facts.DSI_KEYS
    unknown = sorted(k for k in disp if k not in keys)
    if unknown:
        hints = []
        for k in unknown:
            close = difflib.get_close_matches(str(k), sorted(keys), n=1, cutoff=0.6)
            hints.append(f"display.{k}"
                         + (f" (did you mean 'display.{close[0]}'?)" if close else ""))
        die(f"'{yaml_path}' declares unknown display key(s) for a mipi_dsi panel: "
            f"{', '.join(hints)}. Valid: {', '.join(sorted(keys))}")
    for k in ("driver", "width", "height", "panel_width", "panel_height", "lanes",
              "lane_rate_mbps", "dpi_clock_hz", *board_facts.DSI_TIMING_KEYS,
              "phy_ldo_channel", "phy_ldo_mv", "rst_pin", "bl_pin"):
        if k not in disp:
            die(f"'{yaml_path}' display.{k} is required for a mipi_dsi panel.")
    if disp["lanes"] not in board_facts.DSI_LANES or isinstance(disp["lanes"], bool):
        die(f"'{yaml_path}' display.lanes must be one of "
            f"{', '.join(str(n) for n in board_facts.DSI_LANES)}, got {disp['lanes']!r}.")
    rot = disp.get("rotation", 0)
    if isinstance(rot, bool) or not isinstance(rot, int) or not 0 <= rot <= board_facts.ROTATION_MAX:
        die(f"'{yaml_path}' display.rotation must be a quarter-turn count in "
            f"0..{board_facts.ROTATION_MAX}, got {rot!r}.")
    for k in ("width", "height", "panel_width", "panel_height"):
        _dsi_int(disp, k, yaml_path, 1, 0xFFFF)
    if disp["width"] > board_facts.FB_MAX_WIDTH:
        die(f"'{yaml_path}' display.width {disp['width']} is above {board_facts.FB_MAX_WIDTH}: "
            f"fb_info_t.stride is a uint16_t holding width * 2.")
    want = board_facts.dsi_fb_size(disp)
    if (disp["width"], disp["height"]) != want:
        die(f"'{yaml_path}' display.width x height is {disp['width']}x{disp['height']} but a "
            f"{disp['panel_width']}x{disp['panel_height']} panel turned by rotation {rot} is "
            f"{want[0]}x{want[1]}: width and height are the size of /dev/fb0 after the rotation.")
    _dsi_int(disp, "lane_rate_mbps", yaml_path, 80, 2500)
    _dsi_int(disp, "dpi_clock_hz", yaml_path, 1_000_000, 200_000_000)
    for k in board_facts.DSI_TIMING_KEYS:
        _dsi_int(disp, k, yaml_path, 1, 0xFFF)
    _dsi_int(disp, "phy_ldo_channel", yaml_path, 1, 4)
    _dsi_int(disp, "phy_ldo_mv", yaml_path, 500, 3300)
    _dsi_int(disp, "rst_pin", yaml_path, -1, 54)
    _dsi_int(disp, "bl_pin", yaml_path, -1, 54)


def _dsi_display_defines(disp: dict) -> list:
    """Display macros of a MIPI-DSI panel. DUNEOS_DISPLAY_ROTATION is the one rotation
    fact: the kernel's fb transform unit is its only consumer."""
    lines = [
        "/* ---------- Display (MIPI-DSI) ---------- */",
        _define("DUNEOS_HAVE_DISPLAY",            1),
        _define("DUNEOS_DISPLAY_BUS_MIPI_DSI",    1),
        _define("DUNEOS_DISPLAY_WIDTH",           disp["width"]),
        _define("DUNEOS_DISPLAY_HEIGHT",          disp["height"]),
        _define("DUNEOS_DISPLAY_NATIVE_COLS",     disp["panel_width"]),
        _define("DUNEOS_DISPLAY_NATIVE_ROWS",     disp["panel_height"]),
        _define("DUNEOS_DISPLAY_ROTATION",        board_facts.display_rotation(disp)),
        _define("DUNEOS_DISPLAY_DSI_LANES",       disp["lanes"]),
        _define("DUNEOS_DISPLAY_DSI_LANE_MBPS",   disp["lane_rate_mbps"]),
        _define("DUNEOS_DISPLAY_DPI_CLOCK_HZ",    disp["dpi_clock_hz"]),
        _define("DUNEOS_DISPLAY_HSYNC_PULSE",     disp["hsync_pulse_width"]),
        _define("DUNEOS_DISPLAY_HSYNC_BACK",      disp["hsync_back_porch"]),
        _define("DUNEOS_DISPLAY_HSYNC_FRONT",     disp["hsync_front_porch"]),
        _define("DUNEOS_DISPLAY_VSYNC_PULSE",     disp["vsync_pulse_width"]),
        _define("DUNEOS_DISPLAY_VSYNC_BACK",      disp["vsync_back_porch"]),
        _define("DUNEOS_DISPLAY_VSYNC_FRONT",     disp["vsync_front_porch"]),
        _define("DUNEOS_DISPLAY_PHY_LDO_CHAN",    disp["phy_ldo_channel"]),
        _define("DUNEOS_DISPLAY_PHY_LDO_MV",      disp["phy_ldo_mv"]),
        _define("DUNEOS_DISPLAY_RST_PIN",         disp["rst_pin"]),
        _define("DUNEOS_DISPLAY_BL_PIN",          board_facts.display_bl_pin(disp)),
    ]
    if board_facts.display_bl_pin(disp) >= 0:
        bl = board_facts.display_backlight(disp)
        lines.append(_define(f"DUNEOS_DISPLAY_BL_MODE_{bl['mode'].upper()}", 1))
        lines.append(_define("DUNEOS_DISPLAY_BL_ACTIVE_LOW", bl["active_low"]))
        if bl["mode"] == "pwm":
            lines.append(_define("DUNEOS_DISPLAY_BL_PWM_FREQ_HZ", bl["pwm_freq_hz"]))
    lines.append("")
    return lines


LED_TYPES = ("gpio", "ws2812", "sk6812")
LED_STRIP_TYPES = ("ws2812", "sk6812")
LED_KEYS = ("id", "pin", "active_high", "type", "size", "order", "max_brightness", "max_ma", "segments", "ring")
LED_SEGMENT_KEYS = ("name", "start", "len", "reverse")
LED_SEGMENT_MAX = 8
LED_RING_KEYS = ("around", "offset", "direction")
LED_RING_DIRECTIONS = ("cw", "ccw")
LED_RING_MAX = 16     # LEDRING_MAX in lib/ledstrip/include/duneos/ledring.h
# Values shared with lib/ledstrip/include/duneos/ledstrip_core.h (test_bspgen_leds.py compares them).
LED_CHIP_IDS = {"ws2812": 0, "sk6812": 1}
LED_ORDER_IDS = {"grb": 0, "rgb": 1, "brg": 2, "rbg": 3, "gbr": 4, "bgr": 5}
LED_STRIP_MAX_SIZE = 512
LED_STRIP_MAX_COUNT = 4
LED_DEFAULT_MAX_MA = 100


def led_strips(board: dict) -> list:
    return [led for led in board.get("leds") or [] if led.get("type") in LED_STRIP_TYPES]


def validate_led_segments(segments, size: int, where: str) -> None:
    """Named runs of a strip, a board fact the apps read (the kernel ignores them)."""
    if not isinstance(segments, list) or not segments:
        die(f"{where}.segments must be a non-empty list, got {segments!r}.")
    if len(segments) > LED_SEGMENT_MAX:
        die(f"{where}.segments declares {len(segments)} segments, at most {LED_SEGMENT_MAX}.")
    names, taken = set(), {}
    for k, seg in enumerate(segments):
        here = f"{where}.segments[{k}]"
        if not isinstance(seg, dict):
            die(f"{here} must be a mapping, got {seg!r}.")
        unknown = sorted(str(key) for key in seg if key not in LED_SEGMENT_KEYS)
        if unknown:
            die(f"{here} declares unknown key(s): {', '.join(unknown)}. "
                f"Valid: {', '.join(LED_SEGMENT_KEYS)}")
        name = seg.get("name")
        if not isinstance(name, str) or not re.fullmatch(r"[a-z][a-z0-9_]*", name):
            die(f"{here}.name must match [a-z][a-z0-9_]*, got {name!r}.")
        if name in names:
            die(f"{here}.name {name!r} is declared twice.")
        names.add(name)
        start, length = seg.get("start"), seg.get("len")
        if isinstance(start, bool) or not isinstance(start, int) or start < 0:
            die(f"{here}.start must be a non-negative integer, got {start!r}.")
        if isinstance(length, bool) or not isinstance(length, int) or length < 1:
            die(f"{here}.len must be an integer >= 1, got {length!r}.")
        if start + length > size:
            die(f"{here}: start {start} + len {length} exceeds the strip's size {size}.")
        if not isinstance(seg.get("reverse", False), bool):
            die(f"{here}.reverse must be true or false, got {seg['reverse']!r}.")
        for px in range(start, start + length):
            if px in taken:
                die(f"{here} overlaps segment {taken[px]!r} at pixel {px}.")
            taken[px] = name


def led_ring(board: dict):
    """(index among the strips, entry) of the strip that declares `ring:`, or None."""
    for n, led in enumerate(led_strips(board)):
        if "ring" in led:
            return n, led
    return None


def led_ring_geometry(led: dict) -> tuple:
    ring = led["ring"]
    return ring.get("offset", 0), ring.get("direction", "cw")


def validate_led_ring(board: dict, led: dict, where: str) -> None:
    ring = led["ring"]
    if not isinstance(ring, dict):
        die(f"{where}.ring must be a mapping, got {ring!r}.")
    unknown = sorted(str(k) for k in ring if k not in LED_RING_KEYS)
    if unknown:
        die(f"{where}.ring declares unknown key(s): {', '.join(unknown)}. "
            f"Valid: {', '.join(LED_RING_KEYS)}")
    if ring.get("around") != "encoder":
        die(f"{where}.ring.around must be 'encoder', got {ring.get('around')!r}.")
    if not board.get("encoder"):
        die(f"{where}.ring.around: the board declares no encoder: to put a ring around.")
    size = led.get("size", 1)
    if size < 2:
        die(f"{where}.ring: a ring needs size of at least 2, got {size!r}.")
    if size > LED_RING_MAX:
        die(f"{where}.ring: a ring has at most {LED_RING_MAX} pixels (lib/ledstrip ledring.h), got {size!r}.")
    offset = ring.get("offset", 0)
    if isinstance(offset, bool) or not isinstance(offset, int) or not 0 <= offset < size:
        die(f"{where}.ring.offset must be an integer in 0..{size - 1}, got {offset!r}.")
    direction = ring.get("direction", "cw")
    if direction not in LED_RING_DIRECTIONS:
        die(f"{where}.ring.direction must be one of {', '.join(LED_RING_DIRECTIONS)}, "
            f"got {direction!r}.")


def validate_leds(board: dict, yaml_path: Path) -> None:
    leds = board.get("leds")
    if leds is None:
        return
    if not isinstance(leds, list):
        die(f"'{yaml_path}' leds must be a list of entries, got {leds!r}.")
    seen = set()
    for i, led in enumerate(leds):
        where = f"'{yaml_path}' leds[{i}]"
        if not isinstance(led, dict):
            die(f"{where} must be a mapping, got {led!r}.")
        unknown = sorted(str(k) for k in led if k not in LED_KEYS)
        if unknown:
            die(f"{where} declares unknown key(s): {', '.join(unknown)}. "
                f"Valid: {', '.join(LED_KEYS)}")
        lid = led.get("id")
        if not isinstance(lid, str) or not lid:
            die(f"{where}.id must be a non-empty name, got {lid!r}.")
        if lid in seen:
            die(f"{where}.id {lid!r} is declared twice.")
        seen.add(lid)
        typ = led.get("type", "gpio")
        if typ not in LED_TYPES:
            hint = (" RGBW strips are not supported." if isinstance(typ, str) and "rgbw" in typ.lower()
                    else "")
            die(f"{where}.type must be one of {', '.join(LED_TYPES)}, got {typ!r}.{hint}")
        strip = typ in LED_STRIP_TYPES
        if not strip:
            for key in ("size", "order", "max_brightness", "max_ma", "segments", "ring"):
                if key in led:
                    die(f"{where}.{key} is set but type is {typ!r}: only ws2812 and sk6812 take it.")
            continue
        size = led.get("size", 1)
        if isinstance(size, bool) or not isinstance(size, int) or not 1 <= size <= LED_STRIP_MAX_SIZE:
            die(f"{where}.size must be an integer in 1..{LED_STRIP_MAX_SIZE}, got {size!r}.")
        order = led.get("order", "grb")
        if order not in LED_ORDER_IDS:
            hint = (" RGBW orders are not supported." if isinstance(order, str) and "w" in order.lower()
                    else "")
            die(f"{where}.order must be one of {', '.join(LED_ORDER_IDS)}, got {order!r}.{hint}")
        mb = led.get("max_brightness", 255)
        if isinstance(mb, bool) or not isinstance(mb, int) or not 1 <= mb <= 255:
            die(f"{where}.max_brightness must be an integer in 1..255, got {mb!r}.")
        ma = led.get("max_ma", LED_DEFAULT_MAX_MA)
        if isinstance(ma, bool) or not isinstance(ma, int) or not 1 <= ma <= 65535:
            die(f"{where}.max_ma must be an integer in 1..65535, got {ma!r}.")
        if "segments" in led:
            validate_led_segments(led["segments"], size, where)
        if led.get("active_high", True) is not True:
            die(f"{where}.active_high is {led['active_high']!r} on a {typ}: a strip has no polarity.")
        if "ring" in led:
            validate_led_ring(board, led, where)
        pin = led.get("pin")
        if isinstance(pin, bool) or not isinstance(pin, int) or pin < 0:
            die(f"{where}.pin must be a GPIO number, got {pin!r}.")
        for other_pin, owner in _declared_pins(
                {k: v for k, v in board.items() if k != "leds"}, ""):
            if other_pin == pin:
                die(f"{where}.pin: GPIO{pin} is also claimed by {owner}.")
        for j, other in enumerate(leds):
            if j != i and isinstance(other, dict) and other.get("pin") == pin:
                die(f"{where}.pin: GPIO{pin} is also claimed by leds[{j}].")
    if len(led_strips(board)) > LED_STRIP_MAX_COUNT:
        die(f"'{yaml_path}' declares more than {LED_STRIP_MAX_COUNT} addressable strips "
            f"(the kernel node table holds {LED_STRIP_MAX_COUNT}).")
    rings = [led.get("id") for led in led_strips(board) if "ring" in led]
    if len(rings) > 1:
        die(f"'{yaml_path}' leds {rings[0]!r} and {rings[1]!r} both declare ring: around the "
            f"same encoder; one encoder has one ring.")
    if rings:
        screen_off = (board.get("power") or {}).get("screen_off_s")
        if not board.get("display") or isinstance(screen_off, bool) or not screen_off:
            die(f"'{yaml_path}' leds {rings[0]!r} declares ring: but the board has no display "
                f"with power.screen_off_s above 0: the encoder interrupt starts the ring's "
                f"renderer through the screen-power task, which only exists then.")


def validate(board: dict, yaml_path: Path) -> None:
    for k in REQUIRED_BOARD_KEYS:
        if k not in board:
            die(f"'{yaml_path}' is missing required field: board.{k}")
    if board["cpu"] not in ALL_CPUS:
        die(f"Unknown cpu '{board['cpu']}'. Valid: {', '.join(sorted(ALL_CPUS))}")

    unknown = sorted(k for k in board if k not in KNOWN_BOARD_KEYS)
    if unknown:
        hints = []
        for k in unknown:
            close = difflib.get_close_matches(k, sorted(KNOWN_BOARD_KEYS), n=1, cutoff=0.7)
            hints.append(f"board.{k}" + (f" (did you mean 'board.{close[0]}'?)" if close else ""))
        die(f"'{yaml_path}' declares unknown board key(s): {', '.join(hints)}.\n"
            f"       Unknown keys are refused rather than ignored: a typo in a typed key "
            f"generates cleanly and silently leaves the board on the SDK default.\n"
            f"       Valid keys: {', '.join(sorted(KNOWN_BOARD_KEYS))}")

    validate_audio(board, yaml_path)
    validate_usb(board, yaml_path)
    validate_wifi(board, yaml_path)
    validate_wifi_min_free_internal(board, yaml_path)
    validate_wifi_threshold(board, yaml_path, "wifi_min_largest_block", 1, None)
    validate_wifi_threshold(board, yaml_path, "wifi_static_rx_buffers", 2, 16)
    validate_exec_keep(board, yaml_path)
    validate_power(board, yaml_path)
    validate_hold_low_pins(board, yaml_path)
    validate_pin_groups(board, yaml_path)
    board_facts.imu(board)
    board_facts.pmic(board)
    board_facts.touch(board)
    validate_display(board, yaml_path)
    validate_backlight(board, yaml_path)
    validate_companions(board, yaml_path)
    validate_leds(board, yaml_path)

    i2c_buses = board.get("i2c") or []
    if i2c_buses:
        ids = [b.get("id") for b in i2c_buses]
        if 0 not in ids:
            die(f"board '{board['name']}' declares i2c{ids} but no bus with id: 0. "
                "The kernel I2C stack is single-bus by construction and names bus 0 "
                "literally: i2c_bus.c reads DUNEOS_I2C0_SDA_PIN/_SCL_PIN/_FREQ_HZ, "
                "drv_i2c.c exposes it as /dev/i2c-0, vfs.c publishes its pins in "
                "board.info. CONFIG_DUNEOS_DRV_I2C would be emitted and the build "
                "would fail on the undefined macros. Renumber the bus to 0.")

    if "sd_card" in board:
        sd = board["sd_card"]
        validate_sd_card(board, sd, yaml_path)
        spi_id = sd.get("spi_id")
        if spi_id is not None:
            spi_ids = [s.get("id") for s in board.get("spi", [])]
            if spi_id not in spi_ids:
                die(f"sd_card.spi_id={spi_id} references a SPI bus not defined in spi[]")

    if "ir" in board:
        ir = board["ir"]
        if not isinstance(ir, dict):
            die(f"'{yaml_path}' ir must be a mapping with ir.rx_pin, got {ir!r}.")
        if "rx_pin" not in ir and "tx_pin" not in ir:
            die(f"'{yaml_path}' ir needs ir.rx_pin, ir.tx_pin or both, got {ir!r}.")
        pin = ir.get("rx_pin")
        if "rx_pin" in ir and (isinstance(pin, bool) or not isinstance(pin, int)
                               or not 0 <= pin <= 48):
            die(f"'{yaml_path}' ir.rx_pin must be an integer GPIO in 0..48, "
                f"got {pin!r}.")
        if "active_low" in ir and not isinstance(ir["active_low"], bool):
            die(f"'{yaml_path}' ir.active_low must be true or false, "
                f"got {ir['active_low']!r}.")
        if "tx_pin" in ir:
            tx = ir["tx_pin"]
            if isinstance(tx, bool) or not isinstance(tx, int) or not 0 <= tx <= 48:
                die(f"'{yaml_path}' ir.tx_pin must be an integer GPIO in 0..48, "
                    f"got {tx!r}.")
            if tx == pin:
                die(f"'{yaml_path}' ir.tx_pin ({tx}) must differ from ir.rx_pin.")

    lora = board.get("lora")
    if isinstance(lora, dict) and "gdo2_pin" in lora:
        gdo2 = lora["gdo2_pin"]
        if isinstance(gdo2, bool) or not isinstance(gdo2, int) or not 0 <= gdo2 <= 48:
            die(f"'{yaml_path}' lora.gdo2_pin must be an integer GPIO in 0..48, "
                f"got {gdo2!r}.")
        if "gdo0_pin" in lora:
            gdo0 = lora["gdo0_pin"]
            if isinstance(gdo0, bool) or not isinstance(gdo0, int) or not 0 <= gdo0 <= 48:
                die(f"'{yaml_path}' lora.gdo0_pin must be an integer GPIO in 0..48, "
                    f"got {gdo0!r}.")
            if gdo0 == gdo2:
                die(f"'{yaml_path}' lora.gdo0_pin ({gdo0}) must differ from lora.gdo2_pin.")

    enc = board.get("encoder")
    if isinstance(enc, dict) and "glitch_filter_ns" in enc:
        g = enc["glitch_filter_ns"]
        # PCNT's glitch filter counts APB cycles in a 10-bit field; at 80 MHz
        # that caps the window near 1023/80e6 = ~12787 ns. Keep a safe ceiling
        # so a too-large value is refused here, not at bring-up on the device.
        if isinstance(g, bool) or not isinstance(g, int) or not (0 < g <= 12000):
            die(f"'{yaml_path}' encoder.glitch_filter_ns must be an integer in "
                f"1..12000 ns (PCNT hardware window at 80 MHz APB), got {g!r}.")

    validate_flash_and_dcache(board, yaml_path)
    validate_speed_keys(board, yaml_path)

    if "psram_type" in board:
        ptype = str(board["psram_type"]).lower()
        if ptype not in ("opi", "qspi", "hex"):
            die(f"'{yaml_path}' psram_type must be 'opi', 'qspi' or 'hex', "
                f"got '{board['psram_type']}'.")
        if (ptype == "hex") != (board["cpu"] == "esp32p4"):
            die(f"'{yaml_path}' psram_type '{ptype}' does not fit cpu {board['cpu']}: "
                f"'hex' is the ESP32-P4's only PSRAM mode and exists nowhere else.")

    if "psram_kernel_exec" in board:
        ke = str(board["psram_kernel_exec"]).lower()
        if ke not in ("psram", "flash"):
            die(f"'{yaml_path}' psram_kernel_exec must be 'flash' or 'psram', "
                f"got '{board['psram_kernel_exec']}'. 'flash' runs the kernel "
                f"from the flash cache (faster; meaningful only on OPI PSRAM, "
                f"where it turns off the code+rodata copy that 'psram', the OPI "
                f"default, keeps).")
        if ke == "flash":
            psram_mb = board.get("psram_size_mb", 0)
            if isinstance(psram_mb, bool) or not isinstance(psram_mb, int):
                die(f"'{yaml_path}' psram_size_mb must be an integer, "
                    f"got {psram_mb!r}.")
            if psram_mb <= 0:
                die(f"'{yaml_path}' sets psram_kernel_exec: flash but the board has "
                    f"no PSRAM — the FETCH_INSTRUCTIONS/RODATA copy only exists on OPI "
                    f"PSRAM, so the key has nothing to turn off here. Remove it.")
            if str(board.get("psram_type", "opi")).lower() != "opi":
                die(f"'{yaml_path}' sets psram_kernel_exec: flash but psram_type is not "
                    f"'opi' — the FETCH_INSTRUCTIONS/RODATA copy only exists on OPI PSRAM, "
                    f"so the key has nothing to turn off here. Remove it.")

    if "psram_app_exec" in board:
        pe = board["psram_app_exec"]
        if not isinstance(pe, bool):
            die(f"'{yaml_path}' psram_app_exec must be true or false, got {pe!r}.")
        if pe:
            psram_mb = board.get("psram_size_mb", 0)
            if isinstance(psram_mb, bool) or not isinstance(psram_mb, int) or psram_mb <= 0:
                die(f"'{yaml_path}' sets psram_app_exec: true but the board has no PSRAM "
                    f"(psram_size_mb: {psram_mb!r}) — app code has nowhere to run from. "
                    f"Remove it.")
            if str(board.get("cpu", "")).lower() != "esp32s3":
                die(f"'{yaml_path}' sets psram_app_exec: true but cpu is "
                    f"{board.get('cpu')!r}, not esp32s3 — the instruction-bus alias of "
                    f"the PSRAM heap exists only on the S3 (ADR 057). Remove it.")


# ---------------------------------------------------------------------------
# Header generation
# ---------------------------------------------------------------------------

SPI_HOST_NAMES = {2: "SPI2_HOST", 3: "SPI3_HOST", 1: "SPI1_HOST"}
# board.yaml spi_id (2=SPI2, 3=SPI3) → spi_host_device_t enum value (SPI2_HOST=1, SPI3_HOST=2)
SPI_HOST_ENUM  = {1: 0, 2: 1, 3: 2}


def _spi_host(board: dict, spi_id: int) -> int:
    """The number the chip's HAL knows a bus by. An RP2350's buses are numbered as in its datasheet."""
    return spi_id if board["cpu"] in ARM_CPUS else SPI_HOST_ENUM.get(spi_id, spi_id - 1)
# board.yaml adc_unit (1=ADC1, 2=ADC2) → ESP-IDF adc_unit_t enum value (0-based)
ADC_UNIT_MAP   = {"ADC_UNIT_1": 1, "ADC_UNIT_2": 2}  # accept legacy string values from old YAMLs


_display_spi_id = board_facts.display_spi_id


def _sd_sibling_cs_pins(board: dict) -> list:
    """Chip-selects of the other devices on the SD card's SPI host.

    Floating after reset, any of them can drive MISO while the SD answers, so
    the SD mount holds them high first. Declaration order, deduplicated, the
    SD's own CS excluded.
    """
    sd = board.get("sd_card") or {}
    sd_spi_id = sd.get("spi_id")
    sd_bus = next((s for s in board.get("spi", []) if s.get("id") == sd_spi_id), {})
    sd_cs = sd_bus.get("cs_pin", sd.get("cs_pin"))
    pins = []
    for key, section in board.items():
        if key == "sd_card" or not isinstance(section, dict):
            continue
        host = _display_spi_id(board) if key == "display" else section.get("spi_id")
        cs = section.get("cs_pin")
        if host != sd_spi_id or not isinstance(cs, int) or isinstance(cs, bool):
            continue
        if cs < 0 or cs == sd_cs or cs in pins:
            continue
        pins.append(cs)
    return pins


def _define(name: str, value) -> str:
    if isinstance(value, bool):
        return f"#define {name:<40} {1 if value else 0}"
    if isinstance(value, str):
        return f'#define {name:<40} {value}'
    return f"#define {name:<40} {value}"


def _pin_group_index(board: dict, name: str) -> int:
    return [g["name"] for g in board_facts.pin_groups(board)].index(name)


def _pin_group_lines(board: dict) -> list[str]:
    groups = board_facts.pin_groups(board)
    if not groups:
        return []
    # The macro names carry only segments tools/dbt/magic.py already classifies.
    lines = [
        "/* ---------- Pin groups (ADR 082): ports whose pins one function holds at a time ---------- */",
        _define("DUNEOS_SHARED_COUNT", len(groups)),
    ]
    rows = []
    for g in groups:
        members = ",".join(m["node"] for m in g["members"])
        pins = ", ".join(str(p) for p in g["pins"])
        rows.append(f'    {{ "{g["name"]}", "{members}", {g["idle_pull"]}, {len(g["pins"])}, '
                    f'(const int8_t[]){{ {pins} }} }}')
    lines.append("/* { name, members, idle pull (0 none, 1 up, 2 down), npins, pins } per group, in index order. */")
    lines.append("#define DUNEOS_SHARED_LIST \\")
    lines.append(", \\\n".join(rows))
    lines.append("")
    return lines


def _iio_lines(board: dict) -> list[str]:
    channels = board_facts.adc_channels(board)
    if not channels:
        return []
    devices = sorted({(c["device"], c["unit"]) for c in channels})
    ports = {}
    for c in channels:
        if c["group"] is not None:
            ports.setdefault(c["group"], []).append(c["pin"])
    rows = " ".join(f"X({c['device']}, {c['unit']}, {c['channel']}, {-1 if c['group'] is None else c['group']})"
                    for c in channels)
    lines = [
        "/* ---------- ADC channels under /sys/bus/iio ---------- */",
        "/* X(device, unit) */",
        "#define DUNEOS_IIO_DEV_LIST(X) " + " ".join(f"X({d}, {u})" for d, u in devices),
        "/* X(device, unit, channel, pin group), the group -1 for the battery's channel */",
        f"#define DUNEOS_IIO_CHANNEL_LIST(X) {rows}",
    ]
    if ports:
        lines += ["/* X(pin group, its ADC pins...) */",
                  "#define DUNEOS_IIO_SHARED_LIST(X) "
                  + " ".join(f"X({g}, {', '.join(map(str, pins))})" for g, pins in sorted(ports.items()))]
    return lines + [""]


def generate(board: dict) -> str:
    lines = []
    name = board["name"]
    cpu  = board["cpu"]

    lines += [
        "#pragma once",
        "",
        f"/*",
        f" * board_config.h for {name}",
        f" * Generated by duneos-bspgen on {datetime.now(timezone.utc).strftime('%Y-%m-%d %H:%M UTC')}",
        f" * DO NOT EDIT — re-generate from boards/{name}/board.yaml",
        f" */",
        "",
    ]

    # ----- identity -----
    arch       = "xtensa" if cpu in XTENSA_CPUS else "arm" if cpu in ARM_CPUS else "riscv"
    em_machine = {"xtensa": "EM_XTENSA", "arm": "EM_ARM", "riscv": "EM_RISCV"}[arch]

    lines += [
        _define("DUNEOS_BOARD_NAME",         f'"{name}"'),
        _define(f"DUNEOS_CPU_{cpu.upper()}", 1),
        _define("DUNEOS_CPU_ARCH",           f'"{arch}"'),
        _define("DUNEOS_ELF_MACHINE",        em_machine),
        _define("DUNEOS_FLASH_SIZE_MB",      board.get("flash_size_mb", 4)),
        _define("DUNEOS_PSRAM_SIZE_MB",      board.get("psram_size_mb", 0)),
        "",
    ]
    if cpu in ARM_CPUS:
        lines += ["/* ---------- Flash zones (partitions.csv) ---------- */"]
        for zone, offset, size in arm_flash_zones(board):
            if zone != "factory":
                lines += [_define(f"DUNEOS_FLASH_{zone.upper()}_OFFSET", f"0x{offset:x}"),
                          _define(f"DUNEOS_FLASH_{zone.upper()}_SIZE", f"0x{size:x}")]
        lines.append("")

    # ----- UART -----
    uarts = board.get("uart", [])
    for u in uarts:
        uid = u["id"]
        pfx = f"DUNEOS_UART{uid}"
        lines += [
            f"/* ---------- UART{uid} ---------- */",
            _define(f"{pfx}_TX_PIN",  u["tx_pin"]),
            _define(f"{pfx}_RX_PIN",  u["rx_pin"]),
            _define(f"{pfx}_BAUD",    u.get("default_baud", 115200)),
        ]
        if "pin_group" in u:
            lines.append(_define(f"{pfx}_SHARED_ID", _pin_group_index(board, u["pin_group"])))
        lines.append("")

    # ----- SD presence -----
    lines += [_define("DUNEOS_HAS_SD", 1 if board_facts.has_sd(board) else 0), ""]

    # ----- capability facts (/board.info, SETTINGS-03) — always defined, 0/1 -----
    lines += [
        _define("DUNEOS_HAS_BATTERY",   1 if board_facts.has_battery(board) else 0),
        _define("DUNEOS_HAS_WIFI",      1 if board_facts.has_wifi(board) else 0),
        _define("DUNEOS_HAS_BACKLIGHT", 1 if board_facts.has_backlight(board) else 0),
        "",
    ]

    wifi_floor = board.get("wifi_min_free_internal")
    if wifi_floor is not None:
        lines += [
            "/* The measured internal-RAM floor of duneos_wifi_init() on this board. */",
            _define("DUNEOS_WIFI_MIN_FREE_INTERNAL", wifi_floor),
            "",
        ]
    wifi_largest = board.get("wifi_min_largest_block")
    if wifi_largest is not None:
        lines += [
            "/* The measured largest-block floor of duneos_wifi_init() on this board. */",
            _define("DUNEOS_WIFI_MIN_LARGEST_BLOCK", wifi_largest),
            "",
        ]

    # ----- WiFi on a companion chip -----
    hosted = board_facts.wifi_hosted(board)
    if hosted:
        lines += [
            "/* ---------- WiFi companion (ESP-Hosted over SDIO) ---------- */",
            _define("DUNEOS_WIFI_HOSTED_SDIO", 1),
            _define("DUNEOS_WIFI_HOSTED_SLOT", hosted["slot"]),
            _define("DUNEOS_WIFI_HOSTED_BUS_WIDTH", hosted["width"]),
            _define("DUNEOS_WIFI_HOSTED_CLK_PIN", hosted["clk_pin"]),
            _define("DUNEOS_WIFI_HOSTED_CMD_PIN", hosted["cmd_pin"]),
        ]
        for i in range(hosted["width"]):
            lines.append(_define(f"DUNEOS_WIFI_HOSTED_D{i}_PIN", hosted[f"d{i}_pin"]))
        lines += [
            _define("DUNEOS_WIFI_HOSTED_RESET_PIN", hosted["reset_pin"]),
            _define("DUNEOS_WIFI_HOSTED_RESET_ACTIVE_HIGH",
                    1 if hosted["reset_active_high"] else 0),
            _define("DUNEOS_WIFI_HOSTED_FREQ_KHZ", hosted["freq_khz"]),
            "",
        ]

    # ----- Companion chips (PORT-P4-10) -----
    comps = board_facts.companions(board)
    if comps:
        catalogue = firmware.load_catalogue()
        lines += [
            "/* ---------- Companion chips (firmware catalogue, /dev/companion<N>) ---------- */",
            _define("DUNEOS_HAS_COMPANIONS", 1),
            _define("DUNEOS_COMPANION_COUNT", len(comps)),
        ]
        for i, c in enumerate(comps):
            image = catalogue[c["image"]]
            recovery = board_facts.RECOVERY_CLASSES.index(image["recovery"])
            lines += [
                _define(f"DUNEOS_COMPANION{i}_ID", f'"{c["id"]}"'),
                _define(f"DUNEOS_COMPANION{i}_CHIP", f'"{c["chip"]}"'),
                _define(f"DUNEOS_COMPANION{i}_ROLE", f'"{c["role"]}"'),
                _define(f"DUNEOS_COMPANION{i}_BACKEND", f'"{c["update"]}"'),
                _define(f"DUNEOS_COMPANION{i}_IMAGE", f'"{c["image"]}"'),
                _define(f"DUNEOS_COMPANION{i}_VERSION", f'"{c["version"]}"'),
                _define(f"DUNEOS_COMPANION{i}_RECOVERY", recovery),
                _define(f"DUNEOS_COMPANION{i}_MAX_SIZE", c.get("max_size", image["max_size"])),
            ]
        lines.append("")

    # ----- SD card -----
    sd = board.get("sd_card")
    if sd and sd.get("interface", "spi") == "sdmmc":
        width = sd["width"]
        lines += [
            "/* ---------- SDMMC SD card ---------- */",
            _define("DUNEOS_SD_SDMMC", 1),
            _define("DUNEOS_SD_SDMMC_SLOT", sd["slot"]),
            _define("DUNEOS_SD_BUS_WIDTH", width),
            _define("DUNEOS_SD_CLK_PIN", sd["clk_pin"]),
            _define("DUNEOS_SD_CMD_PIN", sd["cmd_pin"]),
        ]
        for i in range(width):
            lines.append(_define(f"DUNEOS_SD_D{i}_PIN", sd[f"d{i}_pin"]))
        lines += [
            _define("DUNEOS_SD_CD_PIN", sd.get("cd_pin", -1)),
            _define("DUNEOS_SD_FREQ_KHZ", sd.get("freq_khz", 20000)),
        ]
        if "ldo_chan" in sd:
            lines += [_define("DUNEOS_SD_LDO_CHAN", sd["ldo_chan"]),
                      _define("DUNEOS_SD_LDO_MV", sd["ldo_mv"])]
        lines.append("")
    elif sd:
        spi_id  = sd.get("spi_id")
        cd_pin  = sd.get("cd_pin", -1)
        spi_bus = next((s for s in board.get("spi", []) if s.get("id") == spi_id), None)
        if spi_bus:
            lines += [
                "/* ---------- SPI SD card ---------- */",
                _define("DUNEOS_SD_SPI_HOST",  SPI_HOST_ENUM.get(spi_id, spi_id - 1)),
                _define("DUNEOS_SD_MOSI_PIN",  spi_bus["mosi_pin"]),
                _define("DUNEOS_SD_MISO_PIN",  spi_bus["miso_pin"]),
                _define("DUNEOS_SD_CLK_PIN",   spi_bus["clk_pin"]),
                _define("DUNEOS_SD_CS_PIN",    spi_bus["cs_pin"]),
                _define("DUNEOS_SD_FREQ_KHZ",  sd.get("freq_khz", 20000)),
                _define("DUNEOS_SD_CD_PIN",    cd_pin),
            ]
            # Does anything else sit on the SD's SPI host? On a shared bus the
            # SD mount OWNS spi_bus_initialize (see the raw-bus block below:
            # "drv_spi attaches instead of init"), so vfs.c must not free the
            # bus when the mount fails — an absent card would take the display
            # and any raw device down with it. Measured on a t-embed 2026-11-11:
            # no card -> spi_bus_free -> st7789 spi_bus_add_device INVALID_STATE.
            _sd_spi_id = sd.get("spi_id")
            _tenants = [b for b in board.get("spi", [])
                        if b.get("role") == "raw" and b.get("id") == _sd_spi_id]
            if _display_spi_id(board) == _sd_spi_id:
                _tenants.append("display")
            _siblings = _sd_sibling_cs_pins(board)
            lines += [
                _define("DUNEOS_SD_BUS_SHARED", 1 if _tenants else 0),
                _define("DUNEOS_SD_SIBLING_CS_COUNT", len(_siblings)),
                _define("DUNEOS_SD_SIBLING_CS_PINS",
                        "{ " + ", ".join(str(p) for p in _siblings) + " }"),
                "",
            ]

    # ----- Raw SPI buses (spidev1.*, spidev2.*, ...) -----
    # Every spi entry with role: raw is a bus, numbered in declaration order
    # starting at 1. The yaml's `id` is the ESP-IDF host number (2 for
    # SPI2_HOST, 3 for SPI3_HOST) — kept distinct from the spidev<B> index to
    # allow non-monotonic host assignments (a board can expose SPI3 as
    # spidev1.* without exposing SPI2). The nodes on a bus are the devices
    # board.yaml gives a chip-select (board_facts.spidev_nodes).
    raw_buses = board_facts.raw_spi_buses(board)
    if raw_buses:
        sd_spi_id = board.get("sd_card", {}).get("spi_id")
        lines += [
            "/* ---------- SPI raw buses (userspace via /dev/spidev<B>.<C>) ---------- */",
            _define("DUNEOS_HAVE_SPI",            1),
            _define("DUNEOS_NUM_RAW_SPI_BUSES",   len(raw_buses)),
            "",
        ]
        # idx is the spidev<B> index, not the yaml id, and must stay a dense
        # 1-based counter: drv_spi.c:321-341 probes DUNEOS_SPI1/2/3_HOST by #ifdef.
        for idx, bus in enumerate(raw_buses, start=1):
            spi_id = bus["id"]
            shared = (spi_id == sd_spi_id)
            lines += [
                f"/* spidev{idx}.* ← board.yaml spi[id={spi_id}] */",
                _define(f"DUNEOS_SPI{idx}_HOST",         _spi_host(board, spi_id)),
                _define(f"DUNEOS_SPI{idx}_MOSI_PIN",     bus["mosi_pin"]),
                _define(f"DUNEOS_SPI{idx}_MISO_PIN",     bus.get("miso_pin", -1)),
                _define(f"DUNEOS_SPI{idx}_CLK_PIN",      bus["clk_pin"]),
                _define(f"DUNEOS_SPI{idx}_MAX_FREQ_HZ",  bus.get("max_freq_hz", 10_000_000)),
            ]
            if shared:
                # Bus already initialised by vfs.c SD mount — drv_spi attaches instead of init.
                lines.append(_define(f"DUNEOS_SPI{idx}_BUS_SHARED", 1))
            lines.append("")

        nodes = board_facts.spidev_nodes(board)
        if nodes:
            lines += [
                "/* /dev/spidev<B>.<C> nodes: { bus B, rank C, CS GPIO, bus max_freq_hz } */",
                "#define DUNEOS_SPIDEV_NODES \\",
            ]
            lines += [
                f"    {{ {n['bus']}, {n['rank']}, {n['cs']}, {n['max_freq_hz']}u }}"
                + ("," if i < len(nodes) - 1 else "") + " \\"
                for i, n in enumerate(nodes)
            ]
            lines[-1] = lines[-1].rstrip(" \\")
            lines.append("")

    # ----- I2C -----
    i2c_buses = board.get("i2c", [])
    if i2c_buses:
        lines += [_define("DUNEOS_HAVE_I2C", 1), ""]
    for i2c in i2c_buses:
        iid = i2c["id"]
        pfx = f"DUNEOS_I2C{iid}"
        lines += [
            f"/* ---------- I2C{iid} ---------- */",
            _define(f"{pfx}_SDA_PIN",  i2c["sda_pin"]),
            _define(f"{pfx}_SCL_PIN",  i2c["scl_pin"]),
            _define(f"{pfx}_FREQ_HZ",  i2c.get("freq_hz", 400_000)),
        ]
        if "pin_group" in i2c:
            lines.append(_define(f"{pfx}_SHARED_ID", _pin_group_index(board, i2c["pin_group"])))
        lines.append("")
    lines += _pin_group_lines(board)

    # ----- Battery -----
    #
    # Kernel only carries the ADC-divider backend (drv_battery_adc_simple).
    # I2C/SPI gauge chips (bq27220, max17043, ip5306, …) are served by the
    # userspace `apps/system/battery_daemon` + `sdk/sensor/lib<chip>.c`
    # (ADR 009 boundary). For those chips, bspgen emits nothing here — the
    # per-app <duneos/board.h> generated by tools/dbt/boardgen.py carries
    # DUNEOS_BATTERY_I2C_DEV / _GAUGE_ADDR / _TMPFS_PATH for the daemon.
    batt = board.get("battery")
    if batt:
        btype = batt.get("type", "adc_simple")
        lines += [f"/* ---------- Battery ({btype}) ---------- */"]
        lines += [_define("DUNEOS_HAVE_BATTERY", 1)]
        if btype == "adc_simple":
            lines += [
                _define("DUNEOS_BATTERY_TYPE_ADC_SIMPLE", 1),
                _define("DUNEOS_BATTERY_ADC_UNIT",        ADC_UNIT_MAP.get(batt.get("adc_unit"), batt.get("adc_unit", 1))),
                _define("DUNEOS_BATTERY_ADC_CHANNEL",     batt.get("adc_channel", 0)),
                _define("DUNEOS_BATTERY_VDIV_FACTOR",     batt.get("vdiv_factor", 2)),
                _define("DUNEOS_BATTERY_FULL_MV",         batt.get("full_mv", 4200)),
                _define("DUNEOS_BATTERY_EMPTY_MV",        batt.get("empty_mv", 3300)),
                _define("DUNEOS_BATTERY_CHRG_GPIO",       batt.get("chrg_gpio", -1)),
            ]
        # All other types (bq27220, max17043, ip5306, ...) are userspace —
        # see boardgen.py for the defines exposed to the daemon.
        lines.append("")

    lines += _iio_lines(board)

    # ----- Display -----
    disp = board.get("display")
    if disp:
        if board_facts.display_is_dsi(disp):
            lines += _dsi_display_defines(disp)
        else:
            # SPI bus resolution.
            #   Modern style: display.spi_id points at a spi[] entry; mosi/clk
            #     come from that entry. Used by CardPuter (Phase 24-debt #6).
            #   Legacy style: display.spi_host + display.mosi_pin/clk_pin inline.
            #     Used by T-Embed (display on the SD-shared SPI2). Kept working
            #     so existing boards don't need migrating until they need to.
            if "spi_id" in disp:
                spi_id_ref = disp["spi_id"]
                matching = next((s for s in board.get("spi", []) if s.get("id") == spi_id_ref), None)
                if not matching:
                    raise SystemExit(
                        f"ERROR: board.yaml display.spi_id={spi_id_ref} "
                        f"does not match any spi: entry"
                    )
                disp_mosi = matching["mosi_pin"]
                disp_clk  = matching["clk_pin"]
            else:
                disp_mosi = disp["mosi_pin"]
                disp_clk  = disp["clk_pin"]

            # Same helper the SD block uses, so the two bus_shared flags cannot
            # disagree about one bus.
            display_spi_id = _display_spi_id(board)
            sd_spi_id    = board.get("sd_card", {}).get("spi_id", -1)
            bus_shared   = (display_spi_id == sd_spi_id)
            rotation     = board_facts.display_rotation(disp)
            madctl       = board_facts.display_madctl(disp)
            swap_xy      = board_facts.display_swap_xy(disp)

            lines += [
                "/* ---------- Display ---------- */",
                _define("DUNEOS_HAVE_DISPLAY",       1),
                _define("DUNEOS_DISPLAY_WIDTH",      disp["width"]),
                _define("DUNEOS_DISPLAY_HEIGHT",     disp["height"]),
                _define("DUNEOS_DISPLAY_SPI_HOST",   _spi_host(board, display_spi_id)),
                _define("DUNEOS_DISPLAY_MOSI_PIN",   disp_mosi),
                _define("DUNEOS_DISPLAY_CLK_PIN",    disp_clk),
                _define("DUNEOS_DISPLAY_CS_PIN",     disp["cs_pin"]),
                _define("DUNEOS_DISPLAY_DC_PIN",     disp["dc_pin"]),
                _define("DUNEOS_DISPLAY_RST_PIN",    disp["rst_pin"]),
                _define("DUNEOS_DISPLAY_BL_PIN",     board_facts.display_bl_pin(disp)),
                _define("DUNEOS_DISPLAY_FREQ_HZ",    board_facts.display_freq_hz(disp)),
                _define("DUNEOS_DISPLAY_ROTATION",   rotation),
                _define("DUNEOS_DISPLAY_MADCTL",     hex(madctl)),
                _define("DUNEOS_DISPLAY_SWAP_XY",    swap_xy),
                _define("DUNEOS_DISPLAY_INVERT",     board_facts.display_invert(disp)),
                _define("DUNEOS_DISPLAY_COL_OFFSET", board_facts.display_col_offset(disp)),
                _define("DUNEOS_DISPLAY_ROW_OFFSET", board_facts.display_row_offset(disp)),
                _define("DUNEOS_DISPLAY_BUS_SHARED", 1 if bus_shared else 0),
            ]
            if board_facts.display_bl_pin(disp) >= 0:
                bl = board_facts.display_backlight(disp)
                lines.append(_define(f"DUNEOS_DISPLAY_BL_MODE_{bl['mode'].upper()}", 1))
                lines.append(_define("DUNEOS_DISPLAY_BL_ACTIVE_LOW", bl["active_low"]))
                if bl["mode"] == "pwm":
                    lines.append(_define("DUNEOS_DISPLAY_BL_PWM_FREQ_HZ", bl["pwm_freq_hz"]))
            lines.append("")

    # ----- Audio (speaker only; the mic is validated, not modelled) -----
    spk = (board.get("audio") or {}).get("speaker")
    if spk:
        lines += [
            "/* ---------- Audio speaker (I2S, /dev/dsp) ---------- */",
            _define("DUNEOS_AUDIO_BCLK_PIN", spk["bclk_pin"]),
            _define("DUNEOS_AUDIO_WS_PIN",   spk["ws_pin"]),
            _define("DUNEOS_AUDIO_DOUT_PIN", spk["dout_pin"]),
        ]
        codec = (board.get("audio") or {}).get("codec")
        if codec:
            mic = board["audio"]["mic"]
            lines += [
                _define("DUNEOS_AUDIO_MCLK_PIN", spk["mclk_pin"]),
                _define("DUNEOS_AUDIO_DIN_PIN", mic["din_pin"]),
                _define("DUNEOS_AUDIO_CODEC_ES8311", 1),
                _define("DUNEOS_AUDIO_CODEC_I2C_ID", codec["i2c_id"]),
                _define("DUNEOS_AUDIO_CODEC_ADDR", f"{codec['addr']:#04x}"),
            ]
            if "pa_pin" in spk:
                lines += [
                    _define("DUNEOS_AUDIO_PA_PIN", spk["pa_pin"]),
                    _define("DUNEOS_AUDIO_PA_ACTIVE_HIGH",
                            spk.get("pa_active", "high") == "high"),
                ]
        lines.append("")

    # ----- Power: screen idle policy (PWR-01) -----
    power = board.get("power") or {}
    if "screen_off_s" in power:
        lines += [
            "/* ---------- Power ---------- */",
            _define("DUNEOS_POWER_SCREEN_OFF_S", power["screen_off_s"]),
            "",
        ]
    if "wake_pin" in power:
        wp = power["wake_pin"]
        lines += [
            "/* ---------- Deep-sleep wake pin ---------- */",
            _define("DUNEOS_POWER_WAKE_PIN", wp["pin"]),
            _define("DUNEOS_POWER_WAKE_ACTIVE_LOW", 1 if wp.get("active_low", True) else 0),
            "",
        ]

    # ----- Keyboard matrix -----
    # The kernel does not scan it (24-debt #5 moved kb_iomatrix to userspace; the
    # matrix cannot raise an interrupt). We emit only a presence flag; the pin and
    # keymap defines for the daemon live in the per-app <duneos/board.h> generated
    # by tools/dbt/boardgen.py.
    if board.get("keyboard_matrix"):
        lines += [_define("DUNEOS_HAVE_KEYBOARD_MATRIX", 1), ""]

    # ----- GPIO buttons -----
    # Interrupt-driven and kernel-side (INPUT-ISR-01, ADR 069): btn_irq.c arms
    # these pins. The key code each button injects is derived from its `intent:`
    # (input_map.INTENT_TO_KEY), so a button is described once.
    try:
        boot = boot_key(board)
    except InputTopologyError as exc:
        die(f"board '{board.get('name', '?')}' buttons: {exc}")
    if boot:
        code = {k: INTENT_TO_KEY.get(boot[k], 0) for k in ("short", "long", "double")}
        lines += ["/* ---------- The BOOT key: what each kind of press sends ---------- */",
                  _define("DUNEOS_BOOT_KEY_SHORT", code["short"]),
                  _define("DUNEOS_BOOT_KEY_LONG", code["long"]),
                  _define("DUNEOS_BOOT_KEY_DOUBLE", code["double"]),
                  _define("DUNEOS_BOOT_KEY_LONG_MS", boot["long_ms"]),
                  _define("DUNEOS_BOOT_KEY_DOUBLE_MS", BOOT_DOUBLE_MS), ""]
    buttons = gpio_buttons(board)
    if buttons:
        try:
            codes = button_codes(board)
        except InputTopologyError as exc:
            die(f"board '{board.get('name', '?')}' buttons: {exc}")
        pins   = ", ".join(str(int(b["pin"])) for b in buttons)
        lows   = ", ".join("1" if b.get("active_low", True) else "0" for b in buttons)
        lines += [
            "/* ---------- GPIO buttons (interrupt-driven, kernel-side) ---------- */",
            _define("DUNEOS_HAVE_BTN_GPIO", 1),
            _define("DUNEOS_BTN_GPIO_COUNT", len(buttons)),
            _define("DUNEOS_BTN_GPIO_PINS", "{ " + pins + " }"),
            _define("DUNEOS_BTN_GPIO_CODES", "{ " + ", ".join(codes) + " }"),
            "/* 1 when a button reads low while pressed (pull-up), 0 when high. */",
            _define("DUNEOS_BTN_GPIO_ACTIVE_LOW", "{ " + lows + " }"),
        ]
        try:
            pulls = button_pull_ups(board)
        except InputTopologyError as exc:
            die(f"board '{board.get('name', '?')}' buttons: {exc}")
        # Only an input-only pad with an external pull resistor asks for this;
        # every other board's header stays as it was.
        if not all(pulls):
            lines += [
                "/* 0 when the pad has an external pull and the SoC must not enable one. */",
                _define("DUNEOS_BTN_GPIO_PULLUP",
                        "{ " + ", ".join("1" if p else "0" for p in pulls) + " }"),
            ]
        lines.append("")

    # ----- Rotary encoder -----
    enc = board.get("encoder")
    if enc:
        lines += [
            "/* ---------- Rotary encoder (quadrature) ---------- */",
            _define("DUNEOS_HAVE_ENCODER",    1),
            _define("DUNEOS_ENCODER_A_PIN",   enc["a_pin"]),
            _define("DUNEOS_ENCODER_B_PIN",   enc["b_pin"]),
            "/* Quadrature counts the controller sees per mechanical detent. A",
            " * hardware fact of the encoder part, so it belongs here and not in",
            " * arch code: a 2-count detent was inexpressible while the HAL hard",
            " * coded 4, and the symptom was a knob that felt half-speed. */",
            _define("DUNEOS_ENCODER_COUNTS_PER_DETENT",
                    enc.get("counts_per_detent", 4)),
        ]
        if "glitch_filter_ns" in enc:
            lines += [
                "/* Contact-bounce rejection window (ns), PCNT backend only. A",
                " * mechanical rotary chatters on each transition; a pulse shorter",
                " * than this is dropped before it reaches the counter, so bounce",
                " * cannot forge phantom detents (MAGIC-03). Omit for no filter. */",
                _define("DUNEOS_ENCODER_GLITCH_FILTER_NS", enc["glitch_filter_ns"]),
            ]
        lines += [""]

    pmic = board_facts.pmic(board)
    if pmic:
        lines += ["/* ---------- Power chip ---------- */",
                  _define("DUNEOS_PMIC_IRQ_PIN", pmic["irq_pin"]), ""]

    touch = board_facts.touch(board)
    if touch:
        bus = touch["bus"]
        lines += ["/* ---------- Touch screen ---------- */",
                  _define("DUNEOS_TOUCH_I2C_ID", touch["i2c_id"]),
                  _define("DUNEOS_TOUCH_SDA_PIN", bus["sda_pin"]),
                  _define("DUNEOS_TOUCH_SCL_PIN", bus["scl_pin"]),
                  _define("DUNEOS_TOUCH_I2C_FREQ_HZ", bus.get("freq_hz", 400_000)),
                  _define("DUNEOS_TOUCH_INT_PIN", touch["int_pin"]),
                  *([_define("DUNEOS_TOUCH_RST_PIN", touch["rst_pin"])] if "rst_pin" in touch else []),
                  "/* Quarter turns from the controller's axes to the screen's. */",
                  _define("DUNEOS_TOUCH_TURNS", touch["turns"]), ""]

    # ----- Input topology (served by ioctl(INPUT_GET_TOPOLOGY)) -----
    lines += generate_input_topology(board)

    # ----- Recovery pin (Phase 24.7 safe-boot) -----
    # If declared, the kernel checks this pin at boot and uses /init.yaml.safe
    # (the console shell flashimg.safe_init_app derives) when held — escape hatch
    # from a bricked init.yaml without re-flashing. The pin may overlap with
    # a regular `buttons:` entry; the check happens before any userspace
    # daemon configures the pin, and is non-destructive (input + pull-up).
    pwr = board.get("pwr_enable_pin")
    if pwr is not None:
        lines += [
            "/* ---------- Peripheral power rail ---------- */",
            "/* Board gates its peripheral 3V3 (SD, display, radios) behind this pin.",
            " * Driven high before any bus is brought up; without it those chips run",
            " * on leakage and fail in ways that look like bus or protocol bugs. */",
            _define("DUNEOS_BOARD_PWR_EN_PIN", pwr),
            "",
        ]

    low = board.get("hold_low_pins")
    if low is not None:
        lines += [
            "/* ---------- Pins held low from boot ---------- */",
            "/* An undriven amplifier input picks up bus noise as clicks and beeps. */",
            _define("DUNEOS_BOARD_HOLD_LOW_PINS", "{ " + ", ".join(str(p) for p in low) + " }"),
            "",
        ]

    ir = board.get("ir")
    if ir is not None:
        lines += [
            "/* ---------- Infrared (/dev/lirc0) ---------- */",
            _define("DUNEOS_HAVE_IR",       1),
        ]
        if "rx_pin" in ir:
            lines += [
                _define("DUNEOS_IR_RX_PIN",     ir["rx_pin"]),
                _define("DUNEOS_IR_ACTIVE_LOW", 1 if ir.get("active_low", True) else 0),
            ]
        if "tx_pin" in ir:
            lines += [_define("DUNEOS_IR_TX_PIN", ir["tx_pin"])]
        lines += [""]

    if _has_subghz_rx(board):
        lines += [
            "/* ---------- Sub-GHz capture (/dev/lirc1) ---------- */",
            _define("DUNEOS_HAVE_RADIO_RX", 1),
            _define("DUNEOS_RADIO_RX_PIN",  board["lora"]["gdo2_pin"]),
        ]
        if "gdo0_pin" in board["lora"]:
            lines += [_define("DUNEOS_RADIO_TX_PIN", board["lora"]["gdo0_pin"])]
        lines += [""]

    rec = board.get("recovery_pin")
    if rec is not None:
        # Accept both shorthand `recovery_pin: 6` and dict
        # `recovery_pin: {pin: 6, active_low: true}`.
        if isinstance(rec, int):
            rec_pin, rec_active_low = rec, True
        else:
            rec_pin        = int(rec["pin"])
            rec_active_low = bool(rec.get("active_low", True))
        lines += [
            "/* ---------- Recovery / safe-boot pin ---------- */",
            _define("DUNEOS_HAVE_RECOVERY_PIN",       1),
            _define("DUNEOS_RECOVERY_PIN",            rec_pin),
            _define("DUNEOS_RECOVERY_PIN_ACTIVE_LOW", 1 if rec_active_low else 0),
            "",
        ]

    # ----- GPIO expanders -----
    # Schema: gpio_expanders: [{type, i2c_addr, i2c_id?, pins?, direction?}, ...]
    # Emitted as an X-macro table (DUNEOS_GPIOCHIP_LIST) so each chip-type driver
    # iterates it — no per-chip #ifdef, scales to any count across any I2C bus.
    expanders = board.get("gpio_expanders", [])
    if expanders:
        lines += [
            "/* ---------- GPIO expanders ---------- */",
            _define("DUNEOS_GPIO_DIR_INPUT",  0),
            _define("DUNEOS_GPIO_DIR_OUTPUT", 1),
            "",
            "/* X(id, type, i2c_bus, i2c_addr, pins, direction) — iterated in-driver. */",
            "#define DUNEOS_GPIOCHIP_LIST(X) \\",
        ]
        rows = []
        for idx, exp in enumerate(expanders):
            chip_id  = idx + 1   # gpiochip0 is the native chip
            addr     = exp["i2c_addr"]
            addr_str = hex(addr) if isinstance(addr, int) else addr
            bus      = exp.get("i2c_id", 0)
            pins     = exp.get("pins", 16)
            direction = str(exp.get("direction", "input")).strip().lower()
            if direction not in ("input", "output"):
                raise SystemExit(
                    f"board.yaml: gpio_expander '{exp.get('type')}' @ {addr_str}: "
                    f"direction must be 'input' or 'output', got {exp.get('direction')!r}")
            dir_macro = "DUNEOS_GPIO_DIR_INPUT" if direction == "input" else "DUNEOS_GPIO_DIR_OUTPUT"
            rows.append(f'    X({chip_id}, "{exp["type"]}", {bus}, {addr_str}, {pins}, {dir_macro})')
        for i, row in enumerate(rows):
            lines.append(row + (" \\" if i < len(rows) - 1 else ""))
        lines.append("")


    # ----- Network interfaces -----
    # Currently supports: interface=rmii (ESP32 RMII MAC, hal_eth.c backend).
    # SPI Ethernet (interface=spi, e.g. W5500) will add a second type here.
    _PHY_TYPE_MAP = {
        "lan8720": "DUNEOS_ETH_PHY_LAN8720",
        "ksz8081": "DUNEOS_ETH_PHY_KSZ8081",
        "rtl8201": "DUNEOS_ETH_PHY_RTL8201",
        "ip101":   "DUNEOS_ETH_PHY_IP101",
    }
    _CLK_MODE_DEFAULTS = {
        "rmii": "ETH_CLOCK_GPIO0_IN",
    }
    for net in board.get("network", []):
        iface = net.get("interface", "rmii").lower()
        if iface != "rmii":
            continue
        phy_type = _PHY_TYPE_MAP.get(net.get("type", "").lower())
        if not phy_type:
            continue
        clk_raw = net.get("clk_mode", _CLK_MODE_DEFAULTS.get(iface, "ETH_CLOCK_GPIO0_IN"))
        # Translate legacy ETH_CLOCK_GPIO*_OUT/IN to IDF v6 EMAC_ enum names.
        clk_mode_v6 = "EMAC_CLK_OUT" if "_OUT" in clk_raw else "EMAC_CLK_EXT_IN"
        try:
            clk_gpio_num = int(clk_raw.replace("ETH_CLOCK_GPIO", "").split("_")[0])
        except (ValueError, IndexError):
            clk_gpio_num = 0
        lines += [
            "/* ---------- Ethernet RMII ---------- */",
            _define("DUNEOS_HAVE_ETHERNET",    1),
            _define("DUNEOS_ETH_PHY_TYPE",     phy_type),
            _define("DUNEOS_ETH_PHY_ADDR",     net.get("phy_addr", 0)),
            _define("DUNEOS_ETH_MDC_PIN",      net["phy_mdc_pin"]),
            _define("DUNEOS_ETH_MDIO_PIN",     net["phy_mdio_pin"]),
            _define("DUNEOS_ETH_CLK_MODE",     clk_mode_v6),
            _define("DUNEOS_ETH_CLK_GPIO",     clk_gpio_num),
            "",
        ]
        break  # only one RMII interface per board

    # ----- Keyboard (I2C expander, legacy key) -----
    kb = board.get("keyboard")
    if kb:
        lines += [
            "/* ---------- Keyboard ---------- */",
            _define("DUNEOS_KB_I2C_ADDR", hex(kb["i2c_addr"]) if isinstance(kb["i2c_addr"], int) else kb["i2c_addr"]),
            "",
        ]

    # ----- USB -----
    usb = board.get("usb")
    _usb_mode = (usb.get("mode", "") if usb else "").lower()
    if _usb_mode in ("otg", "device"):
        vid = usb.get("vid", 0x303A)
        pid = usb.get("pid", 0x4DAE)
        lines += [
            "/* ---------- USB OTG (TinyUSB) ---------- */",
            _define("DUNEOS_HAVE_USB_OTG", 1),
            _define("DUNEOS_USB_VID", hex(vid) if isinstance(vid, int) else vid),
            _define("DUNEOS_USB_PID", hex(pid) if isinstance(pid, int) else pid),
        ]
        if usb.get("mtp") and usb.get("msc"):
            die("usb.mtp and usb.msc are exclusive: MSC hands the PC the raw "
                "sectors, so the board could not use its SD card while plugged "
                "in. Keep usb.mtp (default) or usb.msc, not both.")
        if usb.get("mtp"):
            lines.append(_define("DUNEOS_USB_MTP_BACKEND",
                                  f'"{usb["mtp"].get("backend", "sd")}"'))
        if usb.get("msc"):
            lines.append(_define("DUNEOS_USB_MSC_BACKEND",
                                  f'"{usb["msc"].get("backend", "sd")}"'))
        if usb.get("cdc", {}).get("enabled"):
            lines.append(_define("DUNEOS_USB_CDC_ENABLED", 1))
        if usb.get("otg_port"):
            lines.append(_define("DUNEOS_USB_OTG_PHY", usb["otg_port"]["phy"]))
        lines.append("")
    elif _usb_mode == "jtag":
        lines += ["/* ---------- USB JTAG/Serial (built-in) ---------- */",
                  _define("DUNEOS_HAVE_USB_JTAG", 1), ""]

    # ----- LEDs -----
    for led in board.get("leds", []):
        lid = led["id"].upper()
        lines += [
            f"/* ---------- LED {led['id']} ---------- */",
            _define(f"DUNEOS_LED_{lid}_PIN",         led["pin"]),
            _define(f"DUNEOS_LED_{lid}_ACTIVE_HIGH",  1 if led.get("active_high", True) else 0),
        ]
        if led.get("type") == "ws2812":
            lines.append(_define(f"DUNEOS_LED_{lid}_WS2812", 1))
        lines.append("")

    strips = led_strips(board)
    if strips:
        lines += ["/* ---------- Addressable strips (/dev/ledstrip<N>, declaration order) ---------- */",
                  _define("DUNEOS_LEDSTRIP_COUNT", len(strips))]
        for n, led in enumerate(strips):
            lines += [
                _define(f"DUNEOS_LEDSTRIP{n}_PIN", led["pin"]),
                _define(f"DUNEOS_LEDSTRIP{n}_SIZE", led.get("size", 1)),
                _define(f"DUNEOS_LEDSTRIP{n}_CHIP", LED_CHIP_IDS[led["type"]]),
                _define(f"DUNEOS_LEDSTRIP{n}_ORDER", LED_ORDER_IDS[led.get("order", "grb")]),
                _define(f"DUNEOS_LEDSTRIP{n}_MAX_BRIGHTNESS", led.get("max_brightness", 255)),
                _define(f"DUNEOS_LEDSTRIP{n}_MAX_MA", led.get("max_ma", LED_DEFAULT_MAX_MA)),
            ]
            if "ring" in led:
                offset, direction = led_ring_geometry(led)
                lines += [
                    _define(f"DUNEOS_LEDSTRIP{n}_RING", 1),
                    _define(f"DUNEOS_LEDSTRIP{n}_RING_OFFSET", offset),
                    _define(f"DUNEOS_LEDSTRIP{n}_RING_CCW", 1 if direction == "ccw" else 0),
                    _define("DUNEOS_LEDRING_STRIP", n),
                    _define("DUNEOS_LEDRING_SIZE", led.get("size", 1)),
                    _define("DUNEOS_LEDRING_OFFSET", offset),
                    _define("DUNEOS_LEDRING_CCW", 1 if direction == "ccw" else 0),
                ]
                lines += board_facts.ledring_theme_defines()
        lines.append("")

    return "\n".join(lines)


# ---------------------------------------------------------------------------
# partitions.csv (board-specific partition table)
# ---------------------------------------------------------------------------

# Fixed offsets (bytes)
_OVERHEAD_END   = 0x10000   # nvs + phy_init end; factory starts here
_KERNEL_SIZE    = 0x180000  # 1.5 MB factory (kernel)
_SYSBIN_SIZE    = 0x100000  # 1 MB LittleFS (/flash)
_MIN_FLASH_MB_FOR_SYSBIN = 4


INTENT_MACRO = {name: f"INPUT_INTENT_{name}" for name in (
    "NONE", "PREV", "NEXT", "ALT_PREV", "ALT_NEXT",
    "VALIDATE", "BACK", "TEXT", "ERASE", "MENU")}


def generate_input_topology(board: dict) -> list[str]:
    """Emit the kernel's static input map, or an explicit no-input verdict.

    drv_input.c serves this through ioctl(INPUT_GET_TOPOLOGY) from `static
    const` storage — the kernel heap is ~50-80 KiB free on the CardPuter and a
    map it allocates is a map it can fail to allocate.
    """
    try:
        topo = input_topology(board)
    except InputTopologyError as exc:
        die(f"board '{board.get('name', '?')}' input topology: {exc}")

    header = "/* ---------- Input topology (ioctl INPUT_GET_TOPOLOGY) ---------- */"

    if topo is None:
        # Explicit, not absent: a reader of this header must be able to tell
        # "no input source declared" from "bspgen forgot to emit the block".
        return [
            header,
            "/* This board declares no keyboard, button or encoder. The map is",
            " * empty by declaration, and CONFIG_DUNEOS_DRV_INPUT is not set, so",
            " * /dev/input/event0 does not exist here. */",
            _define("DUNEOS_INPUT_TOPOLOGY", 0),
            "",
        ]

    out = [header, _define("DUNEOS_INPUT_TOPOLOGY", 1),
           _define("DUNEOS_INPUT_HAS_KEYBOARD", 1 if topo["has_keyboard"] else 0),
           *([_define("DUNEOS_INPUT_HAS_TOUCH", 1)] if topo.get("has_touch") else []),
           _define("DUNEOS_INPUT_N_KEYS", len(topo["keys"])),
           _define("DUNEOS_INPUT_N_AXES", len(topo["axes"]))]

    if topo["keys"]:
        entries = ", ".join(
            "{{ {}, {}, {}, {} }}".format(
                k["code"], INTENT_MACRO[k["intent"]],
                INTENT_MACRO[k["intent_long"]], k["long_ms"])
            for k in topo["keys"])
        out.append(_define("DUNEOS_INPUT_KEYS_INIT", "{ " + entries + " }"))
    if topo["axes"]:
        entries = ", ".join(
            "{{ {}, {}, {}, {} }}".format(
                a["code"], INTENT_MACRO[a["intent_neg"]],
                INTENT_MACRO[a["intent_pos"]], a["counts_per_step"])
            for a in topo["axes"])
        out.append(_define("DUNEOS_INPUT_AXES_INIT", "{ " + entries + " }"))

    # Reachability is a property of the declaration, so it is recorded where the
    # declaration is read. A gap is not an error — the T-Embed cannot reach the
    # second axis and still navigates everything else — but it must not be
    # silent, or an app that needs the intent fails on the board with no trace.
    missing = unreachable_intents(topo)
    if missing:
        out.append("/* Intents NOT reachable on this board: "
                   + ", ".join(missing) + " */")
    else:
        out.append("/* Every intent in the vocabulary is reachable. */")
    out.append("")
    return out


# The kernel is entered at the start of the flash. The last sector stays free: erratum RP2350-E10's
# workaround block goes there in files other tools make.
_ARM_KERNEL_SIZE = 0x200000
_ARM_SYSBIN_SIZE = 0x600000
_ARM_TAIL        = 0x1000


def _sysbin_bytes(board: dict, default: int) -> int:
    declared = board.get("sysbin_size_kb")
    if declared is None:
        return default
    if isinstance(declared, bool) or not isinstance(declared, int) \
            or declared < _SYSBIN_SIZE // 1024 or declared % 4:
        die(f"board.sysbin_size_kb on board '{board['name']}' must be an integer multiple of 4, "
            f"at least {_SYSBIN_SIZE // 1024}, got {declared!r}.")
    return declared * 1024


def arm_flash_zones(board: dict) -> list[tuple[str, int, int]]:
    """(name, offset, size) of the kernel, the system image and /data in a pico-sdk board's flash."""
    flash_bytes = board.get("flash_size_mb", 4) * 1024 * 1024
    sysbin = _sysbin_bytes(board, _ARM_SYSBIN_SIZE)
    userdata = _ARM_KERNEL_SIZE + sysbin
    left = flash_bytes - _ARM_TAIL - userdata
    if left < _SYSBIN_SIZE:
        die(f"board '{board['name']}': {flash_bytes >> 20} MB of flash leave {max(left, 0) // 1024} KiB for "
            f"userdata; keep at least {_SYSBIN_SIZE // 1024} KiB (sysbin_size_kb).")
    return [("factory", 0, _ARM_KERNEL_SIZE), ("sysbin", _ARM_KERNEL_SIZE, sysbin),
            ("userdata", userdata, left)]


def generate_arm_partitions(board: dict) -> str:
    kinds = {"factory": "app,  factory", "sysbin": "data, spiffs", "userdata": "data, spiffs"}
    lines = [f"# DuneOS flash zones - {board.get('flash_size_mb', 4)}MB flash ({board['name']})",
             "# Name,   Type, SubType,  Offset,    Size"]
    lines += [f"{name}, {kinds[name]}, 0x{offset:x}, 0x{size:x}" for name, offset, size in arm_flash_zones(board)]
    return "\n".join(lines) + "\n"


# A launcher and its back-buffer beside a shell; what is left is the kernel's own heap.
_ARM_SCREEN_ARENA_KB = 352


def generate_arm_config(board: dict) -> str:
    """The kernel drivers this chip's port has, of those the board declares."""
    usb = board.get("usb") or {}
    lines = [f"# Board: {board['name']}", "# Generated by duneos-bspgen -- do not edit manually.",
             "CONFIG_DUNEOS_DRV_NULL=y", "CONFIG_DUNEOS_DRV_UART=y", "CONFIG_DUNEOS_DRV_KLOG=y",
             "CONFIG_DUNEOS_DRV_GPIO=y"]
    if str(usb.get("mode", "")).lower() == "otg" and (usb.get("cdc") or {}).get("enabled"):
        lines.append("CONFIG_DUNEOS_DRV_USB_CDC=y")
    if board.get("i2c"):
        lines.append("CONFIG_DUNEOS_DRV_I2C=y")
    if board_facts.raw_spi_buses(board):
        lines += ["CONFIG_DUNEOS_DRV_SPI=y", "CONFIG_DUNEOS_SPI_WORDS=y"]
    if board.get("display") and board_facts.display_bl_pin(board["display"]) >= 0:
        lines.append("CONFIG_DUNEOS_DRV_BACKLIGHT=y")
    if has_source(board):
        lines.append("CONFIG_DUNEOS_DRV_INPUT=y")
    if boot_key(board):
        lines.append("CONFIG_DUNEOS_DRV_INPUT_BOOT_KEY=y")
    if board.get("touch"):
        lines += ["CONFIG_DUNEOS_DRV_TOUCH=y", f"CONFIG_DUNEOS_DRV_TOUCH_{board['touch']['type'].upper()}=y"]
    if board.get("display"):
        lines.append(f"CONFIG_DUNEOS_APP_ARENA_KB={_ARM_SCREEN_ARENA_KB}")
    return "\n".join(lines) + "\n"


def generate_partitions(board: dict) -> str:
    """Return the content of the board-specific partitions.csv."""
    name          = board["name"]
    flash_size_mb = board.get("flash_size_mb", 8)
    flash_bytes   = flash_size_mb * 1024 * 1024

    factory_offset = _OVERHEAD_END
    factory_end    = factory_offset + _KERNEL_SIZE

    lines = [
        f"# DuneOS partition table — {flash_size_mb}MB flash ({name})",
        "# Name,   Type, SubType,  Offset,    Size",
        f"nvs,      data, nvs,      0x9000,    0x6000",
        f"phy_init, data, phy,      0xf000,    0x1000",
        f"factory,  app,  factory,  0x{factory_offset:x},   0x{_KERNEL_SIZE:x}",
    ]

    # userdata: LittleFS mounted at /data by the kernel — app-writable state
    # that must survive `dbt system flash` (which regenerates all of /flash).
    # Replaces the historical `storage` FAT partition, which nothing mounted.
    if flash_size_mb >= _MIN_FLASH_MB_FOR_SYSBIN:
        sysbin_size = _sysbin_bytes(board, _SYSBIN_SIZE)
        sysbin_offset   = factory_end
        userdata_offset = sysbin_offset + sysbin_size
        userdata_size   = flash_bytes - userdata_offset
        if userdata_size < _SYSBIN_SIZE:
            die(f"board.sysbin_size_kb on board '{name}' leaves {userdata_size // 1024} KiB "
                f"for userdata in {flash_size_mb} MB of flash; keep at least "
                f"{_SYSBIN_SIZE // 1024} KiB.")
        lines += [
            f"sysbin,   data, spiffs,   0x{sysbin_offset:x},  0x{sysbin_size:x}",
            f"userdata, data, spiffs,   0x{userdata_offset:x},  0x{userdata_size:x}",
        ]
    else:
        # Flash too small for a dedicated sysbin partition
        userdata_offset = factory_end
        userdata_size   = flash_bytes - userdata_offset
        lines += [
            f"userdata, data, spiffs,   0x{userdata_offset:x},  0x{userdata_size:x}",
        ]

    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# sdkconfig.board (Kconfig driver selection fragment)
# ---------------------------------------------------------------------------

# Maps CPU to IDF_TARGET string.
CPU_IDF_TARGET = {cpu: cpu for cpu in VALID_CPUS}  # esp32s3 → "esp32s3", etc.

# Chips whose USB OTG controller is full-speed only: bulk packets are 64 B.
USB_FULL_SPEED_CPUS = frozenset({"esp32s2", "esp32s3"})
USB_FS_MAX_PACKET = 64


# board.chip_rev_min -> (needs the "< v3" option set, REV_MIN symbol suffix), ESP32-P4 only.
P4_CHIP_REVISIONS = {
    "0.0": (True, "0"), "0.1": (True, "1"), "1.0": (True, "100"),
    "3.0": (False, "300"), "3.1": (False, "301"),
}


def chip_rev_kconfig(board: dict, rev) -> list[str]:
    name = board["name"]
    if board["cpu"] != "esp32p4":
        die(f"board.chip_rev_min on board '{name}' is only supported on cpu esp32p4, "
            f"not '{board['cpu']}'.")
    if not isinstance(rev, str) or rev not in P4_CHIP_REVISIONS:
        die(f"board.chip_rev_min on board '{name}' must be one of "
            f"{', '.join(repr(r) for r in P4_CHIP_REVISIONS)} (a quoted string), got {rev!r}.")
    less_v3, suffix = P4_CHIP_REVISIONS[rev]
    lines = [f"# Minimum chip revision v{rev}"]
    if less_v3:
        lines.append("CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y")
    lines += [f"CONFIG_ESP32P4_REV_MIN_{suffix}=y", ""]
    return lines


def generate_sdkconfig_board(board: dict) -> str:
    """
    Return the full content of sdkconfig.board for this board.

    This file replaces the hand-written sdkconfig.defaults per board.
    It is generated from the board YAML and is gitignored.
    The root sdkconfig.defaults covers project-wide settings only.
    """
    name = board["name"]
    lines = [
        f"# Board: {name}",
        f"# Generated by duneos-bspgen -- do not edit manually.",
        "",
    ]

    # ---- Flash ----
    flash_mb = board.get("flash_size_mb", 4)
    lines += [
        "# Flash",
        f"CONFIG_ESPTOOLPY_FLASHSIZE_{flash_mb}MB=y",
        f'CONFIG_ESPTOOLPY_FLASHSIZE="{flash_mb}MB"',
        "",
    ]

    if board.get("flash_mode") == "quad":
        lines += ["# Quad flash: no octal flash driver", f"# {OCTAL_FLASH_DRIVER} is not set", ""]
    elif board.get("flash_mode") == "octal":
        lines += ["# Octal flash", "CONFIG_ESPTOOLPY_OCT_FLASH=y", f"{OCTAL_FLASH_DRIVER}=y", ""]
    elif board["cpu"] == "esp32s3":
        # Said, not left to ESP-IDF's default: a build directory made while the board declared
        # `quad` caches the driver as off, and only a contradiction makes dbt refuse it.
        lines += ["# Flash not declared quad: the octal flash driver stays", f"{OCTAL_FLASH_DRIVER}=y", ""]
    if board.get("flash_driver") == "rom":
        lines += ["# Flash driver in ROM", "CONFIG_SPI_FLASH_ROM_IMPL=y", ""]
    if "dcache_kb" in board:
        lines += ["# Data cache", f"CONFIG_ESP32S3_DATA_CACHE_{board['dcache_kb']}KB=y", ""]
    for key, values in board_facts.SPEED_CHOICES.items():
        if key in board:
            lines += [f"# {key}: {board[key]}", f"{values[board[key]]}=y", ""]

    # ---- PSRAM ----
    psram_mb   = board.get("psram_size_mb", 0)
    psram_type = board.get(
        "psram_type", "hex" if board["cpu"] == "esp32p4" else "opi").lower()
    # Where the kernel executes from, on an OPI PSRAM board. The default copies
    # code+rodata into PSRAM (FETCH_INSTRUCTIONS/RODATA) — required only when an
    # OPI flash and an OPI PSRAM share the one MSPI. A DIO/QIO-flash board runs
    # markedly faster from the flash instruction cache: `psram_kernel_exec: flash`
    # turns the copy off. Measured 4.0s -> 1.16s app load on the T-Embed
    # (ROADMAP 4bis / PSRAM-01). Default stays 'psram' so no board changes silently.
    kernel_in_psram = str(board.get("psram_kernel_exec", "psram")).lower() != "flash"
    if psram_mb > 0:
        lines += ["# PSRAM", "CONFIG_SPIRAM=y"]
        if psram_type == "hex":
            # ESP32-P4: the only line mode ESP-IDF offers is HEX, and the 80M default the
            # S3 branch writes below is valid on the P4 too, so it must not leak here.
            lines += ["CONFIG_SPIRAM_MODE_HEX=y", "CONFIG_SPIRAM_SPEED_200M=y"]
        elif psram_type == "opi":
            exec_flag = "y" if kernel_in_psram else "n"
            lines += [
                "CONFIG_SPIRAM_MODE_OCT=y",
                "CONFIG_SPIRAM_SPEED_80M=y",
                f"CONFIG_SPIRAM_FETCH_INSTRUCTIONS={exec_flag}",
                f"CONFIG_SPIRAM_RODATA={exec_flag}",
            ]
        else:  # qspi
            lines += ["CONFIG_SPIRAM_MODE_QUAD=y"]
        if board.get("psram_app_exec") is True:
            lines += ["CONFIG_DUNEOS_PSRAM_APP_EXEC=y"]
        lines += ["# Keeps FatFs buffers in PSRAM (see sdkconfig.defaults)",
                  "CONFIG_FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS=y"]
    else:
        lines += ["# PSRAM", "CONFIG_SPIRAM=n"]
    lines.append("")

    # ---- Chip revision (ESP32-P4) ----
    # ESP-IDF refuses silicon older than its default minimum (v3.1 on the P4) before any
    # DuneOS line prints; the v0.x/v1.x parts need a different option set altogether.
    rev = board.get("chip_rev_min")
    if rev is not None:
        lines += chip_rev_kconfig(board, rev)

    # ---- Console ----
    # "console" controls the ESP-IDF early-boot serial console (CONFIG_ESP_CONSOLE_*).
    # It is NOT the same as log output: DuneOS always redirects ESP_LOG* to whatever
    # output device makes sense for the board (USB CDC, UART, …) at runtime via
    # esp_log_set_vprintf — independently of this setting.
    #
    # Supported values:  uart | usb_jtag | usb_cdc | none
    #   uart     → CONFIG_ESP_CONSOLE_UART_DEFAULT  (UART0, GPIO43/44 on ESP32-S3)
    #   usb_jtag → CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    #   usb_cdc  → CONFIG_ESP_CONSOLE_USB_CDC  (conflicts with TinyUSB — avoid)
    #   none     → CONFIG_ESP_CONSOLE_NONE     (recommended when usb.mode=otg so
    #              that UART0 stays free for application use)
    #
    # When usb.mode=otg the default is "none" (TinyUSB owns GPIO19/20, so JTAG is
    # unavailable, and UART0 must not be claimed by the kernel for its own console).
    # When usb.mode=jtag the console is forced to "usb_jtag" regardless of this field.
    usb = board.get("usb")
    usb_mode = (usb.get("mode", "") if usb else "").lower()
    if usb_mode == "jtag":
        console = "usb_jtag"
    elif usb_mode in ("otg", "device"):
        console = board.get("console", "none").lower()
    else:
        console = board.get("console", "uart").lower()

    if console == "usb_jtag":
        lines += ["# Console", "CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y", ""]
    elif console == "usb_cdc":
        lines += ["# Console", "CONFIG_ESP_CONSOLE_USB_CDC=y", ""]
    elif console == "none":
        lines += ["# Console — none (klog redirected to USB CDC via esp_log_set_vprintf)",
                  "CONFIG_ESP_CONSOLE_NONE=y", ""]
    else:
        lines += ["# Console", "CONFIG_ESP_CONSOLE_UART_DEFAULT=y"]
        # An explicit `console: uart` is a statement that UART is the ONLY console
        # the board has. On chips with a USB-Serial-JTAG unit, ESP-IDF otherwise
        # keeps CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y and binds stdout
        # (fd 1) to that secondary peripheral, so an application's write(1, …)
        # never reaches the UART. Boards that merely default to "uart" without
        # saying so keep IDF's secondary console untouched.
        if board.get("console") and board["cpu"] in SECONDARY_CONSOLE_CPUS:
            lines += ["CONFIG_ESP_CONSOLE_SECONDARY_NONE=y"]
        lines += [""]

    # ---- Main task stack ----
    # `main_task_stack: N` declares the depth main_task actually needs on THIS
    # board. It is a per-board measurement, not a project-wide policy: the peak
    # is a property of (architecture x that board's boot workload) — Xtensa
    # spills a register window per call frame and RISC-V does not, and a board
    # with no SD never walks the sdspi mount path. Declaring it in
    # sdkconfig.defaults would make every board pay one board's maximum
    # (ADR 040). Omitting the key leaves ESP-IDF's own default in force.
    stack = board.get("main_task_stack")
    if stack is not None:
        # A silently coerced value here is a stack overflow on a board nobody
        # measured, so every rejection names the board and the value.
        if isinstance(stack, bool) or not isinstance(stack, int):
            die(f"board.main_task_stack on board '{name}' must be an integer "
                f"number of bytes, got {type(stack).__name__} ({stack!r})")
        if stack <= 0:
            die(f"board.main_task_stack on board '{name}' must be positive, "
                f"got {stack}")
        if stack % 4 != 0:
            die(f"board.main_task_stack on board '{name}' must be a multiple "
                f"of 4 bytes (stack words are 4-byte aligned), got {stack}")
        lines += ["# Main task stack (measured on this board — see board.yaml)",
                  f"CONFIG_ESP_MAIN_TASK_STACK_SIZE={stack}", ""]

    # ---- WiFi receive buffers ----
    # `wifi_static_rx_buffers: N` is a per-board RAM choice (NET-RAM-04, Q4): the radio holds
    # N static receive buffers from start. Validated with the other WiFi keys.
    rx = board.get("wifi_static_rx_buffers")
    if rx is not None:
        lines += ["# WiFi static receive buffers (board.yaml wifi_static_rx_buffers)",
                  f"CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM={rx}", ""]

    # ---- Exec placement ----
    keep = board.get("exec_keep_bytes")
    if keep is not None:
        lines += ["# IRAM-only exec memory kept in one piece for the biggest app (board.yaml exec_keep_bytes)",
                  f"CONFIG_DUNEOS_EXEC_KEEP_BYTES={keep}", ""]

    # ---- Emulator target ----
    # `qemu: true` means "this board only ever runs under an emulator". Its one
    # effect is the loader's exec write path (SPEC-leg-29): qemu-xtensa does not
    # alias the IRAM and DRAM views of internal SRAM. Never declare it on a
    # board that exists physically.
    # The key is strictly boolean: `qemu: "false"` as a YAML string is truthy in
    # Python and would silently arm the emulator write path.
    qemu = board.get("qemu", False)
    if not isinstance(qemu, bool):
        die(f"board.qemu must be a boolean, got {type(qemu).__name__} "
            f"({qemu!r}); quote nothing — write `qemu: true` or omit the key")
    if qemu:
        # kernel/duneos_loader/Kconfig declares DUNEOS_TARGET_QEMU with
        # `depends on IDF_TARGET_ARCH_XTENSA`, so on any other architecture the
        # symbol would be written into sdkconfig.board and dropped by Kconfig
        # with no diagnostic — a board silently running the wrong write path.
        if board["cpu"] not in XTENSA_CPUS:
            die(f"board.qemu is only supported on Xtensa CPUs, not '{board['cpu']}': "
                "CONFIG_DUNEOS_TARGET_QEMU depends on IDF_TARGET_ARCH_XTENSA in "
                "kernel/duneos_loader/Kconfig. Widen that dependency, and give the "
                "loader a RISC-V exec write path, before declaring it here.")
        lines += ["# Emulator target (no IRAM/DRAM SRAM alias)",
                  "CONFIG_DUNEOS_TARGET_QEMU=y", ""]

    # ---- Memory protection (must be off for dynamic code loading) ----
    lines += ["# Dynamic app loading requires no MEMPROT",
              "CONFIG_ESP_SYSTEM_MEMPROT=n", ""]

    # ---- DuneOS drivers ----
    lines += ["# DuneOS kernel drivers", "CONFIG_DUNEOS_DRV_NULL=y",
              "CONFIG_DUNEOS_DRV_UART=y", "CONFIG_DUNEOS_DRV_KLOG=y",
              "CONFIG_DUNEOS_DRV_GPIO=y", ""]

    if "logic" in board:
        lines += ["CONFIG_DUNEOS_DRV_LOGIC=y", ""]

    if led_strips(board):
        lines += ["CONFIG_DUNEOS_DRV_LEDSTRIP=y", ""]
        if led_ring(board):
            lines += ["CONFIG_DUNEOS_LEDTRIG_INPUT=y", ""]

    if "ir" in board:
        lines += ["CONFIG_DUNEOS_DRV_IR=y"]
        if "rx_pin" in board["ir"]:
            lines += ["CONFIG_DUNEOS_DRV_IR_RX=y"]
        lines += [""]

    if _has_subghz_rx(board):
        lines += ["CONFIG_DUNEOS_DRV_SUBGHZ_RX=y", ""]

    if board.get("i2c"):
        lines += ["CONFIG_DUNEOS_DRV_I2C=y", ""]

    if (board.get("audio") or {}).get("speaker"):
        lines += ["CONFIG_DUNEOS_DRV_I2S=y", ""]
    if (board.get("audio") or {}).get("codec"):
        lines += ["CONFIG_DUNEOS_DRV_I2S_CODEC=y", ""]

    raw_buses = board_facts.raw_spi_buses(board)
    if raw_buses:
        lines += ["CONFIG_DUNEOS_DRV_SPI=y", ""]

    batt = board.get("battery")
    if batt:
        btype = batt.get("type", "adc_simple")
        if btype == "adc_simple":
            lines.append("CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE=y")
            lines.append("")
        # Any other type (bq27220, max17043, ip5306, …) is userspace-served
        # by apps/system/battery_daemon; nothing to enable kernel-side.

    if board_facts.adc_channels(board):
        lines += ["CONFIG_DUNEOS_DRV_IIO_ADC=y", ""]

    disp = board.get("display")
    if disp:
        # Display backend selection:
        #   PSRAM board → kernel /dev/fb0 (drv_fb_st7789).
        #   No PSRAM, display SPI = one of the raw buses → userspace libst7789
        #     opens its /dev/spidev<B>.<C> node. No kernel display driver needed.
        # The drv_disp_st7789.c (/dev/disp0) path was retired in 24-debt #6+#2.
        if psram_mb > 0:
            lines.append("CONFIG_DUNEOS_DRV_FB=y")
            if board_facts.display_is_dsi(disp):
                lines.append("CONFIG_DUNEOS_DRV_FB_DSI=y")
        if board_facts.display_bl_pin(disp) >= 0:
            lines.append("CONFIG_DUNEOS_DRV_BACKLIGHT=y")
        lines.append("")

    # The keyboard-matrix scanner lives in userspace (apps/system/kb_iomatrix.dap,
    # 24-debt #5). The kernel owns /dev/input/event0, the encoder (HW counter) and
    # the GPIO buttons (interrupts, INPUT-ISR-01).
    if has_source(board):
        lines.append("CONFIG_DUNEOS_DRV_INPUT=y")
        if board.get("encoder"):
            lines.append("CONFIG_DUNEOS_DRV_INPUT_ENCODER=y")
        if board.get("pmic"):
            lines.append("CONFIG_DUNEOS_DRV_AXP202=y")
        if board.get("touch"):
            lines += ["CONFIG_DUNEOS_DRV_TOUCH=y",
                      f"CONFIG_DUNEOS_DRV_TOUCH_{board['touch']['type'].upper()}=y"]
        lines.append("")

    for exp in board.get("gpio_expanders", []):
        etype = exp.get("type", "").lower().replace("-", "_")
        config_key = f"CONFIG_DUNEOS_DRV_GPIOCHIP_{etype.upper()}=y"
        if config_key not in lines:
            lines.append(config_key)
    if board.get("gpio_expanders"):
        lines.append("")


    for net in board.get("network", []):
        if net.get("interface", "").lower() == "rmii":
            lines += [
                "# Ethernet RMII",
                "CONFIG_DUNEOS_DRV_ETH=y",
                "CONFIG_ETH_ENABLED=y",
                "CONFIG_ETH_USE_ESP32_EMAC=y",
            ]
            phy = net.get("type", "").lower()
            # Keep in sync with _PHY_TYPE_MAP (board_config.h side) so every PHY
            # the kernel can be compiled for also gets its IDF Kconfig enabled.
            _phy_kconfig = {
                "lan8720": "CONFIG_ETH_PHY_LAN8720=y",
                "ksz8081": "CONFIG_ETH_PHY_KSZ8081=y",
                "rtl8201": "CONFIG_ETH_PHY_RTL8201=y",
                "ip101":   "CONFIG_ETH_PHY_IP101=y",
            }
            if phy in _phy_kconfig:
                lines.append(_phy_kconfig[phy])
            # Generic ETH_CLOCK_GPIO<N>_<IN|OUT> parsing — mirrors the
            # board_config.h DUNEOS_ETH_CLK_GPIO emission so the two stay in
            # sync for any pin (GPIO0 in, GPIO0/16/17 out on ESP32).
            clk_mode = net.get("clk_mode", "ETH_CLOCK_GPIO0_IN")
            try:
                clk_gpio = int(clk_mode.replace("ETH_CLOCK_GPIO", "").split("_")[0])
            except (ValueError, IndexError):
                clk_gpio = 0
            if "_OUT" in clk_mode:
                lines += ["CONFIG_ETH_RMII_CLK_OUTPUT=y",
                          f"CONFIG_ETH_RMII_CLK_OUT_GPIO={clk_gpio}"]
            else:
                lines.append("CONFIG_ETH_RMII_CLK_INPUT=y")
            lines.append("")
            break

    if board.get("wifi") is True:
        lines += ["CONFIG_DUNEOS_DRV_WIFI=y", ""]

    if board_facts.has_companions(board):
        lines += ["# Companion chips: /dev/companion<N> (firmware catalogue, PORT-P4-10)",
                  "CONFIG_DUNEOS_DRV_COMPANION=y", ""]

    hosted = board_facts.wifi_hosted(board)
    if not hosted and board["cpu"] == "esp32p4":
        lines += ["# No radio here: ESP-IDF offers the remote one on every ESP32-P4, none is linked",
                  *REMOTE_RADIO_LINES, ""]
    if hosted:
        w = hosted["width"]
        lines += [
            "# WiFi on the ESP32-C6 companion: ESP-Hosted over SDIO (managed components",
            "# espressif/esp_hosted + espressif/esp_wifi_remote, platform/esp_idf/duneos_hosted)",
            "CONFIG_DUNEOS_DRV_WIFI=y",
            "CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO=y",
            "CONFIG_ESP_WIFI_REMOTE_ENABLED=y",
            "CONFIG_ESP_WIFI_REMOTE_LIBRARY_HOSTED=y",
            "CONFIG_SLAVE_IDF_TARGET_ESP32C6=y",
            "CONFIG_ESP_HOSTED_ENABLED=y",
            "CONFIG_ESP_HOSTED_SDIO_HOST_INTERFACE=y",
            *REMOTE_RADIO_LINES,
            "# CONFIG_ESP_HOSTED_TRANSPORT_RESTART_ON_FAILURE is not set",
            "# CONFIG_ESP_HOSTED_WIFI_AUTO_CONNECT_ON_STA_START is not set",
            f"CONFIG_ESP_HOSTED_SDIO_SLOT_{hosted['slot']}=y",
            f"CONFIG_ESP_HOSTED_SDIO_{w}_BIT_BUS=y",
            f"CONFIG_ESP_HOSTED_SDIO_CLOCK_FREQ_KHZ={hosted['freq_khz']}",
            f"CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_CLK_SLOT_{hosted['slot']}={hosted['clk_pin']}",
            f"CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_CMD_SLOT_{hosted['slot']}={hosted['cmd_pin']}",
            f"CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_D0_SLOT_{hosted['slot']}={hosted['d0_pin']}",
        ]
        suffix = "4BIT_BUS" if w == 4 else "1BIT_BUS"
        for i in range(1, w):
            lines.append(f"CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_D{i}_{suffix}_SLOT_{hosted['slot']}="
                         f"{hosted[f'd{i}_pin']}")
        lines += [
            f"CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE={hosted['reset_pin']}",
            "CONFIG_ESP_HOSTED_SDIO_RESET_ACTIVE_" + ("HIGH" if hosted["reset_active_high"] else "LOW") + "=y",
            "",
        ]

    # usb_mode already computed above for console selection
    if usb_mode in ("otg", "device"):  # "device" is the legacy name for "otg"
        lines += ["# USB OTG (TinyUSB — esp_tinyusb managed component)"]
        if usb.get("mtp"):
            lines.append("CONFIG_DUNEOS_DRV_USB_MTP=y")
        if usb.get("msc"):
            lines.append("CONFIG_DUNEOS_DRV_USB_MSC=y")
            lines.append("CONFIG_TINYUSB_MSC_ENABLED=y")
        if usb.get("cdc", {}).get("enabled"):
            lines.append("CONFIG_DUNEOS_DRV_USB_CDC=y")
            lines.append("CONFIG_TINYUSB_CDC_ENABLED=y")
            if board.get("cpu") in USB_FULL_SPEED_CPUS or usb.get("otg_port"):
                # One OUT transfer per max-size packet. With esp_tinyusb's 512 B
                # default a host write of exactly 64 B is a full packet that does
                # not end the transfer, so the line waits for the next keystroke.
                lines.append(f"CONFIG_TINYUSB_CDC_EP_BUFSIZE={USB_FS_MAX_PACKET}")
        lines.append("")
    elif usb_mode == "jtag":
        lines += ["# USB JTAG/Serial (built-in — no TinyUSB)", ""]

    # ---- Raw Kconfig overrides ----
    # board.yaml kconfig: list is emitted verbatim — use for board-specific
    # tuning that bspgen doesn't model structurally. Prefer a typed key when one
    # exists (main_task_stack), since only those get validated.
    # This block is emitted last, so a raw entry would silently outrank a typed
    # key that declares the same symbol — refuse the ambiguity instead.
    if stack is not None:
        for kv in board.get("kconfig", []):
            if kconfig_symbol(kv) == "CONFIG_ESP_MAIN_TASK_STACK_SIZE":
                die(f"board '{name}' sets the main task stack twice: "
                    f"main_task_stack={stack} and a raw kconfig entry "
                    f"({str(kv)!r}). The raw list is emitted last and would win. "
                    "Keep main_task_stack and drop the raw entry.")
    for kv in board.get("kconfig", []):
        sym = kconfig_symbol(kv)
        if is_watchdog_policy_symbol(sym):
            die(f"board '{name}' overrides the watchdog policy through a raw "
                f"kconfig entry ({str(kv)!r}). The task watchdog, the interrupt "
                "watchdog and the panic action are project-wide "
                "(sdkconfig.defaults, BRICK-01): a board that cannot be "
                "power-cycled must reboot on a hang. Remove the entry.")
    for kv in board.get("kconfig", []):
        lines.append(str(kv))
    if board.get("kconfig"):
        lines.append("")

    # ---- Partition table ----
    lines += [
        "# Partition table (layout generated from flash_size_mb)",
        "CONFIG_PARTITION_TABLE_CUSTOM=y",
        f'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="boards/{name}/partitions.csv"',
        "",
    ]

    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------

def main() -> None:
    parser = argparse.ArgumentParser(
        prog="duneos-bspgen",
        description="Generate board_config.h (+ idf_target.txt + sdkconfig.board) "
                    "from a DuneOS board YAML descriptor",
    )
    parser.add_argument("yaml", help="Path to board YAML file")
    parser.add_argument("--out", help="Output path (default: boards/<name>/board_config.h)")
    parser.add_argument("--dry-run", action="store_true",
                        help="Print generated header to stdout, do not write files")
    args = parser.parse_args()

    yaml_path = Path(args.yaml)
    if not yaml_path.exists():
        die(f"File not found: {yaml_path}")

    # Board YAMLs contain UTF-8 comments (arrows, dashes); never rely on the
    # Windows locale codepage (cp1252) which rejects some UTF-8 bytes.
    with open(yaml_path, encoding="utf-8") as f:
        doc = yaml.safe_load(f)

    if "board" not in doc:
        die(f"'{yaml_path}' has no top-level 'board:' key")

    board = doc["board"]
    validate(board, yaml_path)

    header         = generate(board)
    esp_family     = board["cpu"] not in ARM_CPUS
    sdkconfig_frag = generate_sdkconfig_board(board) if esp_family else generate_arm_config(board)
    partitions     = generate_partitions(board) if esp_family else generate_arm_partitions(board)
    idf_target     = CPU_IDF_TARGET.get(board["cpu"], board["cpu"])

    if args.dry_run:
        print("=== board_config.h ===")
        print(header)
        print("\n=== sdkconfig.board ===")
        print(sdkconfig_frag)
        print("\n=== partitions.csv ===")
        print(partitions)
        if esp_family:
            print(f"\n=== idf_target.txt ===\n{idf_target}")
        return

    name = board["name"]
    if args.out:
        out_path = Path(args.out)
    else:
        # Output alongside board.yaml (boards/<name>/board_config.h)
        out_path = yaml_path.parent / "board_config.h"

    out_dir = out_path.parent
    out_dir.mkdir(parents=True, exist_ok=True)

    out_path.write_text(header + "\n", encoding='utf-8')
    print(f"Generated: {out_path}")

    sdkconfig_path = out_dir / "sdkconfig.board"
    sdkconfig_path.write_text(sdkconfig_frag, encoding='utf-8')
    print(f"Generated: {sdkconfig_path}")

    partitions_path = out_dir / "partitions.csv"
    partitions_path.write_text(partitions, encoding='utf-8')
    print(f"Generated: {partitions_path}")

    if not esp_family:
        return

    idf_target_path = out_dir / "idf_target.txt"
    idf_target_path.write_text(idf_target + "\n", encoding='utf-8')
    print(f"Generated: {idf_target_path}")


if __name__ == "__main__":
    main()
