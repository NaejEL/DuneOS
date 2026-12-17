"""24.12: which /dev/spidev<B>.<C> nodes a board gets, and the macros that say so.

Everything is regenerated into tmp_path from the tracked board.yaml (LEG-38):
the kernel's node table from bspgen, the app's path macros from boardgen.
"""

import importlib.util
import re
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, boardgen  # noqa: E402

CARDPUTER = "m5stack-cardputer"
TEMBED = "lilygo-t-embed-cc1101"
DEVKITC = "esp32s3-devkitc"


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_spidev", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _board(name):
    path = REPO_ROOT / "boards" / name / "board.yaml"
    return yaml.safe_load(path.read_text(encoding="utf-8"))["board"]


def _kernel_header(root, name):
    return (root / "boards" / name / "board_config.h").read_text(encoding="utf-8")


def _node_rows(header):
    block = re.search(r"#define DUNEOS_SPIDEV_NODES \\\n((?:.*\\\n)*.*)\n", header)
    assert block, "board_config.h has no DUNEOS_SPIDEV_NODES"
    return re.findall(r"\{\s*(\d+),\s*(\d+),\s*(-?\d+),\s*(\d+)u\s*\}", block.group(1))


def _app_defines(name, capabilities):
    text = boardgen.generate(_board(name), name, capabilities)
    return {m.group(1): m.group(2).strip()
            for m in re.finditer(r"^#define\s+(\w+)\s+(.*)$", text, re.M)}


def test_cardputer_has_exactly_the_display_node(regenerated_root):
    rows = _node_rows(_kernel_header(regenerated_root, CARDPUTER))
    assert rows == [("1", "0", "37", "40000000")]
    assert [n["key"] for n in board_facts.spidev_nodes(_board(CARDPUTER))] == ["display"]


def test_tembed_has_exactly_the_radio_node(regenerated_root):
    rows = _node_rows(_kernel_header(regenerated_root, TEMBED))
    assert rows == [("1", "0", "12", "40000000")]
    assert [n["key"] for n in board_facts.spidev_nodes(_board(TEMBED))] == ["lora"]


def test_devkitc_raw_bus_has_no_node(regenerated_root):
    header = _kernel_header(regenerated_root, DEVKITC)
    assert "DUNEOS_SPIDEV_NODES" not in header
    assert board_facts.spidev_nodes(_board(DEVKITC)) == []


def test_cardputer_app_macros():
    d = _app_defines(CARDPUTER, ["display"])
    assert d["DUNEOS_DISPLAY_SPI_DEV"] == '"/dev/spidev1.0"'
    assert "DUNEOS_DISPLAY_DEV_INDEX" not in d


def test_tembed_app_macros():
    radio = _app_defines(TEMBED, ["radio"])
    assert radio["DUNEOS_RADIO_SPI_DEV"] == '"/dev/spidev1.0"'
    display = _app_defines(TEMBED, ["display"])
    assert "DUNEOS_DISPLAY_DEV_INDEX" not in display
    assert "DUNEOS_DISPLAY_SPI_DEV" not in display


def test_kernel_header_never_emits_the_removed_index(regenerated_root):
    for name in (CARDPUTER, TEMBED, DEVKITC):
        assert "DUNEOS_DISPLAY_DEV_INDEX" not in _kernel_header(regenerated_root, name)


def _two_device_board(display_cs=30, lora_cs=12, bus_cs=-1):
    return {
        "name": "two-devices", "cpu": "esp32s3", "psram_size_mb": 0,
        "spi": [{"id": 2, "role": "raw", "mosi_pin": 5, "clk_pin": 7, "cs_pin": bus_cs,
                 "max_freq_hz": 8_000_000}],
        "display": {"driver": "st7789", "spi_id": 2, "cs_pin": display_cs},
        "lora": {"type": "cc1101", "spi_id": 2, "cs_pin": lora_cs},
    }


def test_rank_follows_ascending_chip_select():
    nodes = board_facts.spidev_nodes(_two_device_board(display_cs=30, lora_cs=12))
    assert [(n["key"], n["rank"], n["cs"]) for n in nodes] == [
        ("lora", 0, 12), ("display", 1, 30)]
    assert board_facts.spidev_path(_two_device_board(), "display") == "/dev/spidev1.1"
    assert board_facts.spidev_path(_two_device_board(), "lora") == "/dev/spidev1.0"
    assert all(n["max_freq_hz"] == 8_000_000 for n in nodes)


def test_a_colliding_chip_select_is_refused_naming_the_key():
    with pytest.raises(SystemExit) as err:
        board_facts.spidev_nodes(_two_device_board(display_cs=12, lora_cs=12))
    assert "lora.cs_pin=12" in str(err.value) and "display.cs_pin" in str(err.value)

    with pytest.raises(SystemExit) as err:
        BSPGEN.generate(_two_device_board(display_cs=12, lora_cs=12))
    assert "cs_pin=12" in str(err.value)


def test_a_chip_select_held_by_the_bus_itself_is_refused():
    with pytest.raises(SystemExit) as err:
        board_facts.spidev_nodes(_two_device_board(display_cs=9, bus_cs=9))
    assert "display.cs_pin=9" in str(err.value)
    assert "spi[id=2].cs_pin" in str(err.value)


def test_a_kernel_served_panel_gets_no_node():
    board = _two_device_board()
    board["psram_size_mb"] = 8
    assert [n["key"] for n in board_facts.spidev_nodes(board)] == ["lora"]
