"""CC1101-01 — the `radio` capability: resolution, `requires` check and the
`_board.h` block (AC5, AC6).

The T-Embed board.yaml is read from the git index (LEG-38: tracked content,
never the working tree of one machine); every other board is a dict built here.
"""

import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen, capabilities, requires  # noqa: E402

TEMBED = "lilygo-t-embed-cc1101"


@pytest.fixture(scope="module")
def tembed():
    blob = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", f":boards/{TEMBED}/board.yaml"],
        capture_output=True, check=True).stdout.decode()
    return yaml.safe_load(blob)


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _radio_board(**lora):
    return {"name": "testboard", "cpu": "esp32s3",
            "spi": [{"id": 2, "role": "raw"}],
            "lora": {"type": "cc1101", "spi_id": 2, "cs_pin": 12, **lora}}


# --- AC5: resolution and requires ------------------------------------------

def test_radio_is_a_capability():
    spec = capabilities.CAPABILITY_MAP["radio"]
    assert spec["board_key"] == ["lora", "type"]
    assert spec["sources"] == ["{sdk}/radio/lib{driver}.c"]


def test_resolve_on_tembed_gives_libcc1101(tembed):
    paths = capabilities.resolve(["radio"], tembed, REPO_ROOT / "sdk")
    assert paths == [REPO_ROOT / "sdk" / "radio" / "libcc1101.c"]


def test_board_without_lora_is_capability_missing():
    board = {"name": "x", "cpu": "esp32s3", "display": {"driver": "st7789"}}
    with pytest.raises(capabilities.CapabilityMissing, match="radio"):
        capabilities.resolve(["radio"], board, REPO_ROOT / "sdk")


def test_requires_radio_cc1101_met_on_tembed(tembed):
    assert requires.unmet({"requires": {"radio": "cc1101"}}, tembed) == []


def test_requires_radio_cc1101_unmet_on_other_chip(tembed):
    board = tembed["board"]
    other = {"board": {**board, "lora": {**board["lora"], "type": "sx1276"}}}
    assert "radio: cc1101 (board has sx1276)" in requires.unmet(
        {"requires": {"radio": "cc1101"}}, other)


def test_requires_radio_unmet_without_lora():
    assert requires.unmet({"requires": {"radio": "cc1101"}},
                          {"name": "x"}) == ["radio (board has none)"]


# --- AC6: the _board.h block -------------------------------------------------

def test_tembed_radio_block(tembed):
    d = _defines(boardgen.generate(tembed, TEMBED, ["radio"]))
    assert d["DUNEOS_RADIO_DRIVER"] == '"cc1101"'
    assert d["DUNEOS_RADIO_SPI_DEV"] == '"/dev/spidev1.0"'
    assert d["DUNEOS_RADIO_CS_PIN"] == "12"
    assert d["DUNEOS_RADIO_GDO0_PIN"] == "3"
    assert d["DUNEOS_RADIO_GDO2_PIN"] == "38"
    assert d["DUNEOS_RADIO_SW1_PIN"] == "47"
    assert d["DUNEOS_RADIO_SW2_PIN"] == "48"
    assert d["DUNEOS_RADIO_XOSC_HZ"] == "26000000"
    # LilyGO's cc1101_recv_irq example: SW1:1 SW0:1 selects 434 MHz.
    assert d["DUNEOS_RADIO_RFSW_433_SW1"] == "1"
    assert d["DUNEOS_RADIO_RFSW_433_SW2"] == "1"
    assert d["DUNEOS_RADIO_RFSW_315_SW1"] == "1"
    assert d["DUNEOS_RADIO_RFSW_315_SW2"] == "0"
    assert d["DUNEOS_RADIO_RFSW_868_SW1"] == "0"
    assert d["DUNEOS_RADIO_RFSW_868_SW2"] == "1"


def test_display_only_app_gets_no_radio_line(tembed):
    text = boardgen.generate(tembed, TEMBED, ["display"])
    assert "DUNEOS_RADIO_" not in text


def test_xosc_defaults_to_26_mhz():
    d = _defines(boardgen.generate(_radio_board(), "testboard", ["radio"]))
    assert d["DUNEOS_RADIO_XOSC_HZ"] == "26000000"
    assert not any(k.startswith("DUNEOS_RADIO_RFSW_") for k in d)


def test_xosc_out_of_range_is_refused():
    with pytest.raises(SystemExit, match="xosc_hz"):
        boardgen.generate(_radio_board(xosc_hz=40_000_000), "testboard", ["radio"])


@pytest.mark.parametrize("rf", [
    {500: [1, 1]},
    {433: [1]},
    {433: [1, 2]},
    {433: [True, False]},
    [[1, 1]],
])
def test_bad_rf_switch_is_refused(rf):
    with pytest.raises(SystemExit, match="rf_switch"):
        boardgen.generate(_radio_board(rf_switch=rf), "testboard", ["radio"])


def test_radio_not_on_a_raw_bus_emits_no_device():
    board = _radio_board()
    board["spi"] = [{"id": 2, "role": "sd"}]
    d = _defines(boardgen.generate(board, "testboard", ["radio"]))
    assert "DUNEOS_RADIO_SPI_DEV" not in d
    assert d["DUNEOS_RADIO_CS_PIN"] == "12"
