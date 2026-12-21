"""The esptool reset options per serial port class, in dbt's flows and in netref.

An ESP32-S3 on its USB-Serial/JTAG port must leave a flash through a watchdog reset: esptool's
default hard reset left a CardPuter in its ROM loader with USB protocol errors, recoverable only by
a manual reset. Ports are faked; no esptool runs and no subprocess starts (`PYTHONPATH=tools`).
"""

import importlib.util
import sys
from pathlib import Path
from types import SimpleNamespace

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import serial_ports as SP  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402

ROM_PORT = "/dev/ttyACM0"
JTAG_PORT = "/dev/ttyACM1"
CDC_PORT = "/dev/ttyACM2"
UART_PORT = "/dev/ttyUSB0"
RECORDS = [
    SP.PortRecord(ROM_PORT, 0x303A, 0x0009),
    SP.PortRecord(JTAG_PORT, 0x303A, 0x1001),
    SP.PortRecord(CDC_PORT, 0x303A, 0x4DAE),
    SP.PortRecord(UART_PORT, 0x10C4, 0xEA60),
]
VIDPID = {ROM_PORT: (0x303A, 0x0009), JTAG_PORT: (0x303A, 0x1001), CDC_PORT: (0x303A, 0x4DAE),
          UART_PORT: (0x10C4, 0xEA60)}
EXPECTED = {
    ROM_PORT: ["--before", "no-reset", "--after", "watchdog-reset"],
    JTAG_PORT: ["--after", "watchdog-reset"],
    CDC_PORT: [],
    UART_PORT: [],
}


def _netref():
    spec = importlib.util.spec_from_file_location("netref", REPO_ROOT / "tools/netref/netref.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _resolve(port):
    return SP.resolve_port(RECORDS, port, None, None, "posix")


def test_the_reset_options_per_port_class():
    assert _resolve(ROM_PORT).cls == SP.CLASS_ROM
    assert _resolve(JTAG_PORT).cls == SP.CLASS_JTAG
    assert SP.PortRecord(CDC_PORT, 0x303A, 0x4DAE).cls == SP.CLASS_CDC
    assert _resolve(UART_PORT).cls == SP.CLASS_OTHER
    for port, flags in EXPECTED.items():
        res = SP.Resolution(device=port, cls=SP.PortRecord(port, *VIDPID[port]).cls)
        assert res.reset_args() == flags, port


def test_the_jtag_flash_ends_with_a_watchdog_reset_in_the_sysbin_command():
    flags = _resolve(JTAG_PORT).reset_args()
    sysbin = ESP_IDF._write_flash_cmd("esptool", JTAG_PORT, 460800, 0x190000, Path("s.bin"), flags)
    assert sysbin[:sysbin.index("write_flash")][-2:] == ["--after", "watchdog-reset"]


def test_the_jtag_kernel_flash_goes_through_esptool_not_idf_py(monkeypatch, tmp_path):
    (tmp_path / "flash_args").write_text("0x0 bootloader.bin\n")
    seen = dict()

    def fake_run(cmd, **kw):
        seen["cmd"] = cmd
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(ESP_IDF, "_active_idf_target", lambda: "esp32s3")
    monkeypatch.setattr(ESP_IDF.subprocess, "run", fake_run)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda *a, **kw: (_ for _ in ()).throw(AssertionError("idf.py used")))
    assert ESP_IDF.flash_kernel(tmp_path, JTAG_PORT, 460800, _resolve(JTAG_PORT).reset_args()) == 0
    cmd = seen["cmd"]
    assert cmd[cmd.index("write_flash") - 2:cmd.index("write_flash")] == ["--after", "watchdog-reset"]


def test_netref_flashes_with_the_same_flags_per_port_class():
    mod = _netref()
    for port, flags in EXPECTED.items():
        assert mod.reset_flags(port, RECORDS) == flags, port
