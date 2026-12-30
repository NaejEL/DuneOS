"""MAGIC-01 — the hardware-literal gate over `kernel/` and `arch/`.

ADR 015 and ADR 018 already forbid a board-varying constant in kernel or arch
code; three violations landed anyway (`project/roadmap/delivered.md` section 4quater). This module is the
check that section asked for. bspgen owns the `DUNEOS_*` macro vocabulary, so a
board-varying quantity reaching `kernel/` or `arch/` without passing through a
generated macro is mechanically detectable.

Three rules, all over tracked blobs read from the git index:

* ``hardware-literal`` — a ``#define``, at file scope or inside a function
  body, whose name carries a concept segment from :data:`LEXICON` and whose
  value is a constant integer expression other than 0 or 1. A literal inside a
  preprocessor block passes only when one ``DUNEOS_*`` macro guarding it repeats
  the quantity the literal carries, names every *generator-known* subsystem the
  literal names, and is not a mere presence flag — the four clauses of
  :func:`guard_exempts`. A device word no generator emits is unknown to clause
  4, which is blind spot (g). ``#define DETENT_COUNTS 4`` under
  ``#ifdef DUNEOS_ENCODER_COUNTS_PER_DETENT`` passes; it is the board-says-
  nothing default MAGIC-02 shipped. ``#define SD_CS_PIN 10`` fires under
  ``#if DUNEOS_HAS_SD`` (a presence flag), under
  ``#if DUNEOS_SD_CD_PIN >= 0`` (a different pin on the same subsystem) and
  under ``#ifdef DUNEOS_DISPLAY_CS_PIN`` (the same pin on a different
  subsystem). Exempting on a shared segment alone made PIN a universal key:
  9 of the 44 live guarded directives — all in ``init.c``, ``vfs.c``,
  ``st7789_hw.c`` and ``drv_uart.c`` — carry it, so a guard on any one pin
  exempted every pin literal written inside it.
* ``unknown-generated-macro`` — a ``DUNEOS_*`` name guarded on, defined nowhere
  in the tree, and absent from the harvested bspgen vocabulary. This is the
  failure that made MAGIC-02 inert for a day: the knob was wired, the macro was
  never emitted, the literal fallback ran the whole time.
* ``board-config-not-included`` — a translation unit referencing a generated
  macro without reaching ``board_config.h``, directly or through a tracked
  header. The other half of the same MAGIC-02 failure.

The vocabulary is never grepped out of the generators' source: 7 of the names
`kernel/` guards on are built by f-string interpolation (``DUNEOS_SPI1_HOST``,
``DUNEOS_UART1_TX_PIN`` and siblings), so a grep reports them as unknown and the
gate fires falsely. :func:`harvest_vocabulary` runs the generators instead.

Declared blind spots — what this rule knowingly does not catch:

* (a) a board-varying literal in an **expression** rather than a ``#define``.
  1 609 integer literals live under `kernel/` and `arch/`, 260 of them in
  expressions, and none are defensibly separable from bit packing, protocol
  field widths and panel power-up delays. A rule there would be pure noise.
* (b) a board-varying literal whose macro name uses **no concept segment** from
  :data:`LEXICON`. Measured, not illustrated: every segment the generators emit
  is either a concept or carries a reason in :data:`EXCLUDED_SEGMENTS`, and a
  literal named only out of that second set — ``#define HAVE_DISPLAY 2``,
  ``#define GPIOCHIP_LIST 3``, or a bare ``#define FOO 15`` — is invisible. The
  exclusions are not guesses: each one's false-positive cost on the tracked tree
  was measured, and the costliest, ``GPIO``, is named with the five it would
  cost.
* (c) an **enum constant** rather than a ``#define``. Only ``#define`` lines are
  examined, so a board value smuggled into an enumerator is invisible here.
* (d) a pin whose number is **0 or 1**, since a body whose every literal is one
  of those two is excluded before the macro name is looked at — they are
  structural almost everywhere. ``#define LED_PIN (1 << 0)`` is in this class
  too.
* (e) a board-varying literal reached through another macro — ``#define CS_PIN
  LCD_CS`` where ``LCD_CS`` is itself a literal elsewhere. Only the ``#define``
  that holds the number is examined; no macro expansion is performed.
* (f) a literal **guarded by the macro for its own quantity on its own
  subsystem**, where the guard is not an ``#ifdef``. ``#define BL_PWM_PIN 38``
  under ``#if DUNEOS_DISPLAY_BL_PIN >= 0`` is lexically identical to the
  accepted MAGIC-02 default and passes. So does a sibling whose own signal word
  is in no lexicon — ``#define UART1_RTS_PIN 7`` under
  ``#ifdef DUNEOS_UART1_TX_PIN`` — because RTS names nothing the generators
  emit. Presence-flag exemption is closed outright, and cross-subsystem
  exemption is closed *between subsystems the generators name*; same-subsystem
  siblings are not, and no lexical rule separates them from the shape the gate
  must accept.
* (g) a literal naming its device with a **word no generator emits** — TOUCH,
  LORA, IMU, OLED, TFT, KNOB. ``subsystems`` is then empty, clause 4 has
  no subsystem to require, and a guard need only repeat the signal word:
  ``#define TOUCH_RST_PIN 5`` under ``#if DUNEOS_DISPLAY_RST_PIN >= 0`` passes,
  and so do ``LORA_TX_PIN`` under ``#ifdef DUNEOS_UART1_TX_PIN`` and
  ``IMU_HOST`` under ``#ifdef DUNEOS_SPI1_HOST``. This is a *different device's*
  quantity, not the sibling quantity of (f), which is why it is its own entry.
  Sized exhaustively over the live tree rather than asserted: **20 escaping
  combinations out of 75 guarded sites x 26 realistic literals**, against a
  universal exemption key before the four clauses. Closing (g) was considered
  and refused — every rule that closes it also rejects ``#define PANEL_WIDTH
  240`` under ``#ifdef DUNEOS_DISPLAY_WIDTH``, which the gate must accept.
"""

from __future__ import annotations

import importlib.util
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

