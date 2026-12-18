"""PORT-P4-03 — the MIPI-DSI `display:` block of boards/guition-jc4880p443c.

bspgen's macros and Kconfig symbols for it, boardgen's app header, its refusals,
the single rotation macro, and the unchanged output of every other board. Every
file read here is regenerated into tmp_path (LEG-38), through bspgen's own command
line.
"""

import copy
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

from dbt import board_facts, boardgen

REPO_ROOT = Path(__file__).resolve().parents[3]
BSPGEN = REPO_ROOT / "tools" / "duneos-bspgen.py"
GUITION = REPO_ROOT / "boards" / "guition-jc4880p443c" / "board.yaml"


def _board():
    return yaml.safe_load(GUITION.read_text(encoding="utf-8"))["board"]


def _run(tmp_path, board):
    src = tmp_path / "board.yaml"
    src.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    out = tmp_path / "board_config.h"
    proc = subprocess.run([sys.executable, str(BSPGEN), str(src), "--out", str(out)],
                          capture_output=True, text=True)
    header = out.read_text(encoding="utf-8") if out.exists() else ""
    frag = tmp_path / "sdkconfig.board"
    fragment = frag.read_text(encoding="utf-8") if frag.exists() else ""
    return proc, header, fragment


def _macros(header):
    out = {}
    for line in header.splitlines():
        parts = line.split(None, 2)
        if len(parts) >= 2 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip() if len(parts) > 2 else ""
    return out


def test_the_guition_block_emits_every_display_macro(regenerated_root):
    header = (regenerated_root / "boards" / "guition-jc4880p443c" / "board_config.h"
              ).read_text(encoding="utf-8")
    m = _macros(header)
    assert m["DUNEOS_HAVE_DISPLAY"] == "1"
    assert m["DUNEOS_DISPLAY_WIDTH"] == "480"
    assert m["DUNEOS_DISPLAY_HEIGHT"] == "800"
    assert (m["DUNEOS_DISPLAY_NATIVE_COLS"], m["DUNEOS_DISPLAY_NATIVE_ROWS"]) == ("480", "800")
    assert m["DUNEOS_DISPLAY_ROTATION"] == "0"
    assert m["DUNEOS_DISPLAY_DSI_LANES"] == "2"
    assert m["DUNEOS_DISPLAY_DSI_LANE_MBPS"] == "500"
    assert m["DUNEOS_DISPLAY_DPI_CLOCK_HZ"] == "34000000"
    assert [m[f"DUNEOS_DISPLAY_{k}"] for k in (
        "HSYNC_PULSE", "HSYNC_BACK", "HSYNC_FRONT",
        "VSYNC_PULSE", "VSYNC_BACK", "VSYNC_FRONT")] == ["12", "42", "42", "2", "8", "166"]
    assert m["DUNEOS_DISPLAY_RST_PIN"] == "5"
    assert (m["DUNEOS_DISPLAY_PHY_LDO_CHAN"], m["DUNEOS_DISPLAY_PHY_LDO_MV"]) == ("3", "2500")
    assert m["DUNEOS_DISPLAY_BL_PIN"] == "23"
    assert m["DUNEOS_DISPLAY_BL_MODE_PWM"] == "1"
    assert "DUNEOS_DISPLAY_SPI_HOST" not in m
    assert "DUNEOS_DISPLAY_MADCTL" not in m


def test_the_guition_kernel_gets_the_dsi_framebuffer_and_the_backlight(regenerated_root):
    frag = (regenerated_root / "boards" / "guition-jc4880p443c" / "sdkconfig.board"
            ).read_text(encoding="utf-8").splitlines()
    assert "CONFIG_DUNEOS_DRV_FB=y" in frag
    assert "CONFIG_DUNEOS_DRV_FB_DSI=y" in frag
    assert "CONFIG_DUNEOS_DRV_BACKLIGHT=y" in frag
    assert not any("ST7789" in line.upper() and line.endswith("=y") for line in frag)


def test_the_app_header_names_fb0_and_no_spi_node():
    header = boardgen.generate(_board(), "guition-jc4880p443c", ["display"])
    assert '#define DUNEOS_DISPLAY_DEV       "/dev/fb0"' in header
    assert "DUNEOS_DISPLAY_SPI_DEV" not in header
    assert "DUNEOS_DISPLAY_WIDTH     480" in header
    assert "DUNEOS_DISPLAY_HEIGHT    800" in header


def test_a_dsi_display_is_on_no_sd_spi_host():
    board = _board()
    assert board_facts.display_spi_id(board) == board_facts.DSI_NO_SPI_HOST
    board["sd_card"] = {"spi_id": None}
    assert board_facts.display_spi_id(board) != board["sd_card"]["spi_id"]


@pytest.mark.parametrize("board", ["m5stack-cardputer", "lilygo-t-embed-cc1101",
                                   "esp32s3-devkitc", "kincony-A16", "esp32p4-devkitm",
                                   "esp32c3-devkitc"])
