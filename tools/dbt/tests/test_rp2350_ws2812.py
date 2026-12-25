"""The WS2812B of the RP2350-LCD-1.47-A: the constants of hal_ws2812.c are the datasheet's, the board declares the
LED through the existing `leds:` field, and the images read it from the generated header."""
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.toolchain import pico_sdk  # noqa: E402

BSPGEN = REPO_ROOT / "tools" / "duneos-bspgen.py"


def _blob(path):
    return subprocess.run(["git", "show", f":{path}"], cwd=REPO_ROOT, capture_output=True, text=True,
                          check=True).stdout


def _generate(tmp_path, board):
    out = tmp_path / "board_config.h"
    proc = subprocess.run([sys.executable, str(BSPGEN), str(REPO_ROOT / "boards" / board / "board.yaml"),
                           "--out", str(out)], capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    return dict(re.findall(r"^#define\s+(\w+)\s+(\S+)", out.read_text(), re.M))


def test_the_lcd_147_header_carries_its_pins_and_its_led(tmp_path):
    d = _generate(tmp_path, "waveshare-rp2350-lcd-147")
    for name, value in {"DUNEOS_DISPLAY_DC_PIN": 16, "DUNEOS_DISPLAY_CS_PIN": 17, "DUNEOS_DISPLAY_CLK_PIN": 18,
                        "DUNEOS_DISPLAY_MOSI_PIN": 19, "DUNEOS_DISPLAY_RST_PIN": 20, "DUNEOS_DISPLAY_BL_PIN": 21,
                        "DUNEOS_LEDSTRIP0_PIN": 22, "DUNEOS_LEDSTRIP_COUNT": 1, "DUNEOS_LEDSTRIP0_SIZE": 1,
                        "DUNEOS_LEDSTRIP0_ORDER": 0, "DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS": 32,
                        "DUNEOS_DISPLAY_WIDTH": 172, "DUNEOS_DISPLAY_HEIGHT": 320,
                        "DUNEOS_DISPLAY_COL_OFFSET": 34, "DUNEOS_UART0_TX_PIN": 0, "DUNEOS_UART0_RX_PIN": 1}.items():
        assert d.get(name) == str(value), name
    assert not [k for k in d if k.startswith("DUNEOS_AUDIO")]


def test_the_touch_lcd_28_has_no_led_strip(tmp_path):
    d = _generate(tmp_path, "waveshare-rp2350-touch-lcd-28")
    assert "DUNEOS_LEDSTRIP_COUNT" not in d
    assert (d["DUNEOS_AUDIO_BCLK_PIN"], d["DUNEOS_AUDIO_WS_PIN"], d["DUNEOS_AUDIO_DOUT_PIN"]) == ("2", "3", "4")


def test_the_pio_constants_are_the_sdks():
    sdk = pico_sdk.sdk_dir()
    if sdk is None:
        pytest.skip("the pico-sdk is not fetched (python3 tools/dbt.py setup)")
    regs = sdk / "src" / "rp2350" / "hardware_regs" / "include" / "hardware" / "regs"
    sdk_text = "\n".join((regs / f).read_text() for f in ("pio.h", "resets.h", "addressmap.h"))
    sdk_defs = {m.group(1): int(m.group(2), 16 if m.group(2).startswith("0x") else 10)
                for m in re.finditer(r"#define (\w+)\s+_u\((\w+)\)", sdk_text)}
    mine = _blob("arch/rp2350/hal/hal_ws2812.c")
    checked = 0
    for m in re.finditer(r"^#define ((?:PIO|RESETS)\w+) (0x[0-9a-f]+|\d+)u$", mine, re.M):
        name, value = m.group(1), int(m.group(2), 0)
        assert sdk_defs[name] == value, name
        checked += 1
    assert checked >= 20
