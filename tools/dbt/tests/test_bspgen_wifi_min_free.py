"""board.yaml `wifi_min_free_internal` is the per-board free-RAM floor of duneos_wifi_init():
bspgen writes it into board_config.h as DUNEOS_WIFI_MIN_FREE_INTERNAL, a board that omits it
emits nothing (the driver keeps its own default), and a bad value is refused by name."""

import importlib.util
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

BOARD = {
    "name": "testboard",
    "cpu": "esp32s3",
    "flash_size_mb": 8,
    "wifi": True,
    "uart": [{"id": 0, "tx_pin": 43, "rx_pin": 44, "default_baud": 115200}],
}


def _with(**extra):
    board = dict(BOARD)
    board.update(extra)
    return board


def test_a_declared_floor_reaches_board_config():
    header = BSPGEN.generate(_with(wifi_min_free_internal=44144))
    assert "#define DUNEOS_WIFI_MIN_FREE_INTERNAL" in header
    assert "44144" in header.split("DUNEOS_WIFI_MIN_FREE_INTERNAL")[1].splitlines()[0]


def test_no_key_emits_no_define():
    assert "DUNEOS_WIFI_MIN_FREE_INTERNAL" not in BSPGEN.generate(dict(BOARD))


@pytest.mark.parametrize("value", [0, -4, "44144", True, 1.5])
def test_a_bad_value_is_refused(value):
    with pytest.raises(SystemExit):
        BSPGEN.validate_wifi_min_free_internal(_with(wifi_min_free_internal=value), Path("b.yaml"))


def test_a_floor_without_a_radio_is_refused():
    board = _with(wifi_min_free_internal=44144)
    board["wifi"] = False
    with pytest.raises(SystemExit):
        BSPGEN.validate_wifi_min_free_internal(board, Path("b.yaml"))


def test_the_key_is_a_known_board_key():
    assert "wifi_min_free_internal" in BSPGEN.KNOWN_BOARD_KEYS