# Hand-curated (SPEC Q3): full derivation from the vocabulary's tail segments
# pulls in DRV, HAVE, TYPE, LIST and NAME, which name structural macros and
# reintroduce the noise the measurement eliminated. A segment earns its place by
# naming a board-varying *quantity* or the *signal* a pin carries; every other
# segment the generators emit is listed in :data:`EXCLUDED_SEGMENTS` with its
# reason, and :data:`LEXICON` and that set must together cover the harvested
# vocabulary exactly — the converse direction, which the first cut left open.
LEXICON = frozenset({
    # the quantity itself
    "WIDTH", "HEIGHT", "RADIUS", "ROTATION", "TURNS", "MADCTL", "OFFSET", "ROW", "ROWS", "COL",
    "COLS", "DETENT", "COUNTS", "COUNT", "NUM", "N", "GLITCH",
    "CAPACITY", "CURRENT", "VOLTAGE", "VDIV", "FACTOR", "CHANNEL", "UNIT",
    "HOST", "CODES",
    # a MIPI-DSI link's lane count and rate, and the porch of its timing
    "LANES", "MBPS", "HSYNC", "VSYNC", "BACK", "FRONT", "CHAN",
    # the unit it is expressed in
    "HZ", "KHZ", "FREQ", "BAUD", "MV", "MA", "MAH", "MB", "NS", "S",
    # the bus address, and the signal a pin carries
    "ADDR", "PIN", "PINS", "SDA", "SCL", "MOSI", "MISO", "CLK", "CS", "DC",
    "RST", "TX", "RX", "MDC", "MDIO", "BL", "PWR", "EN", "CHRG", "CD",
    "GDO0", "GDO2", "SW1", "SW2",
    # an I2S speaker's bit clock, word select and data out, and a codec's master clock
    # and data in
    "BCLK", "WS", "DOUT", "MCLK", "DIN",
    # the crystal a radio's frequency maths is derived from
    "XOSC",
    # identifiers a board owns outright
    "VID", "PID",
})
# COUNT, NUM and N depart from SPEC §1, which sanctioned excluding COUNT as a
# capacity word. The generators emit DUNEOS_BTN_GPIO_COUNT,
# DUNEOS_NUM_RAW_SPI_BUSES, DUNEOS_INPUT_N_AXES and DUNEOS_INPUT_N_KEYS as
# board-varying integers, so BTN_COUNT 4, NUM_LEDS 25 and AXES_COUNT 2 escaped
# for free. Measured cost of all three: zero false positives on the tracked
# tree. MAX (31) and SIZE (5) stay out — those are ceilings and buffer lengths,
# which is what SPEC §1 was actually about.

# Why each remaining harvested segment is not a concept. Shaped like WAIVERS: an
# entry that stops appearing in the vocabulary reddens, so the set cannot quietly
# outlive the generator that justified it. Counts in a reason are the measured
# false positives that segment costs on the tracked tree.
_SUBSYSTEM = ("names a device, bus or subsystem rather than a quantity; the "
              "quantity beside it (PIN, FREQ, ADDR, MV) is what fires")
_FLAG = ("boolean presence or polarity, so its value is 0 or 1 and excluded "
         "anyway; ACTIVE, LOW, HIGH and SHARED each cost zero if promoted and "
         "would detect nothing, since there is no integer behind them. A "
         "presence flag is additionally barred from exempting any literal — see "
         ":data:`PRESENCE_SEGMENTS`")
_QUALIFIER = ("says which instance of a quantity, never the quantity; the unit "
              "segment beside it (MV, MA, MAH, NS) is what fires. FILTER, EMPTY "
              "and the rest cost zero false positives if promoted, and would "
              "detect nothing either: the quantity word is already a concept")
_STRUCTURAL = "string-, path-, list- or enum-valued, never a number"
_CAPACITY = ("a ceiling or a buffer length, not board wiring — deliberately out "
             "since the first measurement (SPEC §1)")
_LETTER = ("a single-letter pin label whose quantity word is PIN; alone it "
           "matches the SX1509 register opcodes SX1509_REG_{DIR,DATA,PULLUP}_{A,B}")

