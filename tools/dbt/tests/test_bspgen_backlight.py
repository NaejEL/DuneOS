"""SETTINGS-04 — the `display.backlight` board key: bspgen's macros, the Kconfig
symbol and the refusals.

Every board is regenerated into tmp_path through bspgen's own command line, so
nothing reads a gitignored artefact of the working tree (LEG-38).
"""

import copy
import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BSPGEN_PATH = REPO_ROOT / "tools" / "duneos-bspgen.py"

DISPLAY = {
    "driver": "st7789", "width": 240, "height": 135, "spi_id": 3,
    "cs_pin": 37, "dc_pin": 34, "rst_pin": 33, "bl_pin": 38, "rotation": 1,
}


def _load_bspgen():
    spec = importlib.util.spec_from_file_location("duneos_bspgen_bl", BSPGEN_PATH)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _board(backlight=None, **display_extra):
    display = copy.deepcopy(DISPLAY)
    display.update(display_extra)
    if backlight is not None:
        display["backlight"] = backlight
    return {
        "name": "testboard",
        "cpu": "esp32s3",
        "flash_size_mb": 8,
        "uart": [{"id": 0, "tx_pin": 43, "rx_pin": 44, "default_baud": 115200}],
        "spi": [{"id": 3, "mosi_pin": 35, "clk_pin": 36, "miso_pin": -1}],
        "display": display,
    }


def _run(tmp_path, source):
    out = tmp_path / "board_config.h"
    proc = subprocess.run([sys.executable, str(BSPGEN_PATH), str(source), "--out", str(out)],
                          capture_output=True, text=True)
    header = out.read_text(encoding="utf-8") if out.exists() else ""
    frag = tmp_path / "sdkconfig.board"
    fragment = frag.read_text(encoding="utf-8") if frag.exists() else ""
    return proc.returncode, proc.stderr, header, fragment


def _regenerate(tmp_path, board):
    src = tmp_path / "board.yaml"
    src.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    return _run(tmp_path, src)


def _macros(header):
    out = {}
    for line in header.splitlines():
        parts = line.split(None, 2)
        if len(parts) >= 2 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip() if len(parts) > 2 else ""
    return out


def _bl(header):
    return {k: v for k, v in _macros(header).items()
            if k.startswith("DUNEOS_DISPLAY_BL_") and k != "DUNEOS_DISPLAY_BL_PIN"}


def test_pwm_mode_emits_frequency(tmp_path):
    rc, err, header, fragment = _regenerate(
        tmp_path, _board({"mode": "pwm", "pwm_freq_hz": 2000}))
    assert rc == 0, err
    assert _bl(header) == {
        "DUNEOS_DISPLAY_BL_MODE_PWM": "1",
        "DUNEOS_DISPLAY_BL_ACTIVE_LOW": "0",
        "DUNEOS_DISPLAY_BL_PWM_FREQ_HZ": "2000",
    }
    assert "CONFIG_DUNEOS_DRV_BACKLIGHT=y" in fragment


def test_pwm_default_frequency_is_one_kilohertz(tmp_path):
    rc, err, header, _ = _regenerate(tmp_path, _board({"mode": "pwm"}))
    assert rc == 0, err
    assert _bl(header)["DUNEOS_DISPLAY_BL_PWM_FREQ_HZ"] == "1000"


def test_pulse_mode_has_no_frequency(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board({"mode": "pulse"}))
    assert rc == 0, err
    assert _bl(header) == {
        "DUNEOS_DISPLAY_BL_MODE_PULSE": "1",
        "DUNEOS_DISPLAY_BL_ACTIVE_LOW": "0",
    }
    assert "CONFIG_DUNEOS_DRV_BACKLIGHT=y" in fragment


def test_switch_mode_and_active_low(tmp_path):
    rc, err, header, _ = _regenerate(
        tmp_path, _board({"mode": "switch", "active_low": True}))
    assert rc == 0, err
    assert _bl(header) == {
        "DUNEOS_DISPLAY_BL_MODE_SWITCH": "1",
        "DUNEOS_DISPLAY_BL_ACTIVE_LOW": "1",
    }


