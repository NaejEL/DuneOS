"""NFC-01 — the `nfc` capability: resolution, `requires` check and the
`_board.h` block (AC4, AC5, AC6).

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
CARDPUTER = "m5stack-cardputer"


def _indexed_board(name):
    blob = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", f":boards/{name}/board.yaml"],
        capture_output=True, check=True).stdout.decode()
    return yaml.safe_load(blob)


@pytest.fixture(scope="module")
def tembed():
    return _indexed_board(TEMBED)


@pytest.fixture(scope="module")
def cardputer():
    return _indexed_board(CARDPUTER)


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _nfc_board(**rfid):
    return {"name": "testboard", "cpu": "esp32s3",
            "i2c": [{"id": 0, "sda_pin": 8, "scl_pin": 18}],
            "rfid": {"type": "pn532", "i2c_id": 0, "addr": 0x24, **rfid}}


# --- AC4: resolution ---------------------------------------------------------

def test_nfc_is_a_capability():
    spec = capabilities.CAPABILITY_MAP["nfc"]
    assert spec["board_key"] == ["rfid", "type"]
    assert spec["sources"] == ["{sdk}/nfc/lib{driver}.c"]


def test_resolve_on_tembed_gives_libpn532(tembed):
    paths = capabilities.resolve(["nfc"], tembed, REPO_ROOT / "sdk")
    assert paths == [REPO_ROOT / "sdk" / "nfc" / "libpn532.c"]
    assert paths[0].is_file()


def test_cardputer_is_capability_missing(cardputer):
    assert "rfid" not in cardputer["board"]
    with pytest.raises(capabilities.CapabilityMissing, match="nfc"):
        capabilities.resolve(["nfc"], cardputer, REPO_ROOT / "sdk")


# --- AC6: requires -----------------------------------------------------------

def test_requires_nfc_pn532_met_on_tembed(tembed):
    assert requires.unmet({"requires": {"nfc": "pn532"}}, tembed) == []


def test_requires_nfc_unmet_without_rfid():
    unmet = requires.unmet({"requires": {"nfc": "pn532"}}, {"name": "x"})
    assert len(unmet) == 1 and "nfc" in unmet[0]


def test_requires_nfc_pn532_unmet_on_other_chip(tembed):
    board = tembed["board"]
    other = {"board": {**board, "rfid": {**board["rfid"], "type": "rc522"}}}
    unmet = requires.unmet({"requires": {"nfc": "pn532"}}, other)
    assert len(unmet) == 1 and "nfc: pn532" in unmet[0]


# --- AC5: the _board.h block -------------------------------------------------

def test_tembed_nfc_block(tembed):
    d = _defines(boardgen.generate(tembed, TEMBED, ["nfc"]))
    assert d["DUNEOS_NFC_DRIVER"] == '"pn532"'
    assert d["DUNEOS_NFC_I2C_DEV"] == '"/dev/i2c-0"'
    assert d["DUNEOS_NFC_ADDR"] == "0x24"
    assert d["DUNEOS_NFC_IRQ_PIN"] == "17"
    assert d["DUNEOS_NFC_RESET_PIN"] == "45"


def test_display_only_app_gets_no_nfc_line(tembed):
    text = boardgen.generate(tembed, TEMBED, ["display"])
    assert "DUNEOS_NFC_" not in text


def test_board_without_rfid_emits_no_nfc_line(cardputer):
    text = boardgen.generate(cardputer, CARDPUTER, ["nfc"])
    assert "DUNEOS_NFC_" not in text


@pytest.mark.parametrize("addr", [0x07, 0x78, 0xFF, -1, None, "0x24", True])
def test_bad_rfid_addr_is_refused(addr):
    board = _nfc_board(addr=addr)
    if addr is None:
        del board["rfid"]["addr"]
    with pytest.raises(SystemExit, match=r"rfid\.addr"):
        boardgen.generate(board, "testboard", ["nfc"])


@pytest.mark.parametrize("addr", [0x08, 0x77])
def test_rfid_addr_bounds_are_accepted(addr):
    d = _defines(boardgen.generate(_nfc_board(addr=addr), "testboard", ["nfc"]))
    assert int(d["DUNEOS_NFC_ADDR"], 16) == addr


def test_pins_are_optional():
    d = _defines(boardgen.generate(_nfc_board(), "testboard", ["nfc"]))
    assert d["DUNEOS_NFC_ADDR"] == "0x24"
    assert "DUNEOS_NFC_IRQ_PIN" not in d
    assert "DUNEOS_NFC_RESET_PIN" not in d
