"""
board_facts — the values `tools/duneos-bspgen.py` (kernel `board_config.h`) and
`tools/dbt/boardgen.py` (app `_board.h`) must agree on.

Both generators used to work these out separately and had drifted. Each keeps
its own formatting and its own policy of which macros to emit; the numbers come
from here. Standard library only: bspgen runs in the ESP-IDF Python env, where
`yaml` and the rest of `dbt` are not guaranteed.
"""

from __future__ import annotations

import re
from pathlib import Path

_ROOT = Path(__file__).resolve().parents[2]

# board.yaml key -> its values -> the ESP-IDF choice each selects. bspgen writes the choice, and
# sdkconfig_check finds in a build directory one whose key has left the board.
SPEED_CHOICES = {
    "flash_read": {"dio": "CONFIG_ESPTOOLPY_FLASHMODE_DIO", "qio": "CONFIG_ESPTOOLPY_FLASHMODE_QIO"},
    "flash_mhz": {40: "CONFIG_ESPTOOLPY_FLASHFREQ_40M", 80: "CONFIG_ESPTOOLPY_FLASHFREQ_80M"},
    "optimize": {"debug": "CONFIG_COMPILER_OPTIMIZATION_DEBUG", "size": "CONFIG_COMPILER_OPTIMIZATION_SIZE",
                 "speed": "CONFIG_COMPILER_OPTIMIZATION_PERF"},
    "asserts": {"full": "CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_ENABLE",
                "short": "CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT",
                "off": "CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_DISABLE"},
}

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
# The short side of the screen one step of text scale (and of icon cap) takes, and the
# largest scale: sdk/ui/include/duneos/ui_text_scale.h. 1 on a 135 or 170 px panel, 2
# on a 480 px one, held either way (a 480x800 portrait has the scale of an 800x480).
TEXT_SCALE_STEP_H = 240
TEXT_SCALE_MAX = 4