EXCLUDED_SEGMENTS = {
    "DUNEOS": "the generators' own namespace prefix",
    "SYSBIN": _STRUCTURAL + "; a flash partition, the OFFSET beside it fires",
    "USERDATA": _STRUCTURAL + "; a flash partition, the OFFSET beside it fires",
    "MTD": _SUBSYSTEM + "; the flash partitions as Linux numbers them",
    "PARTS": _STRUCTURAL + "; the list of the flash partitions, copied from partitions.csv",
    "RP2350": "the chip's name, which prefixes the constants of arch/rp2350: chip facts, waived by name where the sweep finds one",
    "BOOT": _SUBSYSTEM + "; the BOOT key of an RP2350", "KEY": _SUBSYSTEM, "SHORT": _STRUCTURAL + "; a kind of press",
    "LONG": _STRUCTURAL + "; a kind of press", "DOUBLE": _STRUCTURAL + "; a kind of press",
    "MS": _CAPACITY + "; DUNEOS_BOOT_KEY_*_MS, how long a press is, a taste and not wiring",
    "ONE": _FLAG, "WAY": _FLAG + "; DUNEOS_INPUT_ONE_WAY is 1 on a board whose input only goes forward",
    "CORNER": _QUALIFIER, "WORDS": _FLAG, "LARGE": _FLAG, "POOL": _FLAG + "; DUNEOS_LARGE_POOL is 1 where the launcher gets a large heap",
    "SEG": _SUBSYSTEM, "SEGMENT": _SUBSYSTEM, "BARS": _SUBSYSTEM,
    "LEFT": _QUALIFIER + "; names a LED segment, its START and LEN beside it fire",
    "RIGHT": _QUALIFIER + "; names a LED segment, its START and LEN beside it fire",
    "REVERSE": _FLAG,
    "START": _QUALIFIER + "; promoted, it costs one false positive, LWIP_START_TIMEOUT_MS",
    "LEN": _QUALIFIER + "; a LED segment's length, its segment name beside it is what a bench correction edits",
    "A": _LETTER, "B": _LETTER,
    "A0": _LETTER, "A1": _LETTER, "A2": _LETTER,
    "ADC": _SUBSYSTEM, "BATTERY": _SUBSYSTEM, "BTN": _SUBSYSTEM,
    "CDC": _SUBSYSTEM, "CHARGER": _SUBSYSTEM, "CPU": _SUBSYSTEM,
    "DEV": _SUBSYSTEM, "DISPLAY": _SUBSYSTEM, "ENCODER": _SUBSYSTEM,
    "ETH": _SUBSYSTEM, "ETHERNET": _SUBSYSTEM, "FLASH": _SUBSYSTEM,
    "GPIOCHIP": _SUBSYSTEM, "I2C": _SUBSYSTEM, "I2C0": _SUBSYSTEM, "I2C1": _SUBSYSTEM,
    "IIO": _SUBSYSTEM,
    "INPUT": _SUBSYSTEM, "TOUCH": _SUBSYSTEM, "PMIC": _SUBSYSTEM, "INT": _QUALIFIER, "KB": _SUBSYSTEM, "KEYBOARD": _SUBSYSTEM,
    "LED": _SUBSYSTEM, "MATRIX": _SUBSYSTEM, "MTP": _SUBSYSTEM,
    "OTG": _SUBSYSTEM, "PHY": _SUBSYSTEM, "PSRAM": _SUBSYSTEM,
    "RECOVERY": _SUBSYSTEM, "SD": _SUBSYSTEM, "SPI": _SUBSYSTEM,
    "SPI1": _SUBSYSTEM, "SPIDEV": _SUBSYSTEM, "UART0": _SUBSYSTEM,
    "UART1": _SUBSYSTEM, "USB": _SUBSYSTEM, "WS2812": _SUBSYSTEM,
    "WIFI": _SUBSYSTEM, "BACKLIGHT": _SUBSYSTEM, "LEDSTRIP": _SUBSYSTEM, "LEDSTRIP0": _SUBSYSTEM,
    "LEDRING": _SUBSYSTEM, "RING": _FLAG + "; DUNEOS_LEDSTRIP<n>_RING is 1 when the strip circles the encoder",
    "STRIP": _QUALIFIER + "; DUNEOS_LEDRING_STRIP is the index of the strip that is the ring",
    "CCW": _FLAG + "; DUNEOS_LEDRING_CCW is 1 when pixel indices run against a clockwise turn",
    "THEME": _QUALIFIER + "; DUNEOS_LEDRING_THEME_* describe the theme table, which is the same on every board",
    "PALS": "the theme table's rows, derived from the theme definitions and identical on every board; a table, not a quantity",
    "DEFAULT": _QUALIFIER + "; DUNEOS_LEDRING_THEME_DEFAULT is the row of the default theme, not a board quantity",
    "COMPANION": _SUBSYSTEM, "COMPANION0": _SUBSYSTEM, "COMPANIONS": _SUBSYSTEM,
    "RADIO": _SUBSYSTEM, "NFC": _SUBSYSTEM, "AUDIO": _SUBSYSTEM,
    "CODEC": _SUBSYSTEM, "ES8311": _SUBSYSTEM, "PA": _SUBSYSTEM, "IMU": _SUBSYSTEM,
    "HOLD": _QUALIFIER + "; DUNEOS_BOARD_HOLD_LOW_PINS is the pin list, whose PINS segment fires",
    "SWITCH": _QUALIFIER + "; DISPLAY_BL_MODE_SWITCH is the backlight's mode, a 0/1 selector",
    "INVERT": _FLAG, "PULLUP": _FLAG,
    "ID": _QUALIFIER + "; DUNEOS_AUDIO_CODEC_I2C_ID names the bus, whose I2C and ADDR beside it are the facts",
    "IR": _SUBSYSTEM, "POWER": _SUBSYSTEM, "SCREEN": _SUBSYSTEM,
    "OFF": _QUALIFIER,
    "WAKE": "names the deep-sleep wake source, not a quantity; the PIN beside it "
            "is what fires",
    "DPI": _SUBSYSTEM, "DSI": _SUBSYSTEM, "MIPI": _SUBSYSTEM, "LDO": _SUBSYSTEM,
    "SDMMC": _SUBSYSTEM, "SDIO": _SUBSYSTEM, "HOSTED": _SUBSYSTEM,
    "SLOT": _QUALIFIER, "CMD": _QUALIFIER,
    "D0": _QUALIFIER, "D1": _QUALIFIER, "D2": _QUALIFIER, "D3": _QUALIFIER,
    "NATIVE": _QUALIFIER + "; DISPLAY_NATIVE_COLS and _ROWS, the COLS and ROWS beside it fire",
    "LANE": _QUALIFIER + "; DSI_LANE_MBPS, the rate is the MBPS beside it",
    "CLOCK": _QUALIFIER + "; DPI_CLOCK_HZ, the HZ beside it fires",
    "BUS": _SUBSYSTEM, "BUSES": _SUBSYSTEM,
    "ESP32": _SUBSYSTEM, "ESP32C3": _SUBSYSTEM, "ESP32P4": _SUBSYSTEM,
    "ESP32S3": _SUBSYSTEM,
    "ACTIVE": _FLAG, "HIGH": _FLAG, "LOW": _FLAG, "HAS": _FLAG,
    "HAVE": _FLAG, "ENABLED": _FLAG, "OUT": _FLAG + "; DUNEOS_ETH_CLK_OUT is 1 when the chip makes the PHY's clock", "SHARED": _FLAG, "SWAP": _FLAG,
    "XY": _FLAG,
    "DESIGN": _QUALIFIER, "EMPTY": _QUALIFIER, "FULL": _QUALIFIER,
    "TAPER": _QUALIFIER, "TERM": _QUALIFIER, "GAUGE": _QUALIFIER,
    "FILTER": _QUALIFIER, "PER": _QUALIFIER,
    "SIBLING": _QUALIFIER + "; SD_SIBLING_CS_PINS is the pin list, whose CS and PINS segments are the concepts",
    "RFSW": _QUALIFIER + "; RFSW_<band>_SW<n> is a 0/1 antenna-switch level",
    "315": _QUALIFIER, "433": _QUALIFIER, "868": _QUALIFIER, "915": _QUALIFIER,
    "IRQ": _QUALIFIER + "; the pin's PIN fires. Promoted, it costs one false "
           "positive, an ioctl number",
    "RESET": _QUALIFIER + "; the pin's PIN fires. Promoted, it costs one false "
             "positive, the I2C_RESET ioctl number",
    "ARCH": _STRUCTURAL, "BACKEND": _STRUCTURAL, "BOARD": _STRUCTURAL,
    "DIR": _STRUCTURAL, "DRIVER": _STRUCTURAL, "ELF": _STRUCTURAL,
    "INIT": _STRUCTURAL, "LIST": _STRUCTURAL, "MACHINE": _STRUCTURAL,
    "ORDER": _STRUCTURAL + "; DUNEOS_LEDSTRIP<n>_ORDER is an enum value naming a wire order (0 grb .. 5 bgr)",
    "MODE": _STRUCTURAL, "PULSE": _FLAG, "PWM": _FLAG, "MOUNT": _STRUCTURAL, "NAME": _STRUCTURAL,
    "OUTPUT": _STRUCTURAL, "RAW": _STRUCTURAL,
    "NODES": _STRUCTURAL + "; DUNEOS_SPIDEV_NODES is a brace-initialiser list",
    "SIMPLE": _STRUCTURAL, "STATUS": _STRUCTURAL, "TOPOLOGY": _STRUCTURAL,
    "TYPE": _STRUCTURAL,
    "CHIP": _STRUCTURAL, "ID": _STRUCTURAL, "IMAGE": _STRUCTURAL, "ROLE": _STRUCTURAL,
    "VERSION": _STRUCTURAL,
    "MAX": _CAPACITY, "SIZE": _CAPACITY, "BRIGHTNESS": _CAPACITY + "; DUNEOS_LEDSTRIP<n>_MAX_BRIGHTNESS is a ceiling the kernel applies, 1..255",
    "AXES": _CAPACITY + "; its only tracked bearer is INPUT_MAP_MAX_AXES",
    "KEYS": _CAPACITY + "; its only tracked bearer is INPUT_MAP_MAX_KEYS",
    "MIN": _CAPACITY + "; DUNEOS_WIFI_MIN_FREE_INTERNAL is a RAM floor the WiFi driver tests, not wiring",
    "FREE": _CAPACITY + "; only DUNEOS_WIFI_MIN_FREE_INTERNAL carries it",
    "INTERNAL": _CAPACITY + "; only DUNEOS_WIFI_MIN_FREE_INTERNAL carries it",
    "LARGEST": _CAPACITY + "; DUNEOS_WIFI_MIN_LARGEST_BLOCK is a RAM floor the WiFi driver tests, not wiring",
    "BLOCK": _CAPACITY + "; only DUNEOS_WIFI_MIN_LARGEST_BLOCK carries it",
    "GPIO": ("the pin's *signal* names it (CS, BL, CHRG, SDA); GPIO alone costs "
             "false positives on the tree — the GPIO_V2_* uAPI constants "
             "and GPIO_V2_EV_RING's capacity"),
}


