"""The ADC channels a board gives to the user: its ADC battery's and its pin groups' ADC pins, nothing else."""

from pathlib import Path

import yaml

from dbt import board_facts
from dbt.tests.test_bspgen_pin_groups import BSPGEN, _board

REPO_ROOT = Path(__file__).resolve().parents[3]


def _tracked(name):
    return yaml.safe_load((REPO_ROOT / "boards" / name / "board.yaml").read_text(encoding="utf-8"))["board"]


def test_the_cardputer_gives_its_battery_and_its_port():
    text = BSPGEN.generate(_tracked("m5stack-cardputer"))
    assert "#define DUNEOS_IIO_DEV_LIST(X) X(0, 1)\n" in text
    assert "#define DUNEOS_IIO_CHANNEL_LIST(X) X(0, 1, 0, 0) X(0, 1, 1, 0) X(0, 1, 9, -1)\n" in text
    assert "#define DUNEOS_IIO_SHARED_LIST(X) X(0, 1, 2)\n" in text


def test_no_other_tracked_board_gives_any():
    boards = sorted(p.parent.name for p in (REPO_ROOT / "boards").glob("*/board.yaml"))
    assert [b for b in boards if board_facts.adc_channels(_tracked(b))] == ["m5stack-cardputer"]
    assert "IIO" not in BSPGEN.generate(_tracked("lilygo-t-embed-cc1101"))


def test_a_second_unit_is_a_second_device_and_a_lone_one_is_device_zero():
    board = _board(battery={"type": "adc_simple", "adc_unit": 2, "adc_channel": 3})
    assert [(c["device"], c["unit"], c["channel"], c["pin"], c["group"]) for c in board_facts.adc_channels(board)] \
        == [(0, 1, 0, 1, 0), (0, 1, 1, 2, 0), (1, 2, 3, 14, None)]
    alone = {"cpu": "esp32", "battery": {"adc_unit": "ADC_UNIT_2", "adc_channel": 0}}
    assert [(c["device"], c["unit"], c["pin"]) for c in board_facts.adc_channels(alone)] == [(0, 2, 4)]


def test_a_port_with_no_adc_pin_gives_none():
    board = _board()
    board["uart"][0].update(tx_pin=40, rx_pin=41)
    board["i2c"][0].update(sda_pin=40, scl_pin=41)
    assert board_facts.adc_channels(board) == []
    assert "IIO" not in BSPGEN.generate(board)