def text_scale(short_side: int) -> int:
    """The integer glyph scale of the launcher path on a panel whose short side is
    `short_side` px."""
    return min(max(1, short_side // TEXT_SCALE_STEP_H), TEXT_SCALE_MAX)


def icon_sizes_for_screen(screen_w: int, screen_h: int) -> list[int]:
    """The three pixel sizes of the carousel slots (focused, next, next-next) on a
    `screen_w` x `screen_h` panel — the sizes every icon is pre-rendered at. The cap on
    the focused one grows with the text scale (of the short side), so it stays 64 px on
    a 135 or 170 px panel."""
    scale = text_scale(min(screen_w, screen_h))
    area_h = screen_h - 2 * (ICON_BAR_GLYPH * scale + 2 * ICON_THEME_PAD)
    big = min(max(area_h * 52 // 100, 40), ICON_SIZE_MAX * scale)
    big = (big + 4) & ~7
    return [big, (big * 5 // 8 + 2) & ~3, (big // 2 + 2) & ~3]


def icon_sizes(board: dict) -> list[int]:
    """The icon sizes a board displays, largest first; empty when it has no
    display (nothing to pre-render)."""
    disp = board.get("display")
    if not isinstance(disp, dict) or "height" not in disp or "width" not in disp:
        return []
    return icon_sizes_for_screen(int(disp["width"]), int(disp["height"]))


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
    entry) and the legacy inline `display.spi_host` (T-Embed). A MIPI-DSI panel
    is on no SPI bus: DSI_NO_SPI_HOST, which equals no real host id and no
    absent `sd_card.spi_id`.
    """
    disp = board.get("display")
    if not disp:
        return None
    if display_is_dsi(disp):
        return DSI_NO_SPI_HOST
    if "spi_id" in disp:
        return disp["spi_id"]
    return SPI_HOST_IDS.get(disp.get("spi_host", "SPI3_HOST"), 3)


# The GPIO of each ADC channel, per unit (ESP-IDF's soc/adc_channel.h). The ESP32-C3's ADC2 does not work.
ADC_PINS = {
    "esp32": ((36, 37, 38, 39, 32, 33, 34, 35), (4, 0, 2, 15, 13, 12, 14, 27, 25, 26)),
    "esp32s3": (tuple(range(1, 11)), tuple(range(11, 21))),
    "esp32c3": ((0, 1, 2, 3, 4),),
    "esp32p4": (tuple(range(16, 24)), tuple(range(49, 55))),
}


def adc_channels(board: dict) -> list[dict]:
    """The analogue channels a board gives to the user: its ADC battery's, and the ADC pins of its pin
    groups. Each has device (the IIO device number), unit (1-based), channel, pin and group (None for
    the battery's), in unit and channel order."""
    units = ADC_PINS.get(board.get("cpu"), ())
    found = {}
    for index, group in enumerate(pin_groups(board)):
        for pin in group["pins"]:
            for unit, pins in enumerate(units, 1):
                if pin in pins:
                    found[unit, pins.index(pin)] = (pin, index)
    batt = board.get("battery")
    if batt and batt.get("type", "adc_simple") == "adc_simple":
        unit = int(str(batt.get("adc_unit", 1))[-1])
        channel = batt.get("adc_channel", 0)
        pins = units[unit - 1] if unit <= len(units) else ()
        found[unit, channel] = (pins[channel] if channel < len(pins) else None, None)
    devices = sorted({unit for unit, _ in found})
    return [{"device": devices.index(unit), "unit": unit, "channel": channel, "pin": pin, "group": group}
            for (unit, channel), (pin, group) in sorted(found.items())]


PIN_GROUP_PULLS = ("none", "up", "down")


def pin_groups(board: dict) -> list[dict]:
    """The board's pin groups (ADR 082), in declaration order: name, idle_pull
    (0 none, 1 up, 2 down), members (the uart/i2c entries naming the group, each
    with node, section, id and pins) and pins (the members' GPIOs, first-seen
    order). The caller validates; this only reads."""
    decl = board.get("pin_groups")
    if not isinstance(decl, dict):
        return []
    groups = []
    for name, props in decl.items():
        pull = props.get("idle_pull", "none") if isinstance(props, dict) else "none"
        members = []
        for section, node_fmt, pin_keys in (
                ("uart", "uart{id}", ("tx_pin", "rx_pin")),
                ("i2c", "i2c-{id}", ("sda_pin", "scl_pin"))):
            for entry in board.get(section) or []:
                if isinstance(entry, dict) and entry.get("pin_group") == name:
                    members.append({
                        "section": section,
                        "id": entry.get("id"),
                        "node": node_fmt.format(id=entry.get("id")),
                        "pins": [entry[k] for k in pin_keys if isinstance(entry.get(k), int)],
                    })
        pins: list[int] = []
        for m in members:
            for pin in m["pins"]:
                if pin not in pins:
                    pins.append(pin)
        groups.append({
            "name": name,
            "idle_pull": PIN_GROUP_PULLS.index(pull) if pull in PIN_GROUP_PULLS else 0,
            "members": members,
            "pins": pins,
        })
    return groups


def has_sd(board: dict) -> bool:
    """What the kernel does about /sd (vfs.c): `has_sd`, default True."""
    return bool(board.get("has_sd", True))


def has_psram(board: dict) -> bool:
    """`psram_size_mb` above zero: the board's PSRAM fact, not a chip name."""
    return int(board.get("psram_size_mb", 0) or 0) > 0


def has_battery(board: dict) -> bool:
    """A `battery:` section of any type, userspace gauges included."""
    return bool(board.get("battery"))


# `wifi:` is `true` (the chip's own radio) or a mapping naming how a companion chip's radio is
# reached. The one transport so far is ESP-Hosted over SDIO, to an ESP32-C6 (PORT-P4-05).
WIFI_TRANSPORT_HOSTED_SDIO = "esp_hosted_sdio"
WIFI_TRANSPORTS = (WIFI_TRANSPORT_HOSTED_SDIO,)
WIFI_COMPANIONS = ("esp32c6",)
WIFI_HOSTED_CPUS = ("esp32p4",)
WIFI_HOSTED_SLOT = 1
WIFI_HOSTED_WIDTHS = (1, 4)
WIFI_HOSTED_FREQS_KHZ = (20000, 40000)
WIFI_HOSTED_DATA_PINS = ("d0_pin", "d1_pin", "d2_pin", "d3_pin")
WIFI_HOSTED_KEYS = (
    "transport", "companion", "slot", "width", "clk_pin", "cmd_pin", *WIFI_HOSTED_DATA_PINS,
    "reset_pin", "reset_active_high", "freq_khz",
)
# GPIO6 is the companion's C6_IO2: never driven by another block.
WIFI_HOSTED_RESERVED_PINS = (6,)

# usb.otg_port: the P4 has two full-speed PHYs, PHY 0 on GPIO24/25 and PHY 1 on GPIO26/27
# (IDF soc/esp32p4/register/hw_ver1/soc/io_mux_reg.h:167-170). Only the full-speed controller
# on PHY 0 is written.
USB_OTG_PORT_CPUS = ("esp32p4",)
USB_OTG_PORT_KEYS = ("speed", "phy")
USB_OTG_PORT_SPEED = "full"
USB_OTG_PORT_PHY = 0
USB_OTG_PORT_PHY_PINS = {0: (24, 25), 1: (26, 27)}


def wifi_hosted(board: dict):
    """The `wifi:` mapping of a board whose radio sits on a companion chip, else None."""
    wifi = board.get("wifi")
    if isinstance(wifi, dict) and wifi.get("transport") == WIFI_TRANSPORT_HOSTED_SDIO:
        return wifi
    return None


def has_wifi(board: dict) -> bool:
    return board.get("wifi") is True or wifi_hosted(board) is not None


# ---- Companion chips (PORT-P4-10) -------------------------------------------
# A `companions:` list names every chip beside the main one whose firmware DuneOS ships and
# offers to update. The catalogue (firmware/catalogue.yaml, tools/dbt/firmware.py) is the other
# half: an entry's `image` and `version` must agree with it.
COMPANION_KEYS = ("id", "chip", "role", "transport", "update", "image", "version", "max_size")
COMPANION_REQUIRED_KEYS = COMPANION_KEYS[:-1]
COMPANION_ID = r"[a-z0-9_]+"
COMPANION_ROLES = ("radio",)
COMPANION_MAX = 4
# The block of board.yaml that carries the link an entry's firmware travels over.
COMPANION_TRANSPORT_WIFI = "wifi"
COMPANION_TRANSPORTS = (COMPANION_TRANSPORT_WIFI,)
# Update backends the kernel implements. The others in the catalogue are interface only.
BACKEND_ESP_HOSTED_OTA = "esp_hosted_ota"
COMPANION_BACKENDS = (BACKEND_ESP_HOSTED_OTA,)
# What a failed update leaves behind; the numbers are duneos/companion.h COMPANION_RECOVERY_*.
RECOVERY_CLASSES = ("none", "physical", "automatic")


def companions(board: dict) -> list:
    """The `companions:` entries of a board, [] when it declares none."""
    inner = board.get("board")
    if isinstance(inner, dict):   # board.yaml as parsed keeps everything under `board:`
        board = inner
    entries = board.get("companions")
    return entries if isinstance(entries, list) else []


def has_companions(board: dict) -> bool:
    return bool(companions(board))


IMU_KEYS = ("type", "i2c_id", "addr", "axes")
IMU_TYPES = ("mpu9250",)
IMU_ADDR_RANGE = (0x08, 0x77)
IMU_AXES = ("x", "y", "z")


def imu_axes(node: dict) -> dict | None:
    """The validated `imu.axes` map as {board axis: (chip axis index, sign)}, None when absent.

    Each board axis names the chip axis it reads, with a sign: `x: "-z"` means the board's
    X is the chip's Z negated. The three must be a permutation of x/y/z.
    """
    axes = node.get("axes")
    if axes is None:
        return None
    if not isinstance(axes, dict):
        raise SystemExit(f"ERROR: imu.axes must be a mapping of x, y, z, got {axes!r}")
    unknown = sorted(str(k) for k in axes if k not in IMU_AXES)
    if unknown:
        raise SystemExit(f"ERROR: imu.axes has unknown key(s): "
                         f"{', '.join('imu.axes.' + k for k in unknown)}. Valid: x, y, z")
    out = {}
    for name in IMU_AXES:
        val = axes.get(name)
        if not (isinstance(val, str) and len(val) == 2 and val[0] in "+-"
                and val[1] in IMU_AXES):
            raise SystemExit(f"ERROR: imu.axes.{name} must be a signed chip axis "
                             f"('+x', '-y', ...), got {val!r}")
        out[name] = (IMU_AXES.index(val[1]), 1 if val[0] == "+" else -1)
    used = sorted(i for i, _ in out.values())
    if used != [0, 1, 2]:
        raise SystemExit("ERROR: imu.axes must be a permutation of x, y, z: "
                         "each chip axis is used exactly once "
                         f"(got {', '.join(f'{k}: {axes[k]}' for k in IMU_AXES)})")
    return out


def imu(board: dict) -> dict | None:
    """The validated `imu:` block, None when the board declares none.

    The block is a board fact for SDK libraries; no kernel macro derives from it.
    """
    inner = board.get("board")
    if isinstance(inner, dict):
        board = inner
    node = board.get("imu")
    if node is None:
        return None
    if not isinstance(node, dict):
        raise SystemExit(f"ERROR: imu must be a mapping with {', '.join(IMU_KEYS)}, got {node!r}")
    unknown = sorted(str(k) for k in node if k not in IMU_KEYS)
    if unknown:
        raise SystemExit(f"ERROR: imu has unknown key(s): "
                         f"{', '.join('imu.' + k for k in unknown)}. Valid: {', '.join(IMU_KEYS)}")
    if node.get("type") not in IMU_TYPES:
        raise SystemExit(f"ERROR: imu.type must be one of {', '.join(IMU_TYPES)}, "
                         f"got {node.get('type')!r}")
    ids = [b.get("id") for b in (board.get("i2c") or []) if isinstance(b, dict)]
    i2c_id = node.get("i2c_id")
    if isinstance(i2c_id, bool) or not isinstance(i2c_id, int) or i2c_id not in ids:
        raise SystemExit(f"ERROR: imu.i2c_id {i2c_id!r} is not an i2c bus this board "
                         f"declares (declared: {ids or 'none'})")
    addr = node.get("addr")
    lo, hi = IMU_ADDR_RANGE
    if isinstance(addr, bool) or not isinstance(addr, int) or not lo <= addr <= hi:
        raise SystemExit(f"ERROR: imu.addr must be a 7-bit I2C address "
                         f"{lo:#04x}..{hi:#04x}, got {addr!r}")
    imu_axes(node)
    return node


PMIC_KEYS = ("type", "i2c_id", "irq_pin")
PMIC_TYPES = ("axp202",)


def _chip_section(board: dict, name: str, keys: tuple, types: tuple, pin_key: str,
                  optional: tuple = ()) -> dict | None:
    """A section naming one I2C chip and its interrupt line, checked; None when absent."""
    node = board.get(name)
    if node is None:
        return None
    if not isinstance(node, dict) or set(node) - set(optional) != set(keys):
        raise SystemExit(f"ERROR: {name} must be a mapping of exactly {', '.join(keys)}, got {node!r}")
    if node["type"] not in types:
        raise SystemExit(f"ERROR: {name}.type must be one of {', '.join(types)}, got {node['type']!r}")
    ids = [b.get("id") for b in (board.get("i2c") or []) if isinstance(b, dict)]
    if isinstance(node["i2c_id"], bool) or node["i2c_id"] not in ids:
        raise SystemExit(f"ERROR: {name}.i2c_id {node['i2c_id']!r} is not an i2c bus this board declares")
    for key in (pin_key, *(k for k in optional if k in node)):
        pin = node[key]
        if isinstance(pin, bool) or not isinstance(pin, int) or pin < 0:
            raise SystemExit(f"ERROR: {name}.{key} must be a GPIO number, got {pin!r}")
    return node


def pmic(board: dict) -> dict | None:
    """The `pmic:` section, checked. Its driver uses the kernel's shared bus, i2c 0."""
    node = _chip_section(board, "pmic", PMIC_KEYS, PMIC_TYPES, "irq_pin")
    if node and node["i2c_id"] != 0:
        raise SystemExit("ERROR: pmic.i2c_id must be 0, the bus the kernel shares with apps")
    return node


TOUCH_KEYS = ("type", "i2c_id", "int_pin")
# Type -> the display rotation (quarter turns) at which the controller's axes are the screen's,
# as the maker mounts the glass on the panel.
TOUCH_TYPES = {"ft6236": 2, "cst3530": 0}


def touch(board: dict) -> dict | None:
    """The `touch:` section, checked, with its bus and `turns`: the quarter turns from the
    controller's axes to the screen's."""
    node = _chip_section(board, "touch", TOUCH_KEYS, tuple(TOUCH_TYPES), "int_pin", ("rst_pin",))
    if node is None:
        return None
    if not isinstance(board.get("display"), dict):
        raise SystemExit("ERROR: touch needs a display: its positions are screen pixels")
    bus = next(b for b in board["i2c"] if b["id"] == node["i2c_id"])
    return {**node, "bus": bus,
            "turns": (display_rotation(board["display"]) - TOUCH_TYPES[node["type"]]) % 4}


# Chips whose spidev takes messages of 16-bit words (CONFIG_DUNEOS_SPI_WORDS).
SPI_WORD_CPUS = frozenset({"rp2350"})

# What dbt gives the launcher at most on a chip whose apps and kernel share one large SRAM.
LARGE_POOL_BYTES = {"rp2350": 208 * 1024}


def large_pool(board: dict, wanted: int) -> int | None:
    """The heap pool of an app that asks for `heap_size_psram`: all of it with PSRAM, a bounded part of a large SRAM,
    None where the app keeps its plain heap_size."""
    if int(board.get("psram_size_mb", 0) or 0) > 0:
        return wanted
    most = LARGE_POOL_BYTES.get(board.get("cpu"))
    return min(wanted, most) if most else None


def has_backlight(board: dict) -> bool:
    disp = board.get("display")
    return bool(disp) and display_bl_pin(disp) >= 0


# ---- MIPI-DSI panels (ESP32-P4) --------------------------------------------

BUS_SPI = "spi"
BUS_MIPI_DSI = "mipi_dsi"
DISPLAY_BUSES = (BUS_SPI, BUS_MIPI_DSI)
DSI_NO_SPI_HOST = -1

# fb_info_t.stride is a uint16_t holding width * 2 (kernel/.../fb_ioctl.h).
FB_STRIDE_MAX = 65535
FB_MAX_WIDTH = FB_STRIDE_MAX // 2
ROTATION_MAX = 3

# Keys of a DSI `display:` block, besides `bus`: the shared ones (`width`, `height`,
# `rotation`, `driver`, `rst_pin`, `bl_pin`, `backlight`) and the DSI-only ones.
DSI_SHARED_KEYS = ("corner_radius", "bus", "driver", "width", "height", "rotation", "rst_pin", "bl_pin",
                   "backlight")
DSI_ONLY_KEYS = ("panel_width", "panel_height", "lanes", "lane_rate_mbps", "dpi_clock_hz",
                 "hsync_pulse_width", "hsync_back_porch", "hsync_front_porch",
                 "vsync_pulse_width", "vsync_back_porch", "vsync_front_porch",
                 "phy_ldo_channel", "phy_ldo_mv")
DSI_KEYS = DSI_SHARED_KEYS + DSI_ONLY_KEYS
DSI_LANES = (1, 2)
DSI_TIMING_KEYS = DSI_ONLY_KEYS[5:11]


def display_bus(disp: dict) -> str:
    return str(disp.get("bus", BUS_SPI))


def display_is_dsi(disp) -> bool:
    return isinstance(disp, dict) and display_bus(disp) == BUS_MIPI_DSI


def dsi_fb_size(disp: dict) -> tuple[int, int]:
    """(width, height) of /dev/fb0 for a DSI panel turned by `rotation` quarter turns."""
    pw, ph = int(disp["panel_width"]), int(disp["panel_height"])
    return (ph, pw) if display_rotation(disp) % 2 else (pw, ph)


def display_rotation(disp: dict) -> int:
    return int(disp.get("rotation", 0))


def display_madctl(disp: dict) -> int:
    rotation = display_rotation(disp)
    return int(disp.get("madctl", _MADCTL_BY_ROTATION.get(rotation, 0x00)))


def display_invert(disp: dict) -> int:
    """1 unless the board says `invert: false`: ST7789 IPS panels need INVON."""
    v = disp.get("invert", True)
    if not isinstance(v, bool):
        raise SystemExit(f"ERROR: display.invert must be true or false, got {v!r}")
    return 1 if v else 0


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


def display_corner_radius(disp: dict) -> int:
    """Pixels, 0 for a panel with square corners. The same at the four corners, so whatever the rotation."""
    r = disp.get("corner_radius", 0)
    if isinstance(r, bool) or not isinstance(r, int) or r < 0 or 2 * r > min(int(disp["width"]), int(disp["height"])):
        raise SystemExit(f"ERROR: display.corner_radius must be a number of pixels, at most half the short side, got {r!r}")
    return r


def display_col_offset(disp: dict) -> int:
    return int(disp.get("col_offset", 0))


def display_row_offset(disp: dict) -> int:
    return int(disp.get("row_offset", 0))


# ---------------------------------------------------------------------------
# The LED ring's theme palettes (LED-RING-01, ADR 081)
#
# The kernel holds one 16-entry palette per system theme, built here with the integer maths
# of lib/ledfx (led_color.c, led_gradient.c) so that no app links the colour engine to set the
# ring. tests/host/test_led_ring_policy.c compares the table this writes with lib/ledfx, entry
# for entry, for every theme: a change to either side that is not made to the other fails there.
# ---------------------------------------------------------------------------

LEDRING_LUMA_FLOOR = 40        # ledring.h: a theme colour darker than this does not show on an LED
LEDRING_STOPS_MAX = 12         # ledstrip.h LEDSTRIP_STOPS_MAX
_THEME_TABLE = Path("sdk/ui/include/duneos/ui_themes_table.h")
_THEME_HEADER = Path("sdk/ui/include/duneos/ui_themes.h")
_SRGB_TABLE = Path("lib/ledfx/led_tables.c")
_THEME_ROW = re.compile(r'UI_THEME_ROW\("([^"]+)",\s*([^)]*)\)')


def ledring_theme_rows(root: Path = _ROOT) -> list[tuple[str, list[int]]]:
    """(name, [accent, vif, cat0..cat7]) of every system theme, in table order."""
    rows = []
    for m in _THEME_ROW.finditer((root / _THEME_TABLE).read_text(encoding="utf-8")):
        v = [int(x, 0) for x in m.group(2).split(",")]
        if len(v) != 18:
            raise ValueError(f"UI_THEME_ROW {m.group(1)!r} has {len(v)} values, not 18")
        rows.append((m.group(1), [v[4], v[6]] + v[10:18]))
    if not rows:
        raise ValueError(f"no UI_THEME_ROW in {root / _THEME_TABLE}")
    return rows


def _default_theme_name(root: Path) -> str:
    m = re.search(r'#define\s+UI_THEME_DEFAULT\s+"([^"]+)"',
                  (root / _THEME_HEADER).read_text(encoding="utf-8"))
    if not m:
        raise ValueError(f"UI_THEME_DEFAULT not defined in {root / _THEME_HEADER}")
    return m.group(1)


def _srgb_to_linear16(root: Path) -> list[int]:
    text = (root / _SRGB_TABLE).read_text(encoding="utf-8")
    body = text.split("led_tab_srgb_lin16[256] = {", 1)[1].split("};", 1)[0]
    tab = [int(x) for x in re.findall(r"\d+", body)]
    if len(tab) != 256:
        raise ValueError(f"led_tab_srgb_lin16 has {len(tab)} entries, not 256")
    return tab


def _shr_round(x: int, n: int) -> int:
    return (x + (1 << (n - 1))) >> n


def _tdiv(a: int, b: int) -> int:
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def _cbrt_q16(x: int) -> int:
    if x <= 0:
        return 0
    n = x << 32
    y = 0
    for bit in range(19, -1, -1):
        cand = y | (1 << bit)
        if cand * cand * cand <= n:
            y = cand
    return y


def _to_oklab(c: tuple[int, int, int]) -> tuple[int, int, int]:
    r, g, b = c
    l = _shr_round(27015 * r + 35149 * g + 3372 * b, 16)
    m = _shr_round(13887 * r + 44610 * g + 7038 * b, 16)
    s = _shr_round(5787 * r + 18463 * g + 41286 * b, 16)
    l_, m_, s_ = _cbrt_q16(l), _cbrt_q16(m), _cbrt_q16(s)
    return (_shr_round(13792 * l_ + 52011 * m_ - 267 * s_, 16),
            _shr_round(129630 * l_ - 159160 * m_ + 29530 * s_, 16),
            _shr_round(1698 * l_ + 51300 * m_ - 52997 * s_, 16))


def _from_oklab(lab: tuple[int, int, int]) -> tuple[int, int, int]:
    big_l, a, b = lab
    l_ = big_l + _shr_round(25974 * a + 14143 * b, 16)
    m_ = big_l + _shr_round(-6918 * a - 4185 * b, 16)
    s_ = big_l + _shr_round(-5864 * a - 84639 * b, 16)
    l, m, s = (_shr_round(y * y * y, 32) for y in (l_, m_, s_))

    def clamp(v: int) -> int:
        return 0 if v < 0 else 65535 if v > 65535 else v

    return (clamp(_shr_round(267173 * l - 216774 * m + 15137 * s, 16)),
            clamp(_shr_round(-83128 * l + 171033 * m - 22369 * s, 16)),
            clamp(_shr_round(-275 * l - 46099 * m + 111910 * s, 16)))


def _lerp32(a: int, b: int, f: int) -> int:
    num = (b - a) * f
    return a + _tdiv(num + 32767 if num >= 0 else num - 32767, 65535)


def _luma(c: int) -> int:
    return (54 * ((c >> 16) & 255) + 183 * ((c >> 8) & 255) + 19 * (c & 255)) >> 8


def ledring_theme_stops(colours: list[int], maximum: int = LEDRING_STOPS_MAX) -> list[int]:
    """lib/ledstrip ledring_theme_stops: the colours an LED can show, once each, in order."""
    keep: list[int] = []
    for c in colours:
        c &= 0xFFFFFF
        if len(keep) >= maximum:
            break
        if _luma(c) < LEDRING_LUMA_FLOOR or c in keep:
            continue
        keep.append(c)
    if not keep:
        keep.append(0xFFFFFF)
    if len(keep) == 1:
        keep.append(0xFFD080 if keep[0] == 0xFFFFFF else 0xFFFFFF)
    return keep


def ledring_palette16(colours: list[int], srgb: list[int]) -> list[tuple[int, int, int]]:
    """led_palette16_from_stops(OKLab, shortest hue) of sRGB `colours` spread over 0..240."""
    n = len(colours)
    stops = [(i * 240 // (n - 1), tuple(srgb[(c >> sh) & 255] for sh in (16, 8, 0)))
             for i, c in enumerate(colours)]

    def sample(pos: int) -> tuple[int, int, int]:
        if pos < stops[0][0]:
            return stops[0][1]
        for (p0, c0), (p1, c1) in zip(stops, stops[1:]):
            if p0 <= pos < p1:
                if pos == p0:
                    return c0
                f = ((pos - p0) * 65535 + (p1 - p0) // 2) // (p1 - p0)
                if f == 0:
                    return c0
                if f == 65535:
                    return c1
                a, b = _to_oklab(c0), _to_oklab(c1)
                return _from_oklab(tuple(_lerp32(x, y, f) for x, y in zip(a, b)))
        return stops[-1][1]

    return [sample(k * 16) for k in range(16)]


def ledring_theme_palettes(root: Path = _ROOT) -> tuple[int, list[list[int]]]:
    """(index of the default theme, one row of 48 words per theme): 16 entries of R,G,B."""
    rows = ledring_theme_rows(root)
    srgb = _srgb_to_linear16(root)
    names = [name for name, _ in rows]
    default = _default_theme_name(root)
    if default not in names:
        raise ValueError(f"default theme {default!r} is not in the theme table")
    tab = [[w for entry in ledring_palette16(ledring_theme_stops(cols), srgb) for w in entry]
           for _, cols in rows]
    return names.index(default), tab


def ledring_theme_defines(root: Path = _ROOT) -> list[str]:
    """The three `board_config.h` lines of a ring board: the count of themes, the default's
    row, and the table itself (also what tests/host/Makefile hands the policy test)."""
    default, table = ledring_theme_palettes(root)
    rows = ",".join("{" + ",".join(map(str, row)) + "}" for row in table)
    return [f"#define {'DUNEOS_LEDRING_THEME_COUNT':<40} {len(table)}",
            f"#define {'DUNEOS_LEDRING_THEME_DEFAULT':<40} {default}",
            f"#define {'DUNEOS_LEDRING_THEME_PALS':<40} {{{rows}}}"]
