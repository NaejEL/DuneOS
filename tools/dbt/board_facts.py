"""
board_facts — the values `tools/duneos-bspgen.py` (kernel `board_config.h`) and
`tools/dbt/boardgen.py` (app `_board.h`) must agree on.

Both generators used to work these out separately and had drifted. Each keeps
its own formatting and its own policy of which macros to emit; the numbers come
from here. Standard library only: bspgen runs in the ESP-IDF Python env, where
`yaml` and the rest of `dbt` are not guaranteed.
"""

from __future__ import annotations

SPI_HOST_IDS = {"SPI2_HOST": 2, "SPI3_HOST": 3, "SPI1_HOST": 1}

DEFAULT_DISPLAY_FREQ_HZ = 20_000_000
DEFAULT_DISPLAY_BL_PIN = -1

# ST7789 MADCTL byte: rotation 0=0x00, 1=0x60 (MX+MV), 2=0xC0 (MY+MX), 3=0xA0 (MY+MV)
_MADCTL_BY_ROTATION = {0: 0x00, 1: 0x60, 2: 0xC0, 3: 0xA0}
_MADCTL_MV = 0x20


# The carousel's geometry (sdk/ui/ui_themes.c ui_icon_sizes / ui_icon_area_h):
# the launcher lays its carousel out between two bars of 8 px of glyph and twice
# the theme padding, and the focused icon is 52% of that height.
ICON_THEME_PAD = 3
ICON_BAR_GLYPH = 8
ICON_SIZE_MIN = 16
ICON_SIZE_MAX = 64


