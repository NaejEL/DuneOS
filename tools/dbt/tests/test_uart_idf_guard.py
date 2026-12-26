"""The comparison UART backend is refused where it would cut the board's own USB.

DUNEOS_HAL_UART_BACKEND=idf configures pads with ESP-IDF's gpio_ll_func_sel(), which on the ESP32-P4
writes a USB controller's pad bit from the pin number. On a board that keeps the OTG controller on the
connector's pads and puts a UART on GPIO24 to 27, the first open switches the USB off and the board
needs a button to be reached again. arch/riscv32/uart_idf_guard.cmake refuses that configure; the
test runs it as cmake -P over board_config.h files it writes itself.
"""

import shutil
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
GUARD = "arch/riscv32/uart_idf_guard.cmake"
ARCH = "arch/riscv32/arch.cmake"

OTG = "#define DUNEOS_USB_OTG_PHY                       0\n"


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], text=True, capture_output=True,
                          check=True).stdout


def _run(tmp_path, body):
    cfg = tmp_path / "board_config.h"
    cfg.write_text(body)
    guard = tmp_path / "guard.cmake"
    guard.write_text(_git("show", f":{GUARD}"))
    return subprocess.run(["cmake", f"-DBOARD_CONFIG={cfg}", "-P", str(guard)], text=True,
                          capture_output=True)


needs_cmake = pytest.mark.skipif(shutil.which("cmake") is None, reason="no cmake")


@needs_cmake
@pytest.mark.parametrize("pin", [24, 25, 26, 27])
@pytest.mark.parametrize("which", ["TX", "RX"])
def test_a_uart_on_the_connector_pads_of_an_otg_board_is_refused(tmp_path, pin, which):
    out = _run(tmp_path, OTG + f"#define DUNEOS_UART1_{which}_PIN                      {pin}\n")
    assert out.returncode != 0
    assert "DUNEOS_HAL_UART_BACKEND=idf is refused" in out.stderr


@needs_cmake
@pytest.mark.parametrize("body", [
    OTG + "#define DUNEOS_UART0_TX_PIN                      37\n#define DUNEOS_UART0_RX_PIN                      38\n",
    "#define DUNEOS_UART1_TX_PIN                      26\n",
    "#define DUNEOS_UART1_TX_PIN                      126\n" + OTG,
    OTG,
])
def test_the_other_boards_pass(tmp_path, body):
    out = _run(tmp_path, body)
    assert out.returncode == 0, out.stderr


def test_the_guard_is_included_only_for_the_comparison_backend():
    text = _git("show", f":{ARCH}")
    i = text.index("if(_hal_uart_idf)\n    set(BOARD_CONFIG")
    assert "uart_idf_guard.cmake" in text[i:i + 300]
    assert text.count("uart_idf_guard.cmake") == 1
