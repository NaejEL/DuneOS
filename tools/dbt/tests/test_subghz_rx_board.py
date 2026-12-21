"""SUBGHZ-03 — the `lora.gdo2_pin` board key: bspgen's kernel symbols for
/dev/lirc1 and boardgen's app-side capture node.

Both real boards are regenerated into tmp_path (`regenerated_root`); the
synthetic boards are built here, so nothing reads a gitignored artefact of the
working tree (LEG-38).
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BSPGEN_PATH = REPO_ROOT / "tools" / "duneos-bspgen.py"
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen  # noqa: E402

TEMBED = "lilygo-t-embed-cc1101"
CARDPUTER = "m5stack-cardputer"
OPTION = "CONFIG_DUNEOS_DRV_SUBGHZ_RX=y"
PIN_MACRO = "DUNEOS_RADIO_RX_PIN"
HAVE_MACRO = "DUNEOS_HAVE_RADIO_RX"
DRIVER_SOURCE = "kernel/duneos_kernel/src/drivers/ir/drv_subghz_rx.c"


def _define_value(header, name):
    for line in header.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[0] == "#define" and parts[1] == name:
            return parts[2]
    return None


def _board(**lora):
    return {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8,
            "lora": {"type": "cc1101", "spi_id": 2, "cs_pin": 12, **lora}}


def _regenerate(tmp_path, board):
    src = tmp_path / "board.yaml"
    src.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    out = tmp_path / "board_config.h"
    proc = subprocess.run([sys.executable, str(BSPGEN_PATH), str(src), "--out", str(out)],
                          capture_output=True, text=True)
    header = out.read_text(encoding="utf-8") if out.exists() else ""
    frag = tmp_path / "sdkconfig.board"
    fragment = frag.read_text(encoding="utf-8") if frag.exists() else ""
    return proc.returncode, proc.stderr, header, fragment


def _generated(regenerated_root, board):
    folder = regenerated_root / "boards" / board
    return ((folder / "board_config.h").read_text(encoding="utf-8"),
            (folder / "sdkconfig.board").read_text(encoding="utf-8"))


def test_the_tembed_gets_the_node_and_the_pin(regenerated_root):
    header, fragment = _generated(regenerated_root, TEMBED)
    assert _define_value(header, PIN_MACRO) == "38"
    assert _define_value(header, HAVE_MACRO) == "1"
    assert OPTION in fragment.splitlines()


def test_the_cardputer_gets_neither(regenerated_root):
    header, fragment = _generated(regenerated_root, CARDPUTER)
    assert PIN_MACRO not in header
    assert HAVE_MACRO not in header
    assert "CONFIG_DUNEOS_DRV_SUBGHZ_RX" not in fragment


def test_a_radio_without_gdo2_gets_no_driver(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board())
    assert rc == 0, err
    assert PIN_MACRO not in header
    assert "CONFIG_DUNEOS_DRV_SUBGHZ_RX" not in fragment


def test_a_radio_with_gdo2_gets_the_driver(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board(gdo2_pin=9))
    assert rc == 0, err
    assert _define_value(header, PIN_MACRO) == "9"
    assert OPTION in fragment.splitlines()


@pytest.mark.parametrize("pin", ["38", 38.0, True, -1, 49, None])
def test_a_bad_gdo2_pin_is_refused_by_name(tmp_path, pin):
    rc, err, _, _ = _regenerate(tmp_path, _board(gdo2_pin=pin))
    assert rc != 0
    assert "lora.gdo2_pin" in err


def _boardgen_text(board):
    lines = []
    boardgen._radio_block(board, lines)
    return "\n".join(lines)


def test_boardgen_names_the_capture_node_only_with_gdo2():
    with_pin = _boardgen_text(_board(gdo2_pin=38))
    assert f'DUNEOS_RADIO_RX_DEV     "{boardgen.RADIO_CAPTURE_NODE}"' in with_pin
    assert "DUNEOS_RADIO_GDO2_PIN" in with_pin
    assert "DUNEOS_RADIO_RX_DEV" not in _boardgen_text(_board())


def test_the_capture_node_is_the_one_the_driver_registers():
    text = (REPO_ROOT / DRIVER_SOURCE).read_text(encoding="utf-8")
    match = re.search(r'\.name\s*=\s*"([^"]+)"', text)
    assert match, "the driver registers no literal name"
    assert boardgen.RADIO_CAPTURE_NODE == f"/dev/{match.group(1)}"


TX_MACRO = "DUNEOS_RADIO_TX_PIN"


def test_the_tembed_names_the_transmit_pin(regenerated_root):
    header, _ = _generated(regenerated_root, TEMBED)
    assert _define_value(header, TX_MACRO) == "3"


def test_the_cardputer_has_no_transmit_pin(regenerated_root):
    header, _ = _generated(regenerated_root, CARDPUTER)
    assert TX_MACRO not in header


def test_a_radio_with_both_data_pins_gets_the_transmit_macro(tmp_path):
    rc, err, header, _ = _regenerate(tmp_path, _board(gdo2_pin=9, gdo0_pin=8))
    assert rc == 0, err
    assert _define_value(header, TX_MACRO) == "8"


def test_a_radio_without_gdo0_is_receive_only(tmp_path):
    rc, err, header, _ = _regenerate(tmp_path, _board(gdo2_pin=9))
    assert rc == 0, err
    assert TX_MACRO not in header


@pytest.mark.parametrize("pin", ["3", 3.0, True, -1, 49, 9])
def test_a_bad_gdo0_pin_is_refused_by_name(tmp_path, pin):
    rc, err, _, _ = _regenerate(tmp_path, _board(gdo2_pin=9, gdo0_pin=pin))
    assert rc != 0
    assert "lora.gdo0_pin" in err
