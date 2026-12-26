"""`touch:` and `pmic:` in board.yaml: what the generators make of them and what they refuse."""

import copy
import importlib.util
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, boardgen  # noqa: E402
from dbt.input_map import InputTopologyError, reachable_intents, topology  # noqa: E402

BOARD = {
    "name": "testboard", "cpu": "esp32", "arch": "xtensa-esp32", "psram_size_mb": 4,
    "i2c": [{"id": 0, "sda_pin": 21, "scl_pin": 22}, {"id": 1, "sda_pin": 23, "scl_pin": 32}],
    "display": {"driver": "st7789", "width": 240, "height": 240, "rotation": 2,
                "spi_host": "SPI3_HOST", "mosi_pin": 19, "clk_pin": 18, "cs_pin": 5,
                "dc_pin": 27, "rst_pin": -1, "bl_pin": 12},
    "touch": {"type": "ft6236", "i2c_id": 1, "int_pin": 38},
    "pmic": {"type": "axp202", "i2c_id": 0, "irq_pin": 35},
}


def _bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _bspgen()


def _board(**changes):
    board = copy.deepcopy(BOARD)
    for key, value in changes.items():
        if value is None:
            del board[key]
        else:
            board[key] = value
    return board


def _defines(text):
    rows = (line.split(None, 2) for line in text.splitlines() if line.startswith("#define"))
    return {r[1]: r[2] if len(r) > 2 else "" for r in rows}


def test_the_sections_reach_the_kernel():
    h = _defines(BSPGEN.generate(_board()))
    assert h["DUNEOS_TOUCH_I2C_ID"] == "1" and h["DUNEOS_TOUCH_INT_PIN"] == "38"
    assert h["DUNEOS_TOUCH_SDA_PIN"] == "23" and h["DUNEOS_TOUCH_SCL_PIN"] == "32"
    assert h["DUNEOS_PMIC_IRQ_PIN"] == "35" and h["DUNEOS_INPUT_HAS_TOUCH"] == "1"
    k = BSPGEN.generate_sdkconfig_board(_board()).splitlines()
    for symbol in ("INPUT", "TOUCH", "TOUCH_FT6236", "AXP202"):
        assert f"CONFIG_DUNEOS_DRV_{symbol}=y" in k


@pytest.mark.parametrize("rotation,turns", [(2, 0), (3, 1), (0, 2), (1, 3)])
def test_the_touch_follows_the_display_rotation(rotation, turns):
    board = _board()
    board["display"]["rotation"] = rotation
    assert board_facts.touch(board)["turns"] == turns


def test_an_app_sees_the_touch_and_not_its_bus():
    h = _defines(boardgen.generate({"board": _board()}, "testboard", ["display"]))
    assert h["DUNEOS_HAVE_TOUCH"] == "1"
    assert "DUNEOS_I2C0_DEV" in h and "DUNEOS_I2C1_DEV" not in h
    plain = _defines(boardgen.generate({"board": _board(touch=None)}, "testboard", ["display"]))
    assert "DUNEOS_HAVE_TOUCH" not in plain


def test_a_finger_reaches_every_intent():
    topo = topology(_board(pmic=None))
    assert topo["keys"] == [] and topo["has_touch"] is True
    assert reachable_intents(topo) >= {"PREV", "NEXT", "VALIDATE", "BACK", "MENU", "TEXT"}
    assert "has_touch" not in topology(_board(touch=None))


def test_the_power_key_is_the_only_back_button():
    board = _board(buttons=[{"pin": 0, "intent": "BACK"}])
    with pytest.raises(InputTopologyError):
        topology(board)


@pytest.mark.parametrize("section,change", [
    ("touch", {"type": "gt911"}), ("touch", {"i2c_id": 2}), ("touch", {"int_pin": -1}),
    ("touch", {"rst_pin": -1}), ("touch", {"reset": 4}), ("pmic", {"type": "axp192"}), ("pmic", {"i2c_id": 1}),
    ("pmic", {"irq_pin": "35"}), ("pmic", {"irq_pin": True}),
])
def test_a_wrong_section_is_refused(section, change):
    board = _board()
    board[section].update(change)
    with pytest.raises(SystemExit):
        getattr(board_facts, section)(board)


def test_a_wired_reset_line_reaches_the_kernel():
    board = _board()
    assert "DUNEOS_TOUCH_RST_PIN" not in _defines(BSPGEN.generate(board))
    board["touch"].update(type="cst3530", rst_pin=17)
    assert _defines(BSPGEN.generate(board))["DUNEOS_TOUCH_RST_PIN"] == "17"


def test_touch_needs_a_display():
    with pytest.raises(SystemExit):
        board_facts.touch(_board(display=None))


def test_apps_of_an_esp32_with_psram_carry_the_cache_workaround():
    from dbt.toolchain import esp_idf
    flag = "-mfix-esp32-psram-cache-issue"
    assert flag in esp_idf.cflags({"board": _board()})
    assert flag not in esp_idf.cflags({"board": _board(psram_size_mb=0)})
    assert flag not in esp_idf.cflags({"board": _board(cpu="esp32s3", arch="xtensa-esp32s3")})
