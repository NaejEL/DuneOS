"""The WS2812B of the RP2350-LCD-1.47-A: the board declares it through the existing `leds:` field, and the
PIO file that drives it is run on the PC against a model of the registers."""
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from dbt.toolchain import _pico_image, pico_sdk  # noqa: E402
from rp2350_image_fixture import neutral_tools  # noqa: E402,F401

BSPGEN = REPO_ROOT / "tools" / "duneos-bspgen.py"
MODEL = REPO_ROOT / "tests" / "host" / "sched" / "rp2350_chip"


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
                        "DUNEOS_DISPLAY_WIDTH": 320, "DUNEOS_DISPLAY_HEIGHT": 172, "DUNEOS_DISPLAY_ROTATION": 1,
                        "DUNEOS_DISPLAY_COL_OFFSET": 34, "DUNEOS_UART0_TX_PIN": 0, "DUNEOS_UART0_RX_PIN": 1}.items():
        assert d.get(name) == str(value), name
    assert not [k for k in d if k.startswith("DUNEOS_AUDIO")]


def test_the_touch_lcd_28_has_no_led_strip(tmp_path):
    assert "DUNEOS_LEDSTRIP_COUNT" not in _generate(tmp_path, "waveshare-rp2350-touch-lcd-28")


def test_the_pio_file_programs_the_state_machine_as_the_model_requires(neutral_tools, tmp_path):
    sdk = pico_sdk.sdk_dir()
    if sdk is None:
        pytest.skip("the pico-sdk is not fetched (python3 tools/dbt.py setup); the arm-image job runs this")
    exe = tmp_path / "ws2812"
    cmd = ["gcc", "-std=c17", "-O1", "-Wall", "-Wextra", "-Werror", "-include", str(MODEL / "ws2812_fake.h"),
           f"-I{MODEL}", f"-I{REPO_ROOT / 'arch/rp2350/hal'}", str(MODEL / "test_ws2812.c"),
           str(REPO_ROOT / "arch/rp2350/hal/hal_ws2812.c"), "-o", str(exe)]
    cmd += [f"-idirafter{d}" for d in _pico_image.sdk_include_dirs(sdk)]
    built = subprocess.run(cmd, capture_output=True, text=True)
    assert built.returncode == 0, built.stderr
    ran = subprocess.run([str(exe)], capture_output=True, text=True)
    assert ran.returncode == 0, ran.stdout
    assert " 0 failed" in ran.stdout
