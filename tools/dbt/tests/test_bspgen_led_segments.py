"""LED-02 AC1-AC4 — the M5Stack Core's SK6812 bars and the `segments:` key of a strip.

Boards are dicts built in the test body, the tracked board.yaml loaded from the index, or
bspgen's output regenerated into tmp_path (the regenerated_root fixture); no generated file is
read (LEG-38).
"""

import copy
import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen, capabilities  # noqa: E402


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_led_segments", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()
YAML = Path("board.yaml")


def _git_show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"], capture_output=True,
                          check=True).stdout.decode()


def _m5():
    return yaml.safe_load(_git_show("boards/m5stack-core/board.yaml"))["board"]


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _refused(board, capsys):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate(board, YAML)
    assert exc.value.code not in (0, None)
    return capsys.readouterr().err


def _strip_board(segments, **strip):
    return {"name": "t", "cpu": "esp32s3", "flash_size_mb": 8,
            "leds": [{"id": "s", "pin": 21, "type": "sk6812", "size": 10, "segments": segments, **strip}]}


def _seg(name="a", start=0, length=5, **kw):
    return {"name": name, "start": start, "len": length, **kw}


# --- AC1 ---------------------------------------------------------------------

def test_the_m5stack_core_declares_its_bars(regenerated_root):
    d = regenerated_root / "boards" / "m5stack-core"
    h = _defines((d / "board_config.h").read_text())
    assert h["DUNEOS_LEDSTRIP_COUNT"] == "1"
    assert h["DUNEOS_LEDSTRIP0_PIN"] == "15"
    assert h["DUNEOS_LEDSTRIP0_SIZE"] == "10"
    assert h["DUNEOS_LEDSTRIP0_CHIP"] == "1"
    assert h["DUNEOS_LEDSTRIP0_ORDER"] == "0"
    assert h["DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS"] == "255"
    assert h["DUNEOS_LEDSTRIP0_MAX_MA"] == "100"
    assert "CONFIG_DUNEOS_DRV_LEDSTRIP=y" in (d / "sdkconfig.board").read_text()


def test_the_app_header_carries_the_node_and_the_segments_of_board_yaml():
    cfg = {"board": _m5()}
    h = _defines(boardgen.generate(cfg, "m5stack-core", ["ledstrip"]))
    assert h["DUNEOS_LEDSTRIP_DEV"] == '"/dev/ledstrip0"'
    assert h["DUNEOS_LEDSTRIP_SEGMENT_COUNT"] == "2"
    for seg in cfg["board"]["leds"][0]["segments"]:
        tag = seg["name"].upper()
        assert h[f"DUNEOS_LEDSTRIP_SEG_{tag}_START"] == str(seg["start"])
        assert h[f"DUNEOS_LEDSTRIP_SEG_{tag}_LEN"] == str(seg["len"])
        assert h[f"DUNEOS_LEDSTRIP_SEG_{tag}_REVERSE"] == ("1" if seg["reverse"] else "0")
    assert (h["DUNEOS_LEDSTRIP_SEG_LEFT_START"], h["DUNEOS_LEDSTRIP_SEG_LEFT_LEN"]) == ("0", "5")
    assert (h["DUNEOS_LEDSTRIP_SEG_RIGHT_START"], h["DUNEOS_LEDSTRIP_SEG_RIGHT_LEN"]) == ("5", "5")
    assert h["DUNEOS_LEDSTRIP_SEG_RIGHT_REVERSE"] == "1"


def test_the_speaker_amplifier_pin_is_still_held_low(regenerated_root):
    h = (regenerated_root / "boards" / "m5stack-core" / "board_config.h").read_text()
    assert _m5()["hold_low_pins"] == [25]
    assert "25" in "".join(line for line in h.splitlines() if "HOLD_LOW" in line.upper())


def test_the_segments_never_reach_the_kernel_header(regenerated_root):
    text = (regenerated_root / "boards" / "m5stack-core" / "board_config.h").read_text()
    assert "SEG" not in text


