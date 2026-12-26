"""LED-01 AC1, AC2, AC3, AC4 — the `leds:` strip keys in bspgen, boardgen and the
`ledstrip` capability marker.

Boards are dicts built in the test body, or bspgen's output regenerated into
tmp_path (the regenerated_root fixture); no generated file is read (LEG-38).
"""

import importlib.util
import re
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen, capabilities, requires  # noqa: E402
import sys as _sys, pathlib as _pl
_sys.path.insert(0, str(_pl.Path(__file__).parent))
from arm_boards import ARM_BOARDS  # noqa: E402


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_leds", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()
YAML = Path("board.yaml")
SDK = REPO_ROOT / "sdk"


def _board(**extra):
    return {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8, **extra}


def _strip(**kw):
    return {"id": "strip", "pin": 21, "type": "ws2812", **kw}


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


def _tracked_boards():
    return {p.parent.name: yaml.safe_load(p.read_text())
            for p in sorted((REPO_ROOT / "boards").glob("*/board.yaml"))
            if p.parent.name not in ARM_BOARDS}


# --- AC1 ---------------------------------------------------------------------

@pytest.mark.parametrize("led,needle", [
    (_strip(type="apa102"), "type"),
    (_strip(type="sk6812rgbw"), "RGBW"),
    (_strip(size=0), "size"),
    (_strip(size=513), "size"),
    (_strip(size=1.5), "size"),
    (_strip(size="8"), "size"),
    (_strip(size=True), "size"),
    ({"id": "s", "pin": 2, "type": "gpio", "size": 4}, "size"),
    (_strip(order="rgbw"), "RGBW"),
    (_strip(order="xyz"), "order"),
    (_strip(order="GRB"), "order"),
    (_strip(max_brightness=0), "max_brightness"),
    (_strip(max_brightness=256), "max_brightness"),
    (_strip(max_brightness=1.5), "max_brightness"),
    (_strip(max_ma=0), "max_ma"),
    (_strip(max_ma=-5), "max_ma"),
    (_strip(max_ma=65536), "max_ma"),
    (_strip(max_ma=100.5), "max_ma"),
    (_strip(max_ma="100"), "max_ma"),
    (_strip(active_high=False), "active_high"),
    (_strip(colour="red"), "colour"),
])
def test_a_malformed_strip_entry_is_refused_naming_the_key(led, needle, capsys):
    assert needle in _refused(_board(leds=[led]), capsys)


def test_a_strip_pin_claimed_by_another_block_is_refused(capsys):
    board = _board(leds=[_strip(pin=40)], display={"driver": "st7789", "rst_pin": 40})
    err = _refused(board, capsys)
    assert "GPIO40" in err and "display.rst_pin" in err


def test_a_strip_pin_shared_with_another_led_is_refused(capsys):
    board = _board(leds=[_strip(id="a", pin=21), _strip(id="b", pin=21)])
    err = _refused(board, capsys)
    assert "GPIO21" in err and "leds[0]" in err


def test_a_duplicate_led_id_is_refused(capsys):
    board = _board(leds=[_strip(id="a", pin=21), _strip(id="a", pin=22)])
    assert "'a'" in _refused(board, capsys)


def test_more_strips_than_the_node_table_holds_is_refused(capsys):
    leds = [_strip(id=f"s{i}", pin=10 + i) for i in range(5)]
    assert "more than 4" in _refused(_board(leds=leds), capsys)


def test_a_plain_gpio_led_and_a_full_strip_entry_are_accepted():
    board = _board(leds=[
        {"id": "status", "pin": 2, "active_high": False},
        _strip(id="bar", pin=14, type="sk6812", size=512, order="bgr",
               max_brightness=1, max_ma=1),
    ])
    BSPGEN.validate(board, YAML)


def test_every_tracked_board_is_still_accepted():
    for name, cfg in _tracked_boards().items():
        BSPGEN.validate(cfg.get("board", cfg), REPO_ROOT / "boards" / name / "board.yaml")


# --- AC2 ---------------------------------------------------------------------

def test_the_cardputer_and_t_embed_emit_their_strips(regenerated_root):
    def read(board):
        d = regenerated_root / "boards" / board
        return (_defines((d / "board_config.h").read_text()),
                (d / "sdkconfig.board").read_text())

    h, kconfig = read("m5stack-cardputer")
    assert "CONFIG_DUNEOS_DRV_LEDSTRIP=y" in kconfig
    assert h["DUNEOS_LEDSTRIP_COUNT"] == "1"
    assert (h["DUNEOS_LEDSTRIP0_PIN"], h["DUNEOS_LEDSTRIP0_SIZE"]) == ("21", "1")
    assert h["DUNEOS_LEDSTRIP0_CHIP"] == "0" and h["DUNEOS_LEDSTRIP0_ORDER"] == "0"
    assert h["DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS"] == "255"
    assert h["DUNEOS_LEDSTRIP0_MAX_MA"] == "100"

    h, kconfig = read("lilygo-t-embed-cc1101")
    assert "CONFIG_DUNEOS_DRV_LEDSTRIP=y" in kconfig
    assert (h["DUNEOS_LEDSTRIP0_PIN"], h["DUNEOS_LEDSTRIP0_SIZE"]) == ("14", "8")
    assert h["DUNEOS_LEDSTRIP0_MAX_MA"] == "200"


