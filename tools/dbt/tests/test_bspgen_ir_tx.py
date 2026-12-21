"""IR-02 — the `ir.tx_pin` key: bspgen's DUNEOS_IR_TX_PIN symbol, its
validation, and the real boards' generated headers.

Board dicts are built here and regenerated into tmp_path through bspgen's own
command line, and the real board headers are regenerated into the
`regenerated_root` fixture, so nothing reads a gitignored artefact of the
working tree (LEG-38).
"""

import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BSPGEN_PATH = REPO_ROOT / "tools" / "duneos-bspgen.py"


def _load_bspgen():
    spec = importlib.util.spec_from_file_location("duneos_bspgen", BSPGEN_PATH)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _board(**extra):
    return {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8, **extra}


def _regenerate(tmp_path, board):
    src = tmp_path / "board.yaml"
    src.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    out = tmp_path / "board_config.h"
    proc = subprocess.run([sys.executable, str(BSPGEN_PATH), str(src), "--out", str(out)],
                          capture_output=True, text=True)
    header = out.read_text(encoding="utf-8") if out.exists() else ""
    return proc.returncode, proc.stderr, header


def _define_value(header, name):
    for line in header.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[0] == "#define" and parts[1] == name:
            return parts[2]
    return None


def test_tx_pin_is_emitted(tmp_path):
    rc, err, header = _regenerate(tmp_path, _board(ir={"rx_pin": 1, "tx_pin": 2}))
    assert rc == 0, err
    assert _define_value(header, "DUNEOS_IR_RX_PIN") == "1"
    assert _define_value(header, "DUNEOS_IR_TX_PIN") == "2"


def test_rx_only_board_has_no_tx_pin(tmp_path):
    rc, err, header = _regenerate(tmp_path, _board(ir={"rx_pin": 1}))
    assert rc == 0, err
    assert "DUNEOS_IR_TX_PIN" not in header


@pytest.mark.parametrize("tx", ["2", 2.0, True, -1, 49, None])
def test_a_bad_tx_pin_is_refused_by_name(tmp_path, tx):
    rc, err, _ = _regenerate(tmp_path, _board(ir={"rx_pin": 1, "tx_pin": tx}))
    assert rc != 0
    assert "ir.tx_pin" in err


def test_tx_pin_equal_to_rx_pin_is_refused():
    with pytest.raises(SystemExit):
        BSPGEN.validate(_board(ir={"rx_pin": 2, "tx_pin": 2}), Path("t.yaml"))


def test_the_t_embed_header_has_both_pins_and_the_cardputer_the_emitter_only(regenerated_root):
    def defines(name):
        text = (regenerated_root / "boards" / name / "board_config.h").read_text(
            encoding="utf-8")
        return text

    tembed = defines("lilygo-t-embed-cc1101")
    assert _define_value(tembed, "DUNEOS_IR_TX_PIN") == "2"

    cardputer = defines("m5stack-cardputer")
    assert _define_value(cardputer, "DUNEOS_IR_TX_PIN") == "44"
    assert "DUNEOS_IR_RX_PIN" not in cardputer
