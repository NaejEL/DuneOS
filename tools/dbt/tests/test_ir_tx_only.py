"""IR-03 S3 — a board may declare an emitter without a receiver, and apps can
ask for either side.

Board dicts are built here and regenerated into tmp_path through bspgen's own
command line; real manifests are read from the git index (LEG-38).
"""

import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BSPGEN_PATH = REPO_ROOT / "tools" / "duneos-bspgen.py"
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen, capabilities  # noqa: E402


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
    frag = tmp_path / "sdkconfig.board"
    fragment = frag.read_text(encoding="utf-8") if frag.exists() else ""
    return proc.returncode, proc.stderr, header, fragment


def _defined(header, name):
    return any(len(p) >= 2 and p[0] == "#define" and p[1] == name
               for p in (line.split() for line in header.splitlines()))


def _manifest(app):
    text = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":apps/user/{app}/duneos.yaml"],
                          capture_output=True, text=True, check=True).stdout
    return yaml.safe_load(text)


def test_tx_pin_only_emits_the_emitter_and_no_receiver(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board(ir={"tx_pin": 44}))
    assert rc == 0, err
    assert _defined(header, "DUNEOS_IR_TX_PIN")
    assert not _defined(header, "DUNEOS_IR_RX_PIN")
    assert not _defined(header, "DUNEOS_IR_ACTIVE_LOW")
    lines = fragment.splitlines()
    assert "CONFIG_DUNEOS_DRV_IR=y" in lines
    assert "CONFIG_DUNEOS_DRV_IR_RX=y" not in lines


def test_rx_pin_only_still_builds_the_receiver(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board(ir={"rx_pin": 1}))
    assert rc == 0, err
    assert _defined(header, "DUNEOS_IR_RX_PIN")
    assert not _defined(header, "DUNEOS_IR_TX_PIN")
    assert "CONFIG_DUNEOS_DRV_IR_RX=y" in fragment.splitlines()


def test_both_pins_emit_both_sides(tmp_path):
    rc, err, header, fragment = _regenerate(tmp_path, _board(ir={"rx_pin": 1, "tx_pin": 2}))
    assert rc == 0, err
    assert _defined(header, "DUNEOS_IR_RX_PIN") and _defined(header, "DUNEOS_IR_TX_PIN")
    assert "CONFIG_DUNEOS_DRV_IR_RX=y" in fragment.splitlines()


def test_an_ir_block_with_neither_pin_is_refused(tmp_path):
    rc, err, _, _ = _regenerate(tmp_path, _board(ir={"active_low": True}))
    assert rc != 0
    assert "ir.rx_pin" in err and "ir.tx_pin" in err


def test_equal_pins_are_still_refused():
    with pytest.raises(SystemExit):
        BSPGEN.validate(_board(ir={"rx_pin": 3, "tx_pin": 3}), Path("t.yaml"))


TX_ONLY = {"board": {"name": "tx", "cpu": "esp32s3", "ir": {"tx_pin": 44}}}
BOTH = {"board": {"name": "both", "cpu": "esp32s3", "ir": {"rx_pin": 1, "tx_pin": 2}}}
RX_ZERO = {"board": {"name": "rx0", "cpu": "esp32s3", "ir": {"rx_pin": 0}}}
NONE = {"board": {"name": "none", "cpu": "esp32s3"}}


def test_receive_and_transmit_are_told_apart():
    assert capabilities.unavailable(["ir_rx"], TX_ONLY) is not None
    assert capabilities.unavailable(["ir_rx"], BOTH) is None
    assert capabilities.unavailable(["ir_tx"], TX_ONLY) is None
    assert capabilities.unavailable(["ir_tx"], BOTH) is None
    assert capabilities.unavailable(["ir_rx"], RX_ZERO) is None
    assert capabilities.unavailable(["ir_tx"], RX_ZERO) is not None
    assert capabilities.unavailable(["ir"], TX_ONLY) is None
    assert capabilities.unavailable(["ir"], NONE) is not None


def test_an_optional_receive_does_not_skip_a_transmit_only_board():
    caps = ["display", "ir_tx", "ir_rx"]
    board = {"board": {**TX_ONLY["board"], "display": {"driver": "st7789"}}}
    assert capabilities.unavailable(caps, board, optional=["ir_rx"]) is None
    assert capabilities.unavailable(caps, board) is not None


def test_the_board_header_tells_the_app_which_sides_exist():
    tx = boardgen.generate(TX_ONLY, "tx", ["ir_tx", "ir_rx"])
    assert "#define DUNEOS_IR_HAS_RX             0" in tx
    assert "#define DUNEOS_IR_HAS_TX             1" in tx
    both = boardgen.generate(BOTH, "both", ["ir_tx"])
    assert "#define DUNEOS_IR_HAS_RX             1" in both


def _boards():
    return {p.parent.name: yaml.safe_load(p.read_text(encoding="utf-8")) for p in
            (REPO_ROOT / "boards").glob("*/board.yaml")}


def _verdict(app, board):
    m = _manifest(app)
    return capabilities.unavailable(m.get("capabilities"), board,
                                    optional=m.get("optional_capabilities"))


def test_tvbgone_and_ir_remote_build_on_both_boards_and_ir_read_only_with_a_receiver():
    boards = _boards()
    cardputer, tembed = boards["m5stack-cardputer"], boards["lilygo-t-embed-cc1101"]
    for app in ("tvbgone", "ir_remote", "infrared"):
        assert _verdict(app, cardputer) is None, app
        assert _verdict(app, tembed) is None, app
    assert _verdict("ir_read", tembed) is None
    assert _verdict("ir_read", cardputer) is not None


def test_infrared_declares_receive_as_optional_and_transmit_as_required():
    m = _manifest("infrared")
    assert "ir_tx" in m["capabilities"] and "ir_rx" in m["capabilities"]
    assert m["optional_capabilities"] == ["ir_rx"]
    assert m["requires"] == {"ir_tx": True}