def test_a_two_strip_board_emits_two_entries_in_declaration_order():
    board = _board(leds=[
        {"id": "status", "pin": 2},
        _strip(id="a", pin=21, size=3, order="rgb", max_brightness=128, max_ma=50),
        _strip(id="b", pin=22, type="sk6812", size=9, order="bgr"),
    ])
    BSPGEN.validate(board, YAML)
    h = _defines(BSPGEN.generate(board))
    assert h["DUNEOS_LEDSTRIP_COUNT"] == "2"
    assert [h[f"DUNEOS_LEDSTRIP{n}_PIN"] for n in (0, 1)] == ["21", "22"]
    assert [h[f"DUNEOS_LEDSTRIP{n}_SIZE"] for n in (0, 1)] == ["3", "9"]
    assert [h[f"DUNEOS_LEDSTRIP{n}_CHIP"] for n in (0, 1)] == ["0", "1"]
    assert [h[f"DUNEOS_LEDSTRIP{n}_ORDER"] for n in (0, 1)] == ["1", "5"]
    assert h["DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS"] == "128"
    assert h["DUNEOS_LEDSTRIP1_MAX_MA"] == "100"
    assert "DUNEOS_LEDSTRIP2_PIN" not in h
    assert "CONFIG_DUNEOS_DRV_LEDSTRIP=y" in BSPGEN.generate_sdkconfig_board(board)


def test_the_existing_led_lines_are_unchanged():
    board = _board(leds=[_strip(id="status", pin=21)])
    h = _defines(BSPGEN.generate(board))
    assert h["DUNEOS_LED_STATUS_PIN"] == "21"
    assert h["DUNEOS_LED_STATUS_ACTIVE_HIGH"] == "1"
    assert h["DUNEOS_LED_STATUS_WS2812"] == "1"


def test_the_enum_values_match_the_kernel_unit():
    text = (REPO_ROOT / "lib/ledstrip/include/duneos/ledstrip_core.h").read_text()
    enums = dict(re.findall(r"LEDSTRIP_(?:CHIP|ORDER)_(\w+)\s*=\s*(\d+)", text))
    for name, value in {**BSPGEN.LED_CHIP_IDS, **BSPGEN.LED_ORDER_IDS}.items():
        assert int(enums[name.upper()]) == value
    assert BSPGEN.LED_DEFAULT_MAX_MA == int(
        re.search(r"LEDSTRIP_DEFAULT_MAX_MA\s+(\d+)u", text).group(1))


# --- AC3 ---------------------------------------------------------------------

def test_a_board_without_a_strip_carries_no_strip_macro(regenerated_root):
    plain = [n for n, cfg in _tracked_boards().items()
             if not BSPGEN.led_strips(cfg.get("board", cfg))]
    assert plain
    for name in plain:
        d = regenerated_root / "boards" / name
        assert "LEDSTRIP" not in (d / "board_config.h").read_text()
        assert "LEDSTRIP" not in (d / "sdkconfig.board").read_text()
        cfg = _tracked_boards()[name]
        assert "LEDSTRIP" not in boardgen.generate(cfg, name, [])


# --- AC4 ---------------------------------------------------------------------

def test_boardgen_names_the_node_exactly_when_a_strip_exists():
    with_strip = {"board": _board(leds=[_strip()])}
    without = {"board": _board(leds=[{"id": "status", "pin": 2}])}
    line = '#define DUNEOS_LEDSTRIP_DEV          "/dev/ledstrip0"'
    assert line in boardgen.generate(with_strip, "t", ["ledstrip"])
    assert line in boardgen.generate(with_strip, "t", [])
    assert "DUNEOS_LEDSTRIP_DEV" not in boardgen.generate(with_strip, "t", ["display"])
    assert "DUNEOS_LEDSTRIP_DEV" not in boardgen.generate(without, "t", ["ledstrip"])
    assert "DUNEOS_LEDSTRIP_DEV" not in boardgen.generate(without, "t", [])


def test_the_ledstrip_marker_is_true_only_for_the_cardputer_the_t_embed_and_the_m5stack_core():
    have = sorted(name for name, cfg in _tracked_boards().items()
                  if capabilities.board_has_ledstrip(cfg))
    assert have == ["lilygo-t-embed-cc1101", "m5stack-cardputer", "m5stack-core"]


def test_the_ledstrip_capability_is_a_marker_and_skips_a_board_without_a_strip():
    spec = capabilities.CAPABILITY_MAP["ledstrip"]
    assert spec["sources"] == []
    plain = {"board": _board(leds=[{"id": "status", "pin": 2}])}
    strip = {"board": _board(leds=[_strip()])}
    assert capabilities.resolve(["ledstrip"], strip, SDK) == []
    with pytest.raises(capabilities.CapabilityMissing, match="ledstrip"):
        capabilities.resolve(["ledstrip"], plain, SDK)
    assert capabilities.unavailable(["ledstrip"], strip) is None
    assert "ledstrip" in capabilities.unavailable(["ledstrip"], plain)
    assert requires.unmet({"requires": {"ledstrip": True}}, strip) == []
