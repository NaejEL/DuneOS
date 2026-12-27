"""The CDC OUT transfer is one full-speed packet.

A full-speed transfer ends on a short packet or a full buffer: with a larger buffer a host write of
exactly 64 bytes sat in the controller until the next byte arrived. `dbt shell run` frames each line
with a nonce, so every command of a given length (38 characters) hung.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
USB = "kernel/duneos_kernel/src/drivers/usb/"


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _value(name: str) -> str:
    return re.search(rf"^#define {name}\s+(\S+)", _show(USB + "tusb/tusb_config.h"), re.M).group(1)


def test_the_kernel_is_a_full_speed_device_with_a_one_packet_transfer():
    assert _value("CFG_TUD_MAX_SPEED") == "OPT_MODE_FULL_SPEED"
    assert _value("CFG_TUD_CDC_EP_BUFSIZE") == "64"


def test_the_receive_fifo_holds_a_packet_and_the_callback_empties_it():
    assert int(_value("CFG_TUD_CDC_RX_BUFSIZE")) >= int(_value("CFG_TUD_CDC_EP_BUFSIZE"))
    assert "uint8_t buf[CFG_TUD_CDC_RX_BUFSIZE];" in _show(USB + "drv_usb_cdc.c")


def test_the_rp2350_has_the_same_transfer():
    assert "#define CFG_TUD_CDC_EP_BUFSIZE     64" in _show("platform/pico_sdk/include/tusb_config.h")