def icon_sizes_for_height(screen_h: int) -> list[int]:
    """The three pixel sizes of the carousel slots (focused, next, next-next) on a
    panel `screen_h` px high — the sizes every icon is pre-rendered at."""
    area_h = screen_h - 2 * (ICON_BAR_GLYPH + 2 * ICON_THEME_PAD)
    big = min(max(area_h * 52 // 100, 40), ICON_SIZE_MAX)
    big = (big + 4) & ~7
    return [big, (big * 5 // 8 + 2) & ~3, (big // 2 + 2) & ~3]


def icon_sizes(board: dict) -> list[int]:
    """The icon sizes a board displays, largest first; empty when it has no
    display (nothing to pre-render)."""
    disp = board.get("display")
    if not isinstance(disp, dict) or "height" not in disp:
        return []
    return icon_sizes_for_height(int(disp["height"]))


def raw_spi_buses(board: dict) -> list:
    """`role: raw` buses in declaration order — the order drv_spi registers
    them in, hence the B of /dev/spidev<B>.<C> (1-based)."""
    return [s for s in board.get("spi", []) if s.get("role") == "raw"]


def raw_spi_index(board: dict, spi_id) -> int | None:
    """The B of /dev/spidev<B>.<C> for a board `spi:` id, or None."""
    for i, bus in enumerate(raw_spi_buses(board), start=1):
        if bus.get("id") == spi_id:
            return i
    return None


def _is_pin(value) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def spidev_nodes(board: dict) -> list[dict]:
    """The /dev/spidev<B>.<C> nodes a board gets, in the order drv_spi registers them.

    A node is a device board.yaml already places on a raw bus with a chip-select:
    `lora:` and a `display:` the kernel does not drive (no PSRAM, so libst7789
    owns it from userspace). C is the device's rank on its bus by ascending CS
    GPIO. The SD card and a kernel-served panel talk to the HAL directly and get
    no node; a raw bus nothing is declared on gets none either.

    Each entry: key (the yaml section), bus (B), rank (C), cs, max_freq_hz.
    Refuses, naming the key, a CS that another device or the bus's own cs_pin
    already holds.
    """
    buses = raw_spi_buses(board)
    claims = []
    for key in ("display", "lora"):
        section = board.get(key)
        if not isinstance(section, dict) or not _is_pin(section.get("cs_pin")):
            continue
        if key == "display" and not display_in_userspace(board):
            continue
        spi_id = display_spi_id(board) if key == "display" else section.get("spi_id")
        bus = raw_spi_index(board, spi_id)
        if bus is None:
            continue
        claims.append({"key": key, "bus": bus, "cs": section["cs_pin"],
                       "max_freq_hz": int(buses[bus - 1].get("max_freq_hz", 10_000_000))})

    owner = {}
    for i, bus in enumerate(buses, start=1):
        if _is_pin(bus.get("cs_pin")):
            owner[(i, bus["cs_pin"])] = f"spi[id={bus.get('id')}].cs_pin"
    for claim in claims:
        slot = (claim["bus"], claim["cs"])
        if slot in owner:
            raise SystemExit(
                f"ERROR: {claim['key']}.cs_pin={claim['cs']} collides with "
                f"{owner[slot]} on raw SPI bus {claim['bus']}")
        owner[slot] = f"{claim['key']}.cs_pin"

    claims.sort(key=lambda c: (c["bus"], c["cs"]))
    ranks = {}
    for claim in claims:
        claim["rank"] = ranks.get(claim["bus"], 0)
        ranks[claim["bus"]] = claim["rank"] + 1
    return claims


def spidev_path(board: dict, key: str) -> str | None:
    """"/dev/spidev<B>.<C>" for the device `key` ("display" or "lora"), or None."""
    for node in spidev_nodes(board):
        if node["key"] == key:
            return f"/dev/spidev{node['bus']}.{node['rank']}"
    return None


def display_in_userspace(board: dict) -> bool:
    """A display the kernel leaves to userspace: declared, and no PSRAM for a
    kernel /dev/fb0 (ADR 058)."""
    return bool(board.get("display")) and int(board.get("psram_size_mb", 0) or 0) == 0


def display_spi_id(board: dict):
    """The SPI host id the display sits on, or None when there is no display.

    Two declaration styles are in use: `display.spi_id` (points at a `spi:`
    entry) and the legacy inline `display.spi_host` (T-Embed).
    """
    disp = board.get("display")
    if not disp:
        return None
    if "spi_id" in disp:
        return disp["spi_id"]
    return SPI_HOST_IDS.get(disp.get("spi_host", "SPI3_HOST"), 3)


def has_sd(board: dict) -> bool:
    """What the kernel does about /sd (vfs.c): `has_sd`, default True."""
    return bool(board.get("has_sd", True))


def has_battery(board: dict) -> bool:
    """A `battery:` section of any type, userspace gauges included."""
    return bool(board.get("battery"))


def has_wifi(board: dict) -> bool:
    return board.get("wifi") is True


def has_backlight(board: dict) -> bool:
    disp = board.get("display")
    return bool(disp) and display_bl_pin(disp) >= 0


def display_rotation(disp: dict) -> int:
    return int(disp.get("rotation", 0))


def display_madctl(disp: dict) -> int:
    rotation = display_rotation(disp)
    return int(disp.get("madctl", _MADCTL_BY_ROTATION.get(rotation, 0x00)))


def display_swap_xy(disp: dict) -> int:
    """MV bit set: row/column exchange, so CASET/RASET axes swap vs portrait."""
    return 1 if (display_madctl(disp) & _MADCTL_MV) else 0


def display_freq_hz(disp: dict) -> int:
    return int(disp.get("freq_hz", DEFAULT_DISPLAY_FREQ_HZ))


def display_bl_pin(disp: dict) -> int:
    return int(disp.get("bl_pin", DEFAULT_DISPLAY_BL_PIN))


# `power.wake_pin` (ADR 067): a deep-sleep wake pin must sit on an RTC GPIO, which is
# chip data. Xtensa chips only: the HAL that arms it is arch/xtensa_esp32s3's.
WAKE_PIN_KEYS = ("pin", "active_low")
RTC_WAKE_PINS = {
    "esp32s3": frozenset(range(0, 22)),
    "esp32s2": frozenset(range(0, 22)),
    "esp32": frozenset({0, 2, 4, 12, 13, 14, 15, 25, 26, 27, 32, 33, 34, 35, 36, 37, 38, 39}),
}


BACKLIGHT_MODES = ("pwm", "pulse", "switch")
BACKLIGHT_KEYS = ("mode", "active_low", "pwm_freq_hz")
DEFAULT_BACKLIGHT_MODE = "switch"
DEFAULT_BACKLIGHT_PWM_FREQ_HZ = 1000
BACKLIGHT_PWM_FREQ_MIN_HZ = 100
BACKLIGHT_PWM_FREQ_MAX_HZ = 20000


def display_backlight(disp: dict) -> dict:
    """`display.backlight` with its defaults applied: a board that declares
    nothing keeps today's behaviour, an active-high on/off line."""
    bl = disp.get("backlight") or {}
    return {
        "mode": bl.get("mode", DEFAULT_BACKLIGHT_MODE),
        "active_low": bool(bl.get("active_low", False)),
        "pwm_freq_hz": int(bl.get("pwm_freq_hz", DEFAULT_BACKLIGHT_PWM_FREQ_HZ)),
    }


def display_col_offset(disp: dict) -> int:
    return int(disp.get("col_offset", 0))


def display_row_offset(disp: dict) -> int:
    return int(disp.get("row_offset", 0))
