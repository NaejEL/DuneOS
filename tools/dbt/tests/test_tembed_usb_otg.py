"""USB-04 — the T-Embed runs TinyUSB OTG by default, and the MSC sources that serve it.

Kconfig fragments are regenerated into tmp_path (`regenerated_root`), never read
from the gitignored boards/*/sdkconfig.board.
"""

import re
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import flashimg, profile_groups, release_pages, system  # noqa: E402

TEMBED = "lilygo-t-embed-cc1101"
CARDPUTER = "m5stack-cardputer"
USB_DIR = REPO_ROOT / "kernel" / "duneos_kernel" / "src" / "drivers" / "usb"


def _board(name):
    path = REPO_ROOT / "boards" / name / "board.yaml"
    return yaml.safe_load(path.read_text())["board"]


def _lines(regenerated_root, board):
    path = regenerated_root / "boards" / board / "sdkconfig.board"
    return set(path.read_text().splitlines())


def _usb_lines(lines):
    return {l for l in lines if "USB" in l or "TINYUSB" in l}


def test_tembed_usb_equals_the_cardputers():
    tembed, cardputer = _board(TEMBED)["usb"], _board(CARDPUTER)["usb"]
    for key in ("vid", "pid", "mode", "mtp", "cdc"):
        assert tembed[key] == cardputer[key], key
    assert _board(TEMBED)["console"] == "none"


def test_tembed_kconfig_has_the_cardputers_usb_lines(regenerated_root):
    tembed = _lines(regenerated_root, TEMBED)
    assert _usb_lines(tembed) == _usb_lines(_lines(regenerated_root, CARDPUTER))
    assert "CONFIG_DUNEOS_DRV_USB_MTP=y" in tembed
    assert "CONFIG_ESP_CONSOLE_NONE=y" in tembed


def test_tembed_safe_shell_is_usb_shell():
    assert flashimg.safe_init_app(_board(TEMBED)) == "usb_shell"


def test_every_tembed_profile_starts_usb_shell_and_stages_reboot():
    names = sorted(p.parent.name for p in (REPO_ROOT / "profiles").glob("t-embed-*/profile.yaml"))
    assert names
    for name in names:
        profile = system.load_profile(name)
        assert {"path": "/bin/usb_shell.dap", "restart": "always"} in profile["init_flash"], name
        flash = profile_groups.apps_flash(profile)
        assert "usb_shell" in flash, name
        assert "reboot" in flash, name
        assert "jtag_shell" not in flash, name


def test_tembed_flash_page_note_says_how_to_enter_download_mode():
    note = release_pages.BOARD_INFO[TEMBED][1]
    assert "reboot download" in note and "knob" in note


def test_msc_sector_path_never_waits_forever():
    for name in ("drv_usb_msc_io.c", "msc_guard.c"):
        text = (USB_DIR / name).read_text()
        assert not re.search(r"portMAX_DELAY|OSAL_WAIT_FOREVER", text), name


def test_msc_callbacks_go_through_the_helper():
    """Every callback TinyUSB cannot do without is ours: one missing and the link takes
    esp_tinyusb's storage layer, whose waits have no bound and whose writes are deferred."""
    text = (USB_DIR / "drv_usb_msc_io.c").read_text()
    assert text.count("duneos_msc_guarded_io(") >= 1
    for name in ("read10", "write10", "inquiry", "test_unit_ready", "capacity", "scsi"):
        assert re.search(rf"^\w+ tud_msc_{name}_cb\(", text, re.M), name
    assert "tinyusb_msc" not in (USB_DIR / "drv_usb.c").read_text()
    cmake = (REPO_ROOT / "kernel" / "duneos_kernel" / "CMakeLists.txt").read_text()
    assert "--wrap=tud_msc" not in cmake


def test_the_bus_bound_is_a_named_constant_at_the_call_site():
    text = (USB_DIR / "msc_guard.c").read_text()
    assert "ops->lock(ops->ctx, DUNEOS_MSC_BUS_WAIT_MS)" in text


def test_dev_doc_covers_points_a_to_e():
    doc = (REPO_ROOT / "docs" / "dev" / "usb-msc-shared-spi.md").read_text()
    for marker in ("(a)", "(b)", "(c)", "(d)", "(e)"):
        assert marker in doc, marker
    assert "USB MSC on a shared SPI bus" in doc
