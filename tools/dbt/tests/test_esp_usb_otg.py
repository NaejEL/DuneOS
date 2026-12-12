"""Flashing through the ESP32-S3 ROM USB-OTG download port.

After `reboot download` a native-USB board enumerates as VID 0x303a PID 0x0009,
where esptool's default DTR/RTS reset fails with Errno 71. Every flash path
must then pass `--before no-reset --after watchdog-reset`, and only there. The
port lookup is mocked: no hardware, no pyserial needed.
"""

import json
import sys
from pathlib import Path
from types import SimpleNamespace

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import esp_usb_otg as OTG          # noqa: E402
from dbt import flashimg as FLASHIMG        # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402

OTG_PORT = "/dev/ttyACM0"
JTAG_PORT = "/dev/ttyACM1"


def _ports(monkeypatch):
    monkeypatch.setattr(OTG, "_comports", lambda: [
        SimpleNamespace(device=OTG_PORT, vid=0x303A, pid=0x0009),
        SimpleNamespace(device=JTAG_PORT, vid=0x303A, pid=0x1001),
        SimpleNamespace(device="/dev/ttyS0", vid=None, pid=None),
    ])


def _before_subcommand(cmd: list[str], sub: str) -> list[str]:
    return cmd[:cmd.index(sub)]


def test_the_rom_otg_port_is_recognised(monkeypatch):
    _ports(monkeypatch)
    assert OTG.is_rom_usb_otg(OTG_PORT)


def test_other_ports_are_not(monkeypatch):
    _ports(monkeypatch)
    assert not OTG.is_rom_usb_otg(JTAG_PORT)
    assert not OTG.is_rom_usb_otg("/dev/ttyS0")
    assert not OTG.is_rom_usb_otg("/dev/does-not-exist")


def test_no_port_listing_means_no_special_flags(monkeypatch):
    monkeypatch.setattr(OTG, "_comports", lambda: [])
    assert OTG.reset_args(OTG_PORT) == []


def test_reset_args(monkeypatch):
    _ports(monkeypatch)
    assert OTG.reset_args(OTG_PORT) == ["--before", "no-reset",
                                        "--after", "watchdog-reset"]
    assert OTG.reset_args(OTG_PORT, after="no-reset")[-1] == "no-reset"
    assert OTG.reset_args(JTAG_PORT) == []


def test_sysbin_write_carries_the_flags_before_the_subcommand(monkeypatch):
    _ports(monkeypatch)
    cmd = FLASHIMG._write_flash_cmd("esptool", OTG_PORT, 460800, 0x190000,
                                    Path("sysbin.bin"))
    head = _before_subcommand(cmd, "write_flash")
    assert head[-4:] == ["--before", "no-reset", "--after", "watchdog-reset"]
    assert cmd[-2:] == ["0x190000", "sysbin.bin"]


def test_sysbin_write_on_an_ordinary_port_is_unchanged(monkeypatch):
    _ports(monkeypatch)
    cmd = FLASHIMG._write_flash_cmd("esptool", JTAG_PORT, 460800, 0x190000,
                                    Path("sysbin.bin"))
    assert cmd == ["esptool", "--port", JTAG_PORT, "--baud", "460800",
                   "write_flash", "0x190000", "sysbin.bin"]


def test_the_staleness_read_does_not_reset_after(monkeypatch):
    """A watchdog reset after the read would leave download mode before the write."""
    _ports(monkeypatch)
    seen = {}

    def fake_run(cmd, **kw):
        seen["cmd"] = cmd
        return SimpleNamespace(returncode=1)

    monkeypatch.setattr(FLASHIMG, "_app_offset", lambda board: 0x10000)
    monkeypatch.setattr(FLASHIMG.subprocess, "run", fake_run)
    FLASHIMG._device_kernel_version("esptool", OTG_PORT, 460800, "b")
    head = _before_subcommand(seen["cmd"], "read_flash")
    assert head[-4:] == ["--before", "no-reset", "--after", "no-reset"]


def test_kernel_flash_on_the_otg_port_calls_esptool_directly(monkeypatch, tmp_path):
    _ports(monkeypatch)
    (tmp_path / "flash_args").write_text("--flash-mode dio\n0x0 bootloader.bin\n")
    (tmp_path / "flasher_args.json").write_text(
        json.dumps({"extra_esptool_args": {"chip": "esp32s3"}}))
    seen = {}

    def fake_run(cmd, **kw):
        seen["cmd"], seen["cwd"] = cmd, kw.get("cwd")
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(FLASHIMG, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(ESP_IDF.subprocess, "run", fake_run)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda *a: (_ for _ in ()).throw(AssertionError("idf.py used")))
    assert ESP_IDF.flash_kernel(tmp_path, OTG_PORT, 460800) == 0
    cmd = seen["cmd"]
    assert seen["cwd"] == tmp_path
    assert cmd[1:3] == ["--chip", "esp32s3"]
    head = _before_subcommand(cmd, "write_flash")
    assert head[-4:] == ["--before", "no-reset", "--after", "watchdog-reset"]
    assert cmd[-1] == "@flash_args"


def test_kernel_flash_on_an_ordinary_port_still_uses_idf_py(monkeypatch, tmp_path):
    _ports(monkeypatch)
    seen = {}
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: tmp_path)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda root, args: seen.setdefault("args", args) and 0)
    ESP_IDF.flash_kernel(tmp_path, JTAG_PORT, 460800)
    assert seen["args"] == ["-p", JTAG_PORT, "flash"]