# A quantity word that names no *particular* quantity. Nearly every generated
# family carries one, so intersecting on it alone made it a universal exemption
# key: a guard on any one pin exempted every other pin (9 of the 44 live guarded
# directives carry PIN). A guard must therefore share something else as well.
GENERIC_SEGMENTS = frozenset({"PIN", "PINS", "COUNT", "COUNTS", "NUM", "N"})

# A guard that only says a board owns a thing. DUNEOS_HAVE_RECOVERY_PIN is the
# measured instance: a boolean carrying the word PIN, which exempted every pin
# literal in init.c.
PRESENCE_SEGMENTS = frozenset({"HAS", "HAVE"})

# The device/bus names the generators emit, read back off the exclusion table so
# the two cannot drift. A guard must name every subsystem the literal names:
# DUNEOS_DISPLAY_CS_PIN does not stand in for SD_CS_PIN. A device word absent
# from this set is invisible to the clause — TOUCH_RST_PIN names no subsystem the
# gate knows, which is declared blind spot (g).
SUBSYSTEM_SEGMENTS = frozenset(k for k, v in EXCLUDED_SEGMENTS.items()
                               if v is _SUBSYSTEM)


def unreasoned_exclusions(excluded=None) -> tuple[str, ...]:
    table = EXCLUDED_SEGMENTS if excluded is None else excluded
    return tuple(sorted(k for k, v in table.items() if not (v or "").strip()))


SCAN_PREFIXES = ("kernel/", "arch/")
SCAN_SUFFIXES = (".c", ".h")

BOARD_CONFIG = "board_config.h"

RULE_LITERAL = "hardware-literal"
RULE_VOCABULARY = "unknown-generated-macro"
RULE_INCLUDE = "board-config-not-included"


@dataclass(frozen=True)
class Waiver:
    path: str
    macro: str
    value: str
    reason: str


