"""The CDC OUT transfer is one full-speed packet on a full-speed-only chip.

esp_tinyusb defaults CONFIG_TINYUSB_CDC_EP_BUFSIZE to 512. TinyUSB arms the CDC
OUT endpoint for that many bytes, and a full-speed transfer ends only on a short
packet or a full buffer: a host write of exactly 64 bytes (a whole packet) sat
in the controller until the next byte arrived. `dbt shell run` frames each line
with a nonce, so every command of a given length (38 characters) hung.

Fragments are generated in memory or into tmp_path (`regenerated_root`), never
read from the gitignored boards/*/sdkconfig.board.
"""

import importlib.util
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
EP = "CONFIG_TINYUSB_CDC_EP_BUFSIZE=64"


def _bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_cdc_ep", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _frag(cpu, otg_port=None):
    usb = {"mode": "otg", "mtp": {"backend": "sd"}, "cdc": {"enabled": True}}
    if otg_port:
        usb["otg_port"] = otg_port
    board = {"name": "t", "cpu": cpu, "console": "none", "usb": usb}
    return _bspgen().generate_sdkconfig_board(board).splitlines()


@pytest.mark.parametrize("name", ("lilygo-t-embed-cc1101", "m5stack-cardputer"))
def test_bench_boards_get_a_one_packet_cdc_transfer(regenerated_root, name):
    lines = (regenerated_root / "boards" / name / "sdkconfig.board").read_text().splitlines()
    assert EP in lines


def test_full_speed_chip_gets_64():
    assert EP in _frag("esp32s3")


def test_high_speed_chip_keeps_the_default():
    """The rule is per port, not per chip: a P4 on its high-speed port keeps the default, a P4
    whose connector is its full-speed port (usb.otg_port) gets 64."""
    assert not any(l.startswith("CONFIG_TINYUSB_CDC_EP_BUFSIZE") for l in _frag("esp32p4"))
    assert EP in _frag("esp32p4", {"speed": "full", "phy": 0})
