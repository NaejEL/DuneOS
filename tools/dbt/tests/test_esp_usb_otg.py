"""Flashing through the ESP32-S3 ROM USB-OTG download port.

After `reboot download` a native-USB board enumerates as VID 0x303a PID 0x0009,
where esptool's default DTR/RTS reset fails with Errno 71. Every flash path
must then pass `--before no-reset --after watchdog-reset`, and only there. The
port records are faked: no hardware, no pyserial needed.
"""

import json
import sys
from pathlib import Path
from types import SimpleNamespace

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import flashimg as FLASHIMG        # noqa: E402
from dbt import serial_ports as SP          # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402

OTG_PORT = "/dev/ttyACM0"
JTAG_PORT = "/dev/ttyACM1"
RECORDS = [
    SP.PortRecord(OTG_PORT, 0x303A, 0x0009),
    SP.PortRecord(JTAG_PORT, 0x303A, 0x1001),
    SP.PortRecord("/dev/ttyS0"),
]
ROM_FLAGS = ["--before", "no-reset", "--after", "watchdog-reset"]


def _resolve(port: str):
    return SP.resolve_port(RECORDS, port, None, None, "posix")


def _before_subcommand(cmd: list[str], sub: str) -> list[str]:
    return cmd[:cmd.index(sub)]


def test_the_rom_otg_port_is_recognised():
    assert _resolve(OTG_PORT).cls == SP.CLASS_ROM


def test_other_ports_are_not():
    assert _resolve(JTAG_PORT).cls != SP.CLASS_ROM
    assert _resolve("/dev/ttyS0").cls != SP.CLASS_ROM
    assert _resolve("/dev/does-not-exist").cls != SP.CLASS_ROM


def test_no_port_listing_means_no_special_flags():
    res = SP.resolve_port([], OTG_PORT, None, None, "posix")
    assert res.reset_args() == []


def test_reset_args():
    assert _resolve(OTG_PORT).reset_args() == ROM_FLAGS
    assert _resolve(OTG_PORT).reset_args(after="no-reset")[-1] == "no-reset"
    assert _resolve(JTAG_PORT).reset_args() == ["--after", "watchdog-reset"]
    assert _resolve(JTAG_PORT).reset_args(after="no-reset") == ["--after", "no-reset"]


def test_sysbin_write_carries_the_flags_before_the_subcommand():
    cmd = ESP_IDF._write_flash_cmd("esptool", OTG_PORT, 460800, 0x190000,
                                    Path("sysbin.bin"), _resolve(OTG_PORT).reset_args())
    head = _before_subcommand(cmd, "write_flash")
    assert head[-4:] == ROM_FLAGS
    assert cmd[-2:] == ["0x190000", "sysbin.bin"]


def test_sysbin_write_on_an_ordinary_port_is_unchanged():
    cmd = ESP_IDF._write_flash_cmd("esptool", "/dev/ttyS0", 460800, 0x190000,
                                    Path("sysbin.bin"), _resolve("/dev/ttyS0").reset_args())
    assert cmd == ["esptool", "--port", "/dev/ttyS0", "--baud", "460800",
                   "write_flash", "0x190000", "sysbin.bin"]


def test_the_staleness_read_does_not_reset_after(monkeypatch):
    """A watchdog reset after the read would leave download mode before the write."""
    seen = {}

    def fake_run(cmd, **kw):
        seen["cmd"] = cmd
        return SimpleNamespace(returncode=1)

    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(ESP_IDF.subprocess, "run", fake_run)
    ESP_IDF.read_kernel_version(
        OTG_PORT, 460800, 0x10000,
        _resolve(OTG_PORT).reset_args(after="no-reset"))
    head = _before_subcommand(seen["cmd"], "read_flash")
    assert head[-4:] == ["--before", "no-reset", "--after", "no-reset"]


def test_kernel_flash_on_the_otg_port_calls_esptool_directly(monkeypatch, tmp_path):
    (tmp_path / "flash_args").write_text("--flash-mode dio\n0x0 bootloader.bin\n")
    (tmp_path / "flasher_args.json").write_text(
        json.dumps({"extra_esptool_args": {"chip": "esp32s3"}}))
    seen = {}

    def fake_run(cmd, **kw):
        seen["cmd"], seen["cwd"] = cmd, kw.get("cwd")
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(ESP_IDF.subprocess, "run", fake_run)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda *a, **kw: (_ for _ in ()).throw(AssertionError("idf.py used")))
    assert ESP_IDF.flash_kernel(tmp_path, OTG_PORT, 460800,
                                _resolve(OTG_PORT).reset_args()) == 0
    cmd = seen["cmd"]
    assert seen["cwd"] == tmp_path
    assert cmd[1:3] == ["--chip", "esp32s3"]
    head = _before_subcommand(cmd, "write_flash")
    assert head[-4:] == ROM_FLAGS
    assert cmd[-1] == "@flash_args"


def test_kernel_flash_on_an_ordinary_port_still_uses_idf_py(monkeypatch, tmp_path):
    seen = {}
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: tmp_path)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda root, args, **kw: seen.setdefault("args", args) and 0)
    ESP_IDF.flash_kernel(tmp_path, "/dev/ttyS0", 460800,
                         _resolve("/dev/ttyS0").reset_args())
    assert seen["args"] == ["-B", str(tmp_path), "-p", "/dev/ttyS0", "flash", "--all"]
