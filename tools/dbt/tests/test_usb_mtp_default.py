"""SD-BUSY-01 — MTP is the default USB file transfer; usb.msc is the exclusive opt-in.

Kconfig fragments are regenerated into tmp_path (`regenerated_root`), never read
from the gitignored boards/*/sdkconfig.board.
"""

import importlib.util
import re
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARDS = ("lilygo-t-embed-cc1101", "m5stack-cardputer")
DOC = REPO_ROOT / "docs" / "dev" / "usb-mtp.md"


def _bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_mtp", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _usb(name):
    path = REPO_ROOT / "boards" / name / "board.yaml"
    return yaml.safe_load(path.read_text(encoding="utf-8"))["board"]["usb"]


@pytest.mark.parametrize("name", BOARDS)
def test_mtp_is_the_default_and_msc_is_absent(name):
    usb = _usb(name)
    assert usb["mode"] == "otg"
    assert usb["mtp"] == {"backend": "sd"}
    assert "msc" not in usb


@pytest.mark.parametrize("name", BOARDS)
def test_regenerated_kconfig_selects_mtp_not_msc(regenerated_root, name):
    lines = set((regenerated_root / "boards" / name / "sdkconfig.board")
                .read_text().splitlines())
    assert "CONFIG_DUNEOS_DRV_USB_MTP=y" in lines
    assert "CONFIG_DUNEOS_DRV_USB_MSC=y" not in lines
    assert "CONFIG_DUNEOS_DRV_USB_CDC=y" in lines


@pytest.mark.parametrize("name", BOARDS)
def test_board_config_carries_the_mtp_backend(regenerated_root, name):
    header = (regenerated_root / "boards" / name / "board_config.h").read_text()
    assert re.search(r'#define DUNEOS_USB_MTP_BACKEND\s+"sd"', header)
    assert "DUNEOS_USB_MSC_BACKEND" not in header


def test_msc_alone_still_generates_the_msc_kconfig():
    board = {"name": "t", "cpu": "esp32s3", "console": "none",
             "usb": {"mode": "otg", "msc": {"backend": "sd"}, "cdc": {"enabled": True}}}
    frag = _bspgen().generate_sdkconfig_board(board)
    assert "CONFIG_DUNEOS_DRV_USB_MSC=y" in frag
    assert "CONFIG_DUNEOS_DRV_USB_MTP=y" not in frag


def test_msc_and_mtp_together_are_refused(capsys):
    board = {"name": "t", "cpu": "esp32s3", "console": "none",
             "usb": {"mode": "otg", "msc": {"backend": "sd"}, "mtp": {"backend": "sd"},
                     "cdc": {"enabled": True}}}
    with pytest.raises(SystemExit):
        _bspgen().generate(board)
    assert "exclusive" in capsys.readouterr().err


def test_dev_doc_documents_msc_as_exclusive_and_blind_to_the_board():
    text = DOC.read_text(encoding="utf-8")
    assert "usb.msc" in text
    assert "exclusive" in text
    assert "the board cannot use its SD" in text
    msc_doc = (REPO_ROOT / "docs" / "dev" / "usb-msc-shared-spi.md").read_text(encoding="utf-8")
    assert "usb-mtp.md" in msc_doc


def test_the_user_doc_covers_the_three_desktops():
    text = (REPO_ROOT / "docs" / "user" / "usb-file-transfer.md").read_text(encoding="utf-8")
    for needle in ("Windows", "Linux", "macOS", "OpenMTP"):
        assert needle in text, needle