# Keyed by (path, macro, value) so a waiver stops applying the moment the value
# changes. Every entry carries a reason, and :func:`stale_waivers` reddens an
# entry that no longer matches a finding — the list can only shrink by fixing
# the code, and it cannot carry dead weight.
WAIVERS = (
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_spi.c",
        "ESP32_MATRIX_DELAY_NS", "26",
        "False positive: a fact of the ESP32 chip, not of a board: the input delay of its GPIO matrix, "
        "with the margin ESP-IDF's spi_hal_cal_timing adds.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/storage/sd_card.c",
        "ID_KHZ", "400",
        "False positive: a constant of the SD specification, not of a board: the identification clock every card must accept. "
        "The board's own ceiling is DUNEOS_SD_FREQ_KHZ.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/storage/sd_card.c",
        "DEFAULT_SPEED_KHZ", "25000",
        "False positive: a constant of the SD specification, not of a board: the default speed of every card. "
        "The board's own ceiling is DUNEOS_SD_FREQ_KHZ.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/storage/sd_card.c",
        "HIGH_SPEED_KHZ", "50000",
        "False positive: a constant of the SD specification, not of a board: the high-speed function a card switches to. "
        "The board's own ceiling is DUNEOS_SD_FREQ_KHZ.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/sdio_card.c",
        "ID_KHZ", "400",
        "False positive: a constant of the SDIO specification, not of a board: the identification clock.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/sdio_card.c",
        "DEFAULT_SPEED_KHZ", "25000",
        "False positive: a constant of the SDIO specification, not of a board: the default speed of every card.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/sdio_card.c",
        "HIGH_SPEED_KHZ", "50000",
        "False positive: a constant of the SDIO specification, not of a board: the high-speed mode of a card.",
    ),
    Waiver(
        "arch/riscv32/hal/ll_sdmmc_xfer.h",
        "LL_SDMMC_SRC_KHZ", "160000",
        "False positive: a fact of the ESP32-P4, not of a board: the PLL output its SDMMC controller is fed from.",
    ),
    Waiver(
        "arch/riscv32/hal/ll_sdmmc_xfer.h",
        "LL_SDMMC_HOST_DIV", "4",
        "False positive: the driver's own choice, the same for every board: one common clock for both slots.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/storage/sd_slot_spi.c",
        "WAKE_HZ", "400000",
        "False positive: the identification clock of the SD specification, at which a card is woken; "
        "the board's own ceiling is DUNEOS_SD_FREQ_KHZ.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/input/touch_cst3530.c",
        "CST_I2C_ADDR", "0x58",
        "False positive: a fact of the Hynitron CST3530, which has this one address; a board cannot change it.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/input/touch_cst3530.c",
        "CST_OLD_ADDR", "0x1A",
        "False positive: the one address of the CST328, looked at only to name the chip in the log.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/input/touch_ft6236.c",
        "FT_I2C_ADDR", "0x38",
        "False positive: a fact of the FocalTech FT6x36, which has this one address; a board cannot change it.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/power/drv_axp202.c",
        "AXP202_I2C_ADDR", "0x35",
        "False positive: a fact of the AXP202, which has this one address; a board cannot change it.",
    ),
    Waiver(
        "arch/xtensa_esp32/hal/hal_eth.c", "RMII_HZ", "50000000",
        "the reference clock of RMII, fixed by its specification on every board",
    ),
    Waiver(
        "arch/arm_cortex_m/arm_cpu.h",
        "ARM_VECTOR_COUNT", "(16u + 52u)",
        "False positive: a fact of the RP2350 chip, not of a board: the Cortex-M33 vector table length, 16 system entries and 52 interrupts "
        "(datasheet section 3.2); the board YAML cannot change it.",
    ),
    Waiver(
        "arch/rp2350/hal/hal_info.c",
        "BOOTROM_VERSION_ADDR", "0x00000013",
        "False positive: a fact of the RP2350 chip, not of a board: the address of the boot ROM version byte "
        "(datasheet section 5.4.1); the board YAML cannot change it.",
    ),
    Waiver(
        "arch/rp2350/hal/rp2350_hal.h",
        "RP2350_GPIO_COUNT", "30",
        "False positive: a fact of the RP2350 chip, not of a board: the number of GPIO of the 60-pin package "
        "(datasheet section 9.1); the board YAML cannot change it.",
    ),
    Waiver(
        "arch/rp2350/hal/rp2350_hal.h",
        "RP2350_ROM_LOOKUP_ADDR", "0x00007dfa",
        "False positive: a fact of the RP2350 chip, not of a board: where the RISC-V boot ROM keeps its function lookup "
        "(datasheet section 5.4.1); the board YAML cannot change it.",
    ),
    Waiver(
        "arch/rp2350/hal/rp2350_hal.h",
        "RP2350_ROM_LOOKUP_ADDR", "0x00000016",
        "False positive: a fact of the RP2350 chip, not of a board: where the Arm boot ROM keeps its function lookup "
        "(datasheet section 5.4.1); the board YAML cannot change it.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/rf_tx_pack.h",
        "RF_TX_MAX_RUN_US", "32767",
        "False positive: the largest run one RMT item can carry (a 15-bit duration "
        "field), a property of the RMT item format and not of the board.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/ir/drv_subghz_rx.c",
        "TX_MAX_WORDS", "32768",
        "False positive: the transmit request limit, sized from the app's "
        "16384-sample capture buffer (two words per sample) and not a board property.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/spidev.h",
        "SPIDEV_DEFAULT_SPEED_HZ", "1000000",
        "False positive: the clock a freshly opened /dev/spidev<B>.<C> runs at "
        "until the app sets one, so it is a driver-API default rather than a "
        "board property. The board's own ceiling arrives as "
        "DUNEOS_SPIDEV_NODES' fourth field and each device sets its own rate on top.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/spidev.h",
        "SPI_CS_HIGH", "0x04",
        "False positive: a Linux spidev mode bit, copied with its value "
        "(<linux/spi/spi.h>), that reaches the lexicon only through the CS segment, "
        "which is there for DUNEOS_DISPLAY_CS_PIN and DUNEOS_SD_CS_PIN.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/spidev.h",
        "SPI_NO_CS", "0x40",
        "False positive: a Linux spidev mode bit, copied with its value "
        "(<linux/spi/spi.h>), that reaches the lexicon only through the CS segment, "
        "which is there for DUNEOS_DISPLAY_CS_PIN and DUNEOS_SD_CS_PIN.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c",
        "CDC_BOOT_BAUD", "115200",
        "False positive: the rate tcgetattr reports on /dev/ttyGS0 before a program "
        "sets one. A USB CDC line has no wire rate of its own (the host's line coding "
        "owns it, and nothing here changes it), so it is not a board property and no "
        "board.yaml key could hold it.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/input_ioctl.h",
        "INPUT_GET_SCREEN_OFF_S", "0x03",
        "False positive: an ioctl request code, the unit segment S reaches the "
        "lexicon only for DUNEOS_POWER_SCREEN_OFF_S.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/input_ioctl.h",
        "INPUT_SET_SCREEN_OFF_S", "0x04",
        "False positive: an ioctl request code, same class as "
        "INPUT_GET_SCREEN_OFF_S above.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/screen_idle.h",
        "SCREEN_IDLE_MAX_TIMEOUT_S", "86400",
        "False positive: the ceiling the INPUT_SET_SCREEN_OFF_S ioctl accepts "
        "(24 h), a policy limit and not a board value.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/pm_ioctl.h",
        "PM_SUSPEND_TIMER_MAX_S", "86400",
        "False positive: the longest wake timer PM_SUSPEND accepts (24 h), the "
        "same policy ceiling as SCREEN_IDLE_MAX_TIMEOUT_S and not a board value.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_uart.c",
        "RX_WAIT_MS", "100",
        "False positive: the bound of a read with no input, ESP-IDF's own 100 ms, a software policy and not board wiring.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_uart.c",
        "TX_ROOM_POLL_MS", "20",
        "False positive: the period of a writer's re-check, a software bound.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_uart.c",
        "RX_FULL_THRESH", "64",
        "False positive: the receive interrupt threshold, half of the 128-byte FIFO of the chip, not board wiring.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_uart.c",
        "TX_EMPTY_THRESH", "64",
        "False positive: the transmit interrupt threshold, half of the FIFO, not board wiring.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_uart.c",
        "RX_TOUT_BITS", "100",
        "False positive: the receive time-out, ESP-IDF's 10 characters of 10 bits, not board wiring.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/n_tty.h",
        "N_TTY_QSIZE", "256",
        "False positive: the length of the console terminal's one line queue, a RAM capacity of the "
        "line discipline (ADR 087) and not board wiring; no generator emits a queue length.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_uart_idf.c",
        "DEFAULT_RX_BUF_SIZE", "256",
        "False positive: the ESP-IDF ring length used when the caller passes rx_buf_size 0, a RAM capacity.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_uart.c",
        "DEFAULT_RX_BUF_SIZE", "256",
        "False positive: the ESP-IDF ring length used when the caller passes "
        "rx_buf_size 0 (hal_uart.c) — a RAM capacity, not board wiring. No "
        "generator emits a receive-buffer length; the board's UART quantities "
        "are DUNEOS_UART{i}_{TX,RX}_PIN and _BAUD.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c",
        "CDC_RX_BUF_SIZE", "512",
        "False positive: the length of the static circular buffer s_rx_buf[] "
        "and of its counting semaphore (drv_usb_cdc.c:54,190). Same class as "
        "DEFAULT_RX_BUF_SIZE above — a capacity matched through the RX segment, "
        "which the lexicon carries for the UART pins.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_usj.c",
        "RX_RING", "256",
        "False positive: the receive ring of the USB-Serial/JTAG port, a RAM capacity "
        "matched through the RX segment; no generator emits a ring length.",
    ),
    Waiver(
        "arch/xtensa_esp32s3/hal/hal_usj.c",
        "HOST_GONE_MS", "50",
        "False positive: how long a write waits for the PC to read. HOST is the USB "
        "host here, not an SPI controller, and the time is the driver's policy.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/usb/tusb/tusb_config.h",
        "CFG_TUD_CDC_RX_BUFSIZE", "64",
        "False positive: TinyUSB's name for the CDC class's receive FIFO, one full-speed "
        "bulk packet of the USB specification; no generator emits a USB buffer length.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/usb/tusb/tusb_config.h",
        "CFG_TUD_CDC_TX_BUFSIZE", "512",
        "False positive: TinyUSB's name for the CDC class's transmit FIFO, a RAM "
        "capacity matched through the TX segment.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/drivers/ir/drv_ir.c",
        "IR_TX_MAX_WORDS", "1024",
        "False positive (IR-02): the word-aligned staging buffer's length (= the "
        "HAL's 512-symbol budget, two runs per symbol), a RAM capacity matched "
        "through the TX segment. Same class as the IR_TX_MAX_* capacities above.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/lirc_ioctl.h",
        "LIRC_DUNEOS_CARRIER_MIN_HZ", "20000",
        "False positive (IR-02): the lower bound a LIRC_SET_SEND_CARRIER value "
        "is validated against — a consumer-IR protocol constant (carriers run "
        "30..60 kHz), not board wiring. The carrier an actual transmission uses "
        "comes from the .ir file at runtime. Same class as DEFAULT_SPEED_HZ "
        "above, a driver-API default matched through the HZ unit segment.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/lirc_ioctl.h",
        "LIRC_DUNEOS_CARRIER_MAX_HZ", "60000",
        "False positive (IR-02): the upper bound of the send-carrier range, the "
        "pair of LIRC_DUNEOS_CARRIER_MIN_HZ above. A protocol constant, not a "
        "board quantity; matched through the HZ unit segment.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/lirc_ioctl.h",
        "LIRC_DUNEOS_CARRIER_DEFAULT_HZ", "38000",
        "False positive (IR-02): the carrier a freshly opened /dev/lirc0 sends "
        "at until the app issues LIRC_SET_SEND_CARRIER — the NEC/SIRC 38 kHz "
        "default, a driver-API default like DEFAULT_SPEED_HZ, not board wiring. "
        "Matched through the HZ unit segment.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/mtp.h",
        "MTP_OP_GET_NUM_OBJECTS", "0x1006",
        "False positive (SD-BUSY-01): the USB-IF MTP operation code GetNumObjects, "
        "a wire-protocol constant identical on every board. It reaches the "
        "lexicon only through the NUM segment, which names a count of objects "
        "here, not a board quantity. Same class as the LIRC carrier bounds above.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/vfs/vfs_fat.c",
        "FAT_MKFS_ALLOC_UNIT", "(16u * 1024u)",
        "False positive: the cluster size FORMAT asks f_mkfs for, the 16 KiB "
        "vfs.c passed esp_vfs_fat before VFS-NATIVE-01 S4. A format policy and "
        "not a board property; the UNIT segment reaches the lexicon only for "
        "DUNEOS_BATTERY_ADC_UNIT.",
    ),
    Waiver(
        "kernel/duneos_kernel/src/vfs/vfs_fat_map.c",
        "FAT_MAX_SECTORS_PER_UNIT", "128",
        "False positive: the most sectors FatFS allows in one cluster (its own "
        "limit, from esp_vfs_fat_get_allocation_unit_size), a property of the "
        "format and not of the board. Same UNIT segment as FAT_MKFS_ALLOC_UNIT.",
    ),
    Waiver(
        "kernel/duneos_kernel/include/duneos/gpio_ioctl.h",
        "GPIO_V2_LINE_NUM_ATTRS_MAX", "10",
        "False positive (LINUX-04): the Linux gpio uAPI v2 constant, the size of the "
        "attribute arrays inside gpio_v2_line_request and gpio_v2_line_config, fixed "
        "by the ABI a ported program is built against. It reaches the lexicon only "
        "through the NUM segment, which counts attributes here, not a board quantity.",
    ),
    Waiver(
        "arch/riscv32/hal/hal_dsi_display.c",
        "TIMEOUT_CLOCK_HZ", "10000000",
        "False positive: the clock the MIPI-DSI host counts its own time limits with, as "
        "ESP-IDF sets it, for any panel. Matched through the HZ unit segment.",
    ),
    Waiver(
        "arch/riscv32/hal/hal_dsi_display.c",
        "ESCAPE_CLOCK_HZ", "18000000",
        "False positive: the slow mode of a MIPI D-PHY lane, at most 20 MHz by its standard, "
        "for any panel. Matched through the HZ unit segment.",
    ),
    Waiver(
        "arch/riscv32/hal/hal_dsi_display.c",
        "LP_RX_TIMEOUT", "0x7FFF",
        "False positive: the longest answer the MIPI-DSI host's register can wait for. RX is a "
        "direction of the link here, not a pin.",
    ),
    Waiver(
        "arch/riscv32/hal/ll_dsi_timing.h",
        "LL_DSI_REF_MIN_HZ", "5000000",
        "False positive: the ESP32-P4's D-PHY PLL, lower bound of its divided reference. A chip "
        "fact, matched through the HZ unit segment.",
    ),
    Waiver(
        "arch/riscv32/hal/ll_dsi_timing.h",
        "LL_DSI_REF_MAX_HZ", "40000000",
        "False positive: the upper bound of the same reference.",
    ),
    Waiver(
        "arch/riscv32/hal/ll_dsi_timing.h",
        "LL_DSI_PLL_NEAR_HZ", "10000",
        "False positive: how near the search for the PLL's factors has to come before it stops, "
        "an algorithm's bound.",
    ),
)