def test_no_key_is_todays_switch_active_high(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board())
    assert rc == 0, err
    assert _bl(header) == {
        "DUNEOS_DISPLAY_BL_MODE_SWITCH": "1",
        "DUNEOS_DISPLAY_BL_ACTIVE_LOW": "0",
    }
    assert "CONFIG_DUNEOS_DRV_BACKLIGHT=y" in fragment


def test_no_bl_pin_emits_no_backlight(tmp_path):
    board = _board()
    del board["display"]["bl_pin"]
    rc, err, header, fragment = _regenerate(tmp_path, board)
    assert rc == 0, err
    assert _bl(header) == {}
    assert "CONFIG_DUNEOS_DRV_BACKLIGHT" not in fragment


def test_no_display_emits_no_backlight(tmp_path):
    board = _board()
    del board["display"]
    rc, err, header, fragment = _regenerate(tmp_path, board)
    assert rc == 0, err
    assert _bl(header) == {}
    assert "CONFIG_DUNEOS_DRV_BACKLIGHT" not in fragment


REFUSALS = [
    ("unknown_key", {"mode": "pwm", "freq": 500}, "display.backlight.freq"),
    ("unknown_key_hint", {"mode": "pwm", "pwm_freq": 500}, "pwm_freq_hz"),
    ("unknown_mode", {"mode": "analog"}, "display.backlight.mode"),
    ("non_bool_active_low", {"mode": "pwm", "active_low": "yes"},
     "display.backlight.active_low"),
    ("freq_too_low", {"mode": "pwm", "pwm_freq_hz": 99}, "display.backlight.pwm_freq_hz"),
    ("freq_too_high", {"mode": "pwm", "pwm_freq_hz": 20001},
     "display.backlight.pwm_freq_hz"),
    ("freq_not_int", {"mode": "pwm", "pwm_freq_hz": "fast"},
     "display.backlight.pwm_freq_hz"),
    ("freq_bool", {"mode": "pwm", "pwm_freq_hz": True}, "display.backlight.pwm_freq_hz"),
    ("freq_without_pwm", {"mode": "pulse", "pwm_freq_hz": 1000},
     "display.backlight.pwm_freq_hz"),
    ("freq_with_default_mode", {"pwm_freq_hz": 1000}, "display.backlight.pwm_freq_hz"),
    ("not_a_mapping", "pwm", "display.backlight"),
]


@pytest.mark.parametrize("name,backlight,needle", REFUSALS, ids=[r[0] for r in REFUSALS])
def test_bad_backlight_is_refused_by_key(tmp_path, name, backlight, needle):
    board = _board()
    board["display"]["backlight"] = backlight
    rc, err, _, _ = _regenerate(tmp_path, board)
    assert rc != 0
    assert needle in err


def test_unknown_key_carries_a_did_you_mean(tmp_path):
    rc, err, _, _ = _regenerate(tmp_path, _board({"mode": "pwm", "pwm_freq": 500}))
    assert rc != 0
    assert "did you mean 'display.backlight.pwm_freq_hz'" in err


@pytest.mark.parametrize("bl_pin", [None, -1])
def test_backlight_without_bl_pin_is_refused(tmp_path, bl_pin):
    board = _board({"mode": "pwm"})
    if bl_pin is None:
        del board["display"]["bl_pin"]
    else:
        board["display"]["bl_pin"] = bl_pin
    rc, err, _, _ = _regenerate(tmp_path, board)
    assert rc != 0
    assert "display.bl_pin" in err


@pytest.mark.parametrize("name,mode", [("m5stack-cardputer", "PWM"),
                                       ("lilygo-t-embed-cc1101", "PULSE")])
def test_target_boards_declare_their_mode(tmp_path, name, mode):
    rc, err, header, fragment = _run(tmp_path, REPO_ROOT / "boards" / name / "board.yaml")
    assert rc == 0, err
    macros = _bl(header)
    assert macros[f"DUNEOS_DISPLAY_BL_MODE_{mode}"] == "1"
    assert len([k for k in macros if "_MODE_" in k]) == 1
    assert "CONFIG_DUNEOS_DRV_BACKLIGHT=y" in fragment
