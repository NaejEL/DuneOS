"""PORT-P4-04 — the `touch:` board block (ADR 073).

Every board is built in tmp_path or regenerated there (LEG-38); nothing reads a
gitignored file.
"""

import importlib.util
from pathlib import Path

import pytest
import yaml

from dbt import input_map
from dbt.boardgen import generate as generate_board_h

REPO_ROOT = Path(__file__).resolve().parents[3]
GUITION = REPO_ROOT / "boards" / "guition-jc4880p443c" / "board.yaml"


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _guition():
    return yaml.safe_load(GUITION.read_text(encoding="utf-8"))["board"]


def _checked(tmp_path, board):
    path = tmp_path / "board.yaml"
    path.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    loaded = yaml.safe_load(path.read_text(encoding="utf-8"))["board"]
    BSPGEN.validate(loaded, path)
    return loaded


def _defines(header):
    out = {}
    for line in header.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def test_guition_header_carries_the_touch_block(tmp_path):
    board = _checked(tmp_path, _guition())
    defs = _defines(BSPGEN.generate(board))
    assert defs["DUNEOS_HAVE_TOUCH"] == "1"
    assert defs["DUNEOS_TOUCH_I2C_ADDR"] == "0x5d"
    assert defs["DUNEOS_TOUCH_RST_PIN"] == "22"
    assert defs["DUNEOS_TOUCH_INT_PIN"] == "21"
    assert defs["DUNEOS_TOUCH_SWAP_XY"] == "0"
    assert defs["DUNEOS_TOUCH_MIRROR_X"] == "0"
    assert defs["DUNEOS_TOUCH_MIRROR_Y"] == "1"
    assert defs["DUNEOS_TOUCH_X_MAX"] == "480"
    assert defs["DUNEOS_TOUCH_Y_MAX"] == "800"
    assert defs["DUNEOS_INPUT_HAS_TOUCH"] == "1"


def test_guition_header_lists_no_unreachable_intent(tmp_path):
    header = BSPGEN.generate(_checked(tmp_path, _guition()))
    assert "Intents NOT reachable" not in header
    assert "Every intent in the vocabulary is reachable." in header


def test_guition_sdkconfig_enables_input_and_the_driver(tmp_path):
    board = _checked(tmp_path, _guition())
    text = BSPGEN.generate_sdkconfig_board(board)
    assert "CONFIG_DUNEOS_DRV_INPUT=y" in text
    assert "CONFIG_DUNEOS_DRV_TOUCH_GT911=y" in text


def test_without_pins_it_still_generates_in_poll_mode(tmp_path):
    board = _guition()
    del board["touch"]["rst_pin"]
    del board["touch"]["int_pin"]
    defs = _defines(BSPGEN.generate(_checked(tmp_path, board)))
    assert defs["DUNEOS_TOUCH_RST_PIN"] == "-1"
    assert defs["DUNEOS_TOUCH_INT_PIN"] == "-1"
    assert defs["DUNEOS_TOUCH_POLL_MS"] == "10"


def test_absent_range_means_read_it_from_the_controller(tmp_path):
    board = _guition()
    del board["touch"]["x_max"]
    del board["touch"]["y_max"]
    defs = _defines(BSPGEN.generate(_checked(tmp_path, board)))
    assert defs["DUNEOS_TOUCH_X_MAX"] == "0"
    assert defs["DUNEOS_TOUCH_Y_MAX"] == "0"


def test_a_touch_only_topology_reaches_all_nine_intents():
    topo = input_map.topology({"touch": {"type": "gt911"}})
    assert topo is not None and topo["has_touch"]
    assert input_map.reachable_intents(topo) == input_map.VOCABULARY
    assert len(input_map.reachable_intents(topo)) == 9


def test_other_topologies_do_not_gain_touch():
    topo = input_map.topology({"keyboard_matrix": {"matrix_rows": 4}})
    assert not topo["has_touch"]
    assert "MENU" not in input_map.reachable_intents(topo)


@pytest.mark.parametrize("patch, key", [
    ({"type": "ft6336"}, "touch.type"),
    ({"i2c_id": 1}, "touch.i2c_id"),
    ({"addr": 0x40}, "touch.addr"),
    ({"rst_pin": -2}, "touch.rst_pin"),
    ({"poll_ms": 0}, "touch.poll_ms"),
    ({"mirror_y": "yes"}, "touch.mirror_y"),
    ({"x_max": 0}, "touch.x_max"),
    ({"mirror_z": True}, "touch.mirror_z"),
])
def test_a_bad_touch_key_is_refused_by_name(tmp_path, capsys, patch, key):
    board = _guition()
    board["touch"].update(patch)
    with pytest.raises(SystemExit):
        _checked(tmp_path, board)
    assert key in capsys.readouterr().err


def test_a_pin_shared_with_another_section_is_refused(tmp_path, capsys):
    board = _guition()
    board["touch"]["int_pin"] = 7   # the I2C SDA
    with pytest.raises(SystemExit):
        _checked(tmp_path, board)
    assert "touch.int_pin" in capsys.readouterr().err


def test_touch_counts_as_an_input_source_for_screen_off(tmp_path):
    board = _guition()
    board["display"] = {"driver": "st7789", "width": 240, "height": 135, "spi_id": 3,
                        "cs_pin": 1, "dc_pin": 2, "rst_pin": 3, "bl_pin": 4, "rotation": 1}
    board["spi"] = [{"id": 3, "mosi_pin": 9, "clk_pin": 10, "miso_pin": -1}]
    board["power"] = {"screen_off_s": 30}
    _checked(tmp_path, board)


def test_boardgen_exposes_the_touch_capability():
    cfg = {"board": _guition()}
    assert "DUNEOS_HAVE_TOUCH" in generate_board_h(cfg, "guition", ["touch"])
    assert "DUNEOS_HAVE_TOUCH" not in generate_board_h(cfg, "guition", ["input"])


@pytest.mark.parametrize("board", ["m5stack-cardputer", "lilygo-t-embed-cc1101"])
def test_other_boards_gain_no_touch_output(regenerated_root, board):
    out = (regenerated_root / "boards" / board / "board_config.h").read_text(encoding="utf-8")
    assert "TOUCH" not in out
    assert "INPUT_HAS_TOUCH" not in out