WAIVER_COUNT = 57


@dataclass(frozen=True)
class Finding:
    path: str
    line: int
    macro: str
    value: str
    rule: str
    advice: str

    @property
    def key(self) -> tuple[str, str, str]:
        return (self.path, self.macro, self.value)

    def render(self) -> str:
        where = f"{self.path}:{self.line}"
        what = self.macro if not self.value else f"{self.macro} = {self.value}"
        return f"{where}: [{self.rule}] {what} — {self.advice}"


# ---------------------------------------------------------------------------
# Index access
# ---------------------------------------------------------------------------

def _git(root: Path, *args: str) -> str:
    proc = subprocess.run(["git", "-C", str(root), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def tracked_sources(root: Path) -> dict[str, str]:
    """path -> blob text, for every tracked `.c`/`.h` under kernel/ and arch/.

    The git index, never the working tree: a gate must not depend on the state
    of one machine, and no build output is readable from here (LEG-38).
    """
    out: dict[str, str] = {}
    for line in _git(root, "ls-files", "-s", "--", *SCAN_PREFIXES).splitlines():
        meta, _, path = line.partition("\t")
        if not path.endswith(SCAN_SUFFIXES):
            continue
        sha = meta.split()[1]
        out[path] = _git(root, "cat-file", "blob", sha)
    return out


# ---------------------------------------------------------------------------
# Vocabulary harvest
# ---------------------------------------------------------------------------

_DEFINED_NAME = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(DUNEOS_[A-Za-z0-9_]*)")


def _load_bspgen(root: Path):
    path = root / "tools" / "duneos-bspgen.py"
    spec = importlib.util.spec_from_file_location("duneos_bspgen_harvest", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def macro_family(name: str) -> str:
    """A macro name with its bus/port index collapsed.

    bspgen emits indexed families — `DUNEOS_SPI{i}_HOST`, `DUNEOS_UART{i}_BAUD`
    — and how far `i` runs is a property of the board, not of the generator.
    Running the generators over the 8 tracked boards yields `DUNEOS_SPI1_*` only,
    because no tracked board declares a second raw bus, while `drv_spi.c`
    legitimately guards `DUNEOS_SPI2_HOST` and `DUNEOS_SPI3_HOST` for the board
    that will. Liveness is therefore a property of the family. The cost is that
    a guard on `DUNEOS_SPI9_HOST` would pass; a misspelt segment still fires.
    """
    return re.sub(r"\d+", "#", name)


def is_generated(name: str, vocabulary: frozenset[str]) -> bool:
    if name in vocabulary:
        return True
    return macro_family(name) in {macro_family(v) for v in vocabulary}


def harvest_vocabulary(root: Path, boards_root: Path | None = None) -> frozenset[str]:
    """Every `DUNEOS_*` macro name the generators emit, by running them.

    Not by grepping their source: `DUNEOS_SPI1_HOST`, `DUNEOS_UART1_TX_PIN` and
    five siblings are built by f-string interpolation and a grep misses them.
    Nothing is written anywhere — both generators render to a string — so the
    gitignored `board_config.h` of the working tree is never read either.
    """
    if str(root / "tools") not in sys.path:
        sys.path.insert(0, str(root / "tools"))
    import yaml
    from dbt import boardgen

    bspgen = _load_bspgen(root)
    names: set[str] = set()
    yamls = sorted((boards_root or root / "boards").glob("*/board.yaml"))
    if not yamls:
        raise RuntimeError(f"no */board.yaml under {boards_root or root / 'boards'}")
    for yaml_path in yamls:
        doc = yaml.safe_load(yaml_path.read_text(encoding="utf-8"))
        board = doc["board"]
        bspgen.validate(board, yaml_path)
        rendered = (bspgen.generate(board),
                    boardgen.generate(doc, board["name"], []))
        for text in rendered:
            for line in text.splitlines():
                match = _DEFINED_NAME.match(line)
                if match:
                    names.add(match.group(1))
    return frozenset(names)


# ---------------------------------------------------------------------------
# Lexing
# ---------------------------------------------------------------------------

_STRIP = re.compile(r"""
      (/\*.*?\*/)              # block comment
    | (//[^\n]*)               # line comment
    | ("(?:\\.|[^"\\])*")      # string literal
    | ('(?:\\.|[^'\\])*')      # char literal
""", re.DOTALL | re.VERBOSE)


def strip_noise(text: str) -> str:
    """Blank out comments and string/char literals, preserving line numbering."""
    def blank(match: re.Match) -> str:
        return "".join("\n" if ch == "\n" else " " for ch in match.group(0))
    return _STRIP.sub(blank, text)


def _logical_lines(stripped: str, raw: str):
    """(lineno, stripped text, raw text) with backslash continuations folded, so
    a multi-line #define or #if is one unit.

    Both forms travel together because they answer different questions: the
    stripped one says whether a directive is live, the raw one still carries the
    `"board_config.h"` of an #include, which stripping blanks as a string
    literal. Reading includes off the stripped text reported 20 files as not
    reaching board_config.h while every one of them includes it directly."""
    strip_lines = stripped.splitlines()
    raw_lines = raw.splitlines()
    i = 0
    while i < len(strip_lines):
        start = i
        chunk = [i]
        while strip_lines[chunk[-1]].rstrip().endswith("\\") and chunk[-1] + 1 < len(strip_lines):
            chunk.append(chunk[-1] + 1)
        i = chunk[-1] + 1

        def join(source):
            return " ".join(source[n].rstrip().rstrip("\\") for n in chunk)
        yield start + 1, join(strip_lines), join(raw_lines)


_DUNEOS_NAME = re.compile(r"(?<![A-Za-z0-9_])DUNEOS_[A-Za-z0-9_]*")
_DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_][A-Za-z0-9_]*)(.*)$")
_COND_OPEN = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef)\b(.*)$")
_COND_MID = re.compile(r"^[ \t]*#[ \t]*(elif|else)\b(.*)$")
_COND_END = re.compile(r"^[ \t]*#[ \t]*endif\b")
_INCLUDE_DIRECTIVE = re.compile(r"^[ \t]*#[ \t]*include\b")
_INCLUDE = re.compile(r"""["<]([^">]+)[">]""")
_INT_LITERAL = re.compile(r"^\(*\s*(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\s*\)*$")
# A parenthesised or arithmetic constant is still a literal: `#define BL_PIN
# (32+6)` escaped the bare-integer form. Accepting any value built only from
# integer literals, operators and parentheses costs zero extra findings on the
# tracked tree (measured), because the bit masks it now reaches are named with
# segments the lexicon excludes.
_EXPR_TOKEN = re.compile(r"""
      (?P<lit>(?:0[xX][0-9a-fA-F]+|\d+)[uUlL]*)
    | (?P<op>[()+\-*/%|&^~]|<<|>>)
    | (?P<space>\s+)
""", re.VERBOSE)
# `#define FOO(x) y` must stay a function-like macro, while `#define BL_PIN (38)`
# must not: tell them apart by whether the leading group is a parameter list.
_MACRO_PARAMS = re.compile(r"^\(\s*(|\.\.\.|[A-Za-z_]\w*(\s*,\s*[A-Za-z_]\w*)*)\s*\)")
_ENUMERATOR = re.compile(r"(?<![A-Za-z0-9_])(DUNEOS_[A-Za-z0-9_]*)")