def test_a_strip_without_segments_emits_none_and_the_kernel_outputs_do_not_change():
    with_segments = _m5()
    without = copy.deepcopy(with_segments)
    without["leds"][0].pop("segments")
    BSPGEN.validate(with_segments, YAML)
    BSPGEN.validate(without, YAML)
    assert BSPGEN.generate_sdkconfig_board(with_segments) == BSPGEN.generate_sdkconfig_board(without)
    assert "SEG" not in boardgen.generate({"board": without}, "m5stack-core", ["ledstrip"])


# --- AC2 ---------------------------------------------------------------------

def test_valid_segments_are_accepted():
    BSPGEN.validate(_strip_board([_seg("left"), _seg("right", 5, 5, reverse=True)]), YAML)
    BSPGEN.validate(_strip_board([_seg("a1_b", 0, 10)]), YAML)
    BSPGEN.validate(_strip_board([_seg(f"s{i}", i, 1) for i in range(8)]), YAML)


@pytest.mark.parametrize("segments,needle", [
    ([_seg("A")], "name"),
    ([_seg("1a")], "name"),
    ([_seg("a-b")], "name"),
    ([_seg("")], "name"),
    ([_seg(), _seg("a", 5, 5)], "twice"),
    ([_seg(start=1.5)], "start"),
    ([_seg(start="0")], "start"),
    ([_seg(start=-1)], "start"),
    ([_seg(length=0)], "len"),
    ([_seg(length=2.0)], "len"),
    ([_seg(length=True)], "len"),
    ([_seg(start=6, length=5)], "exceeds"),
    ([_seg("a", 0, 5), _seg("b", 4, 3)], "overlaps"),
    ([_seg(reverse="yes")], "reverse"),
    ([_seg(reverse=1)], "reverse"),
    ([_seg(colour="red")], "colour"),
    ([_seg(f"s{i}", i, 1) for i in range(9)], "at most 8"),
    ([], "segments"),
    ("left", "segments"),
    ([5], "mapping"),
])
def test_a_bad_segment_is_refused_naming_the_key(segments, needle, capsys):
    err = _refused(_strip_board(segments), capsys)
    assert needle in err
    assert "segments" in err


def test_segments_on_a_plain_gpio_led_are_refused(capsys):
    board = {"name": "t", "cpu": "esp32s3", "flash_size_mb": 8,
             "leds": [{"id": "s", "pin": 2, "type": "gpio", "segments": [_seg()]}]}
    assert "segments" in _refused(board, capsys)


# --- AC3 ---------------------------------------------------------------------

@pytest.mark.parametrize("pin", [25, 14, 4, 18, 19, 23, 21, 22])
def test_a_strip_pin_another_section_owns_is_refused_on_the_m5(pin, capsys):
    board = _m5()
    board["leds"][0]["pin"] = pin
    err = _refused(board, capsys)
    assert f"GPIO{pin}" in err


def test_the_declared_pin_is_accepted():
    BSPGEN.validate(_m5(), YAML)


# --- AC4 ---------------------------------------------------------------------

def test_the_ledstrip_capability_is_true_for_exactly_four_boards():
    have = sorted(p.parent.name for p in (REPO_ROOT / "boards").glob("*/board.yaml")
                  if capabilities.board_has_ledstrip(yaml.safe_load(p.read_text())))
    assert have == ["lilygo-t-embed-cc1101", "m5stack-cardputer", "m5stack-core", "waveshare-rp2350-lcd-147"]


def test_no_other_board_gets_a_segment_macro():
    for p in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        if p.parent.name == "m5stack-core":
            continue
        board = yaml.safe_load(_git_show(f"boards/{p.parent.name}/board.yaml"))
        text = boardgen.generate(board, p.parent.name, [])
        assert "SEGMENT" not in text and "LEDSTRIP_SEG_" not in text
