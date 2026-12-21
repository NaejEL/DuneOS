"""IR-01 — the `ir:` board key: bspgen's kernel symbols and their validation.

Board dicts are built here and regenerated into tmp_path through bspgen's own
command line, so nothing reads a gitignored artefact of the working tree
(LEG-38).
"""

import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BSPGEN_PATH = REPO_ROOT / "tools" / "duneos-bspgen.py"

SYMBOLS = ("CONFIG_DUNEOS_DRV_IR=y", "DUNEOS_HAVE_IR", "DUNEOS_IR_RX_PIN")


def _load_bspgen():
    spec = importlib.util.spec_from_file_location("duneos_bspgen", BSPGEN_PATH)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _board(**extra):
    return {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8, **extra}


def _regenerate(tmp_path, board):
    """Run bspgen on `board` into tmp_path; (returncode, stderr, header, fragment)."""
    src = tmp_path / "board.yaml"
    src.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    out = tmp_path / "board_config.h"
    proc = subprocess.run([sys.executable, str(BSPGEN_PATH), str(src), "--out", str(out)],
                          capture_output=True, text=True)
    header = out.read_text(encoding="utf-8") if out.exists() else ""
    frag_path = tmp_path / "sdkconfig.board"
    fragment = frag_path.read_text(encoding="utf-8") if frag_path.exists() else ""
    return proc.returncode, proc.stderr, header, fragment


def _define_value(header, name):
    for line in header.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[0] == "#define" and parts[1] == name:
            return parts[2]
    return None


def test_a_board_with_ir_gets_the_driver_and_the_pin(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board(ir={"rx_pin": 1}))
    assert rc == 0, err
    assert "CONFIG_DUNEOS_DRV_IR=y" in fragment.splitlines()
    assert _define_value(header, "DUNEOS_HAVE_IR") == "1"
    assert _define_value(header, "DUNEOS_IR_RX_PIN") == "1"
    assert _define_value(header, "DUNEOS_IR_ACTIVE_LOW") == "1"


def test_a_board_without_ir_gets_none_of_it(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board())
    assert rc == 0, err
    for symbol in SYMBOLS:
        assert symbol not in header
        assert symbol not in fragment


def test_active_low_false_is_emitted_as_zero(tmp_path):
    rc, err, header, _ = _regenerate(tmp_path, _board(ir={"rx_pin": 7, "active_low": False}))
    assert rc == 0, err
    assert _define_value(header, "DUNEOS_IR_RX_PIN") == "7"
    assert _define_value(header, "DUNEOS_IR_ACTIVE_LOW") == "0"


@pytest.mark.parametrize("ir", [{}, {"rx_pin": "1"}, {"rx_pin": 1.0}, {"rx_pin": True},
                                {"rx_pin": -1}, {"rx_pin": 49}, {"rx_pin": None}])
def test_a_bad_rx_pin_is_refused_by_name(tmp_path, ir):
    rc, err, _, _ = _regenerate(tmp_path, _board(ir=ir))
    assert rc != 0
    assert "ir.rx_pin" in err


@pytest.mark.parametrize("value", ["yes", 1, None])
def test_a_non_boolean_active_low_is_refused(value):
    with pytest.raises(SystemExit):
        BSPGEN.validate(_board(ir={"rx_pin": 1, "active_low": value}), Path("t.yaml"))


def test_a_bare_ir_key_is_refused():
    with pytest.raises(SystemExit):
        BSPGEN.validate(_board(ir=None), Path("t.yaml"))


def test_the_t_embed_declares_both_pins_and_the_cardputer_its_emitter_only():
    def board(name):
        text = (REPO_ROOT / "boards" / name / "board.yaml").read_text(encoding="utf-8")
        return yaml.safe_load(text)["board"]

    assert board("lilygo-t-embed-cc1101")["ir"] == {"rx_pin": 1, "tx_pin": 2}
    assert board("m5stack-cardputer")["ir"] == {"tx_pin": 44}