def constant_value(value: str) -> str | None:
    """The literal a `#define` body is, or None when it is not one.

    A bare integer renders as itself, so `4` stays `4`; a constant expression
    renders as written, so `(32+6)` is reported verbatim. A body whose every
    literal is 0 or 1 is not a finding — those two are structural almost
    everywhere, which is declared blind spot (d).
    """
    bare = _INT_LITERAL.match(value)
    if bare:
        return None if bare.group(1) in ("0", "1") else bare.group(1)
    literals = []
    pos = 0
    while pos < len(value):
        token = _EXPR_TOKEN.match(value, pos)
        if token is None:
            return None  # an identifier or anything else: not a constant
        if token.group("lit"):
            literals.append(token.group("lit").rstrip("uUlL"))
        pos = token.end()
    if not literals or all(lit in ("0", "1") for lit in literals):
        return None
    return value


def is_presence_flag(name: str) -> bool:
    """`DUNEOS_HAS_SD`, `DUNEOS_HAVE_RECOVERY_PIN`: a macro that says a board
    owns a thing, never what the thing measures. Its value is 0 or 1, so it can
    stand in for no literal whatever words follow it."""
    return bool(set(name.split("_")) & PRESENCE_SEGMENTS)


def guard_exempts(stack, name: str) -> bool:
    """Whether a `DUNEOS_*` macro guarding this region makes `name`'s literal a
    declared default rather than a finding.

    One guarding macro must carry the whole quantity on its own; a union over
    the stack would let two unrelated guards combine into one. Four clauses,
    each closing an escape measured by live injection into the tracked blobs:

    1. It is not a presence flag. `#ifdef DUNEOS_HAVE_RECOVERY_PIN` is a
       boolean that happens to contain the word PIN; it exempted
       `RECOVERY_BTN_PIN` and `BOOT_SEL_PIN` alike.
    2. It carries *every* concept the literal's name carries, not merely one.
       Intersection alone made PIN a universal exemption key: 9 of the 44 live
       guarded directives carry it, so a guard on any one pin exempted every
       other pin.
    3. It shares a segment with the literal beyond :data:`GENERIC_SEGMENTS` —
       PIN, COUNT and the rest are quantity words that name no particular
       quantity. `#ifdef DUNEOS_DISPLAY_CS_PIN` therefore cannot stand in for a
       literal named only `BOOT_SEL_PIN`.
    4. It names every subsystem the literal names — subsystems being the device
       words the generators emit, read off :data:`EXCLUDED_SEGMENTS`.
       `#define SD_CS_PIN 10` under `#ifdef DUNEOS_DISPLAY_CS_PIN` shares CS and
       PIN, but SD is a subsystem the guard does not mention, so it fires.

    Clause 4 is **vacuous whenever the literal names its device with a word no
    generator emits**: `subsystems` is empty, the clause is trivially satisfied,
    and the guard need only repeat the signal word. `LCD_CS_PIN` and
    `LORA_TX_PIN` pass for that reason — declared blind spot (g), not (f),
    which is about a sibling quantity on a subsystem both names.
    """
    segments = set(name.split("_"))
    concepts = segments & LEXICON
    subsystems = segments & SUBSYSTEM_SEGMENTS
    for names in stack:
        for guard in names:
            if is_presence_flag(guard):
                continue
            guard_segments = set(guard.split("_"))
            if not concepts <= (guard_segments & LEXICON):
                continue
            if not (segments & guard_segments) - GENERIC_SEGMENTS:
                continue
            if not subsystems <= guard_segments:
                continue
            return True
    return False


@dataclass
class _Unit:
    path: str
    defines: dict[str, tuple[int, str]]
    guards: dict[str, int]
    referenced: dict[str, int]
    includes: tuple[str, ...]
    enumerators: frozenset[str]
    candidates: tuple[tuple[int, str, str], ...]


