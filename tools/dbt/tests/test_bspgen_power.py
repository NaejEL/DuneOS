"""Tests for the `power:` board key (PWR-01).

`power.screen_off_s` is the build-time default of the screen inactivity timeout.
Every fixture is written into tmp_path; nothing here reads a generated file.
"""

import importlib.util
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

DEFINE = "DUNEOS_POWER_SCREEN_OFF_S"

DISPLAY = {
    "driver": "st7789", "width": 240, "height": 135, "spi_id": 3,
    "cs_pin": 37, "dc_pin": 34, "rst_pin": 33, "bl_pin": 38, "rotation": 1,
}

BUTTONS = [{"name": "ok", "pin": 5, "intent": "validate"}]


def _board(**extra):
    board = {
        "name": "testboard",
        "cpu": "esp32s3",
        "flash_size_mb": 8,
        "uart": [{"id": 0, "tx_pin": 43, "rx_pin": 44, "default_baud": 115200}],
        "spi": [{"id": 3, "mosi_pin": 35, "clk_pin": 36, "miso_pin": -1}],
        "display": dict(DISPLAY),
        "buttons": [dict(b) for b in BUTTONS],
    }
    board.update(extra)
    return board


def _checked(tmp_path, board):
    """Round-trip through a YAML file in tmp_path, then validate it."""
    path = tmp_path / "board.yaml"
    path.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    loaded = yaml.safe_load(path.read_text(encoding="utf-8"))["board"]
    BSPGEN.validate(loaded, path)
    return loaded


def _header(tmp_path, board):
    return BSPGEN.generate(_checked(tmp_path, board))


def test_declared_value_is_emitted(tmp_path):
    header = _header(tmp_path, _board(power={"screen_off_s": 60}))
    assert f"#define {DEFINE}" in header
    line = [l for l in header.splitlines() if DEFINE in l][0]
    assert line.split()[-1] == "60"


def test_zero_is_emitted_as_zero(tmp_path):
    header = _header(tmp_path, _board(power={"screen_off_s": 0}))
    line = [l for l in header.splitlines() if DEFINE in l][0]
    assert line.split()[-1] == "0"


def test_no_power_key_emits_nothing(tmp_path):
    assert DEFINE not in _header(tmp_path, _board())


def test_zero_needs_no_display_or_input(tmp_path):
    board = _board(power={"screen_off_s": 0})
    del board["display"]
    del board["buttons"]
    _checked(tmp_path, board)


@pytest.mark.parametrize("value", [-1, -60, 86401, "60", 1.5, True, [5]])
def test_bad_value_is_refused_by_key(tmp_path, capsys, value):
    with pytest.raises(SystemExit) as exc:
        _checked(tmp_path, _board(power={"screen_off_s": value}))
    assert exc.value.code != 0
    assert "power.screen_off_s" in capsys.readouterr().err


def test_unknown_sub_key_is_refused(tmp_path, capsys):
    with pytest.raises(SystemExit) as exc:
        _checked(tmp_path, _board(power={"screen_of_s": 30}))
    assert exc.value.code != 0
    err = capsys.readouterr().err
    assert "power.screen_of_s" in err
    assert "screen_off_s" in err


def test_power_must_be_a_mapping(tmp_path, capsys):
    with pytest.raises(SystemExit):
        _checked(tmp_path, _board(power=60))
    assert "power" in capsys.readouterr().err


def test_positive_without_display_is_refused(tmp_path, capsys):
    board = _board(power={"screen_off_s": 30})
    del board["display"]
    with pytest.raises(SystemExit) as exc:
        _checked(tmp_path, board)
    assert exc.value.code != 0
    assert "power.screen_off_s" in capsys.readouterr().err


def test_positive_without_input_source_is_refused(tmp_path, capsys):
    board = _board(power={"screen_off_s": 30})
    del board["buttons"]
    with pytest.raises(SystemExit) as exc:
        _checked(tmp_path, board)
    assert exc.value.code != 0
    assert "power.screen_off_s" in capsys.readouterr().err


@pytest.mark.parametrize("source", ["keyboard_matrix", "encoder"])
def test_any_input_source_is_enough(tmp_path, source):
    board = _board(power={"screen_off_s": 30})
    del board["buttons"]
    board[source] = {"placeholder": True}
    BSPGEN.validate_power(board, tmp_path / "board.yaml")


@pytest.mark.parametrize("name", ["m5stack-cardputer", "lilygo-t-embed-cc1101"])
def test_target_boards_declare_sixty_seconds(name):
    board = yaml.safe_load(
        (REPO_ROOT / "boards" / name / "board.yaml").read_text(encoding="utf-8"))["board"]
    assert board["power"] == {"screen_off_s": 60}