def test_no_other_board_carries_a_dsi_macro_or_symbol(regenerated_root, board):
    d = regenerated_root / "boards" / board
    header = (d / "board_config.h").read_text(encoding="utf-8")
    frag = (d / "sdkconfig.board").read_text(encoding="utf-8")
    for needle in ("DSI", "PANEL_WIDTH", "PHY_LDO", "BUS_MIPI", "DPI_CLOCK"):
        assert needle not in header, f"{board}: {needle}"
    assert "FB_DSI" not in frag


def _refused(tmp_path, mutate, needle):
    board = _board()
    mutate(board)
    proc, _, _ = _run(tmp_path, board)
    assert proc.returncode != 0
    assert needle in proc.stderr, proc.stderr


def test_bspgen_refuses_dsi_on_a_cpu_without_a_dsi_host(tmp_path):
    _refused(tmp_path, lambda b: b.update(cpu="esp32s3", psram_type="opi",
                                          arch="xtensa"), "mipi_dsi")


@pytest.mark.parametrize("lanes", [0, 3, 4])
def test_bspgen_refuses_a_lane_count_outside_one_or_two(tmp_path, lanes):
    _refused(tmp_path, lambda b: b["display"].update(lanes=lanes), "display.lanes")


def test_bspgen_refuses_an_unknown_dsi_key_and_suggests_the_near_one(tmp_path):
    _refused(tmp_path, lambda b: b["display"].update(lane_rate_mbp=500),
             "did you mean 'display.lane_rate_mbps'")


@pytest.mark.parametrize("key", ["phy_ldo_channel", "phy_ldo_mv"])
def test_bspgen_refuses_a_missing_phy_ldo_value(tmp_path, key):
    _refused(tmp_path, lambda b: b["display"].pop(key), f"display.{key}")


def test_bspgen_refuses_a_size_that_is_not_the_panel_turned(tmp_path):
    _refused(tmp_path, lambda b: b["display"].update(width=800, height=480),
             "width x height")
    _refused(tmp_path, lambda b: b["display"].update(rotation=1), "width x height")


@pytest.mark.parametrize("rotation", [-1, 4, "1", 1.5])
def test_bspgen_refuses_a_rotation_outside_zero_to_three(tmp_path, rotation):
    _refused(tmp_path, lambda b: b["display"].update(rotation=rotation), "display.rotation")


def test_bspgen_refuses_a_width_the_fb_stride_cannot_hold(tmp_path):
    wide = board_facts.FB_MAX_WIDTH + 1
    def widen(b):
        b["display"].update(width=wide, height=480, panel_width=480, panel_height=wide,
                           rotation=1)
    _refused(tmp_path, widen, str(board_facts.FB_MAX_WIDTH))


def test_the_width_bound_is_derived_from_the_stride_type():
    assert board_facts.FB_MAX_WIDTH == 0xFFFF // 2


def test_bspgen_has_no_320_pixel_width_bound():
    text = BSPGEN.read_text(encoding="utf-8")
    assert not re.search(r"\b320\b", text)


def test_bspgen_refuses_a_dsi_display_without_psram(tmp_path):
    _refused(tmp_path, lambda b: b.pop("psram_size_mb"), "psram_size_mb")


def test_one_rotation_macro_and_the_transform_unit_is_its_only_consumer(regenerated_root):
    header = (regenerated_root / "boards" / "guition-jc4880p443c" / "board_config.h"
              ).read_text(encoding="utf-8")
    assert len(re.findall(r"^#define DUNEOS_DISPLAY_ROTATION\b", header, re.M)) == 1
    assert not re.search(r"DUNEOS_DISPLAY_(MADCTL|SWAP_XY)", header)

    consumers = []
    for path in (REPO_ROOT / "kernel" / "duneos_kernel" / "src").rglob("*.[ch]"):
        text = path.read_text(encoding="utf-8")
        if "DUNEOS_DISPLAY_ROTATION" in text:
            consumers.append(path.relative_to(REPO_ROOT).as_posix())
    # The ST7789 path (rotation is the MADCTL it programs), the /board.info text, the
    # one DSI call that hands the value to the transform unit, and the touch driver,
    # which hands it to the same unit's point transform.
    allowed = {"kernel/duneos_kernel/src/drivers/display/st7789_hw.c",
               "kernel/duneos_kernel/src/vfs.c",
               "kernel/duneos_kernel/src/drivers/display/drv_fb_dsi.c",
               "kernel/duneos_kernel/src/drivers/input/drv_touch_gt911.c"}
    assert set(consumers) <= allowed, consumers
    dsi = (REPO_ROOT / "kernel/duneos_kernel/src/drivers/display/drv_fb_dsi.c"
           ).read_text(encoding="utf-8")
    assert "fbx_geom_init(" in dsi
    assert not re.search(r"ROTATION\s*[%&|<>+*^-]", dsi)      # the value is only passed on
    assert not re.search(r"[%&|<>+*^-]\s*DUNEOS_DISPLAY_ROTATION", dsi)


def test_the_fb_size_helper_turns_the_panel_by_the_rotation():
    d = copy.deepcopy(_board()["display"])
    assert board_facts.dsi_fb_size(d) == (480, 800)
    d["rotation"] = 1
    assert board_facts.dsi_fb_size(d) == (800, 480)
    d["rotation"] = 2
    assert board_facts.dsi_fb_size(d) == (480, 800)