def _enumerators(text: str) -> frozenset[str]:
    """`DUNEOS_*` names appearing inside an `enum { ... }` body.

    `DUNEOS_ETH_PHY_LAN8720` is both a bspgen output value and a C enum constant
    in `eth_phy.h`, and `eth_phy.c` tests it without including
    `board_config.h`. An enum constant is not a generated macro, so the
    include-liveness rule must not claim it is.
    """
    found: set[str] = set()
    for match in re.finditer(r"\benum\b[^{;]*\{(.*?)\}", text, re.DOTALL):
        found.update(_ENUMERATOR.findall(match.group(1)))
    return frozenset(found)


def parse_unit(path: str, text: str) -> _Unit:
    body = strip_noise(text)
    defines: dict[str, tuple[int, str]] = {}
    guards: dict[str, int] = {}
    referenced: dict[str, int] = {}
    includes: list[str] = []
    candidates: list[tuple[int, str, str]] = []
    # Each stack entry is the set of DUNEOS_* names controlling the construct,
    # accumulated across its #elif branches, so the #else arm of
    # `#ifdef DUNEOS_X` counts as guarded too — that is the MAGIC-02 shape.
    stack: list[set[str]] = []

    for lineno, line, raw in _logical_lines(body, text):
        for name in _DUNEOS_NAME.findall(line):
            referenced.setdefault(name, lineno)

        if _INCLUDE_DIRECTIVE.match(line):
            target = _INCLUDE.search(raw)
            if target:
                includes.append(target.group(1))
            continue

        opened = _COND_OPEN.match(line)
        if opened:
            names = set(_DUNEOS_NAME.findall(opened.group(2)))
            for name in names:
                guards.setdefault(name, lineno)
            stack.append(names)
            continue
        mid = _COND_MID.match(line)
        if mid:
            names = set(_DUNEOS_NAME.findall(mid.group(2)))
            for name in names:
                guards.setdefault(name, lineno)
            if stack:
                stack[-1] |= names
            continue
        if _COND_END.match(line):
            if stack:
                stack.pop()
            continue

        defined = _DEFINE.match(line)
        if not defined:
            continue
        name, rest = defined.group(1), defined.group(2)
        value = rest.strip()
        defines[name] = (lineno, value)
        if _MACRO_PARAMS.match(value):
            continue  # function-like macro
        literal = constant_value(value)
        if literal is None:
            continue
        if not set(name.split("_")) & LEXICON:
            continue
        if guard_exempts(stack, name):
            continue
        candidates.append((lineno, name, literal))

    return _Unit(path=path, defines=defines, guards=guards,
                 referenced=referenced, includes=tuple(includes),
                 enumerators=_enumerators(body),
                 candidates=tuple(candidates))


# ---------------------------------------------------------------------------
# Include resolution
# ---------------------------------------------------------------------------

def _resolve(target: str, units: dict[str, _Unit]) -> list[str]:
    """Tracked paths an `#include "target"` can name. Suffix match, because the
    include path depends on CMake and is not knowable from the blob alone."""
    needle = "/" + target.lstrip("./")
    return [path for path in units if path.endswith(needle) or path == target]


def reaches_board_config(path: str, units: dict[str, _Unit]) -> bool:
    seen = set()
    queue = [path]
    while queue:
        current = queue.pop()
        if current in seen:
            continue
        seen.add(current)
        unit = units.get(current)
        if unit is None:
            continue
        for target in unit.includes:
            if target.rsplit("/", 1)[-1] == BOARD_CONFIG:
                return True
            queue.extend(_resolve(target, units))
    return False


# ---------------------------------------------------------------------------
# The gate
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class Report:
    findings: tuple[Finding, ...]
    scanned: frozenset[str]


_DECLARE_IT = ("declare it in board.yaml and emit it from bspgen, then guard "
               "the default with #ifdef on the generated macro")


def _generated_match(macro: str, vocabulary: frozenset[str]) -> str | None:
    """The generated macro that should carry `macro`, when exactly one can.

    Segment overlap alone was actively misleading: it told the reader to route
    `DEFAULT_SPEED_HZ` through `DUNEOS_I2C0_FREQ_HZ` and `ADC_FULL_SCALE_MV`
    through `DUNEOS_CHARGER_VOLTAGE_MV`, neither of which is the right macro.
    A suggestion is only made when one candidate carries *every* concept segment
    of the literal's name and no other does; `HEIGHT` resolves uniquely to
    `DUNEOS_DISPLAY_HEIGHT`, while `MV` and `HZ` name three macros each and
    therefore get the board.yaml instruction alone.
    """
    segments = set(macro.split("_")) & LEXICON
    if not segments:
        return None
    hits = [c for c in vocabulary if segments <= set(c.split("_"))]
    return hits[0] if len(hits) == 1 else None


def analyse(sources: dict[str, str], vocabulary: frozenset[str]) -> Report:
    units = {path: parse_unit(path, text) for path, text in sources.items()}
    defined_anywhere = {name for unit in units.values() for name in unit.defines}
    enum_names = {name for unit in units.values() for name in unit.enumerators}
    families = {macro_family(name) for name in vocabulary}
    findings: list[Finding] = []

    for path in sorted(units):
        unit = units[path]

        for lineno, macro, value in unit.candidates:
            suggestion = _generated_match(macro, vocabulary)
            advice = (f"route it through {suggestion} (generated by bspgen) or "
                      f"{_DECLARE_IT}" if suggestion else _DECLARE_IT)
            findings.append(Finding(path, lineno, macro, value, RULE_LITERAL,
                                    advice))

        for name, lineno in sorted(unit.guards.items(), key=lambda kv: kv[1]):
            if macro_family(name) in families or name in defined_anywhere:
                continue
            findings.append(Finding(
                path, lineno, name, "", RULE_VOCABULARY,
                "no generator emits this macro, so the guard is always false "
                f"and the fallback below it always runs — {_DECLARE_IT}"))

        generated_refs = {name: lineno for name, lineno in unit.referenced.items()
                          if macro_family(name) in families
                          and name not in enum_names}
        if generated_refs and not reaches_board_config(path, units):
            name, lineno = min(generated_refs.items(), key=lambda kv: kv[1])
            findings.append(Finding(
                path, lineno, name, "", RULE_INCLUDE,
                "this translation unit reads a bspgen macro but reaches no "
                f'{BOARD_CONFIG}, so the macro is undefined here and any '
                "literal fallback runs silently — add the include (board.yaml "
                "and bspgen already carry the value)"))

    return Report(findings=tuple(findings), scanned=frozenset(units))


def analyse_root(root: Path, vocabulary: frozenset[str]) -> Report:
    return analyse(tracked_sources(root), vocabulary)


def unwaived(findings) -> tuple[Finding, ...]:
    waived = {(w.path, w.macro, w.value) for w in WAIVERS}
    return tuple(f for f in findings if f.key not in waived)


def stale_waivers(findings, waivers=WAIVERS) -> tuple[Waiver, ...]:
    keys = {f.key for f in findings}
    return tuple(w for w in waivers if (w.path, w.macro, w.value) not in keys)


def reasonless_waivers(waivers=WAIVERS) -> tuple[Waiver, ...]:
    return tuple(w for w in waivers if not (w.reason or "").strip())


def render(findings) -> str:
    return "\n".join(f.render() for f in findings)
