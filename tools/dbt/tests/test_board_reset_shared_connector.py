"""PORT-P4-11 AC9: a board whose one connector is shared with USB-Serial-JTAG.

After `reboot download` such a board comes back as 303a:1001 on the same USB port, not as the
ROM's 303a:0009. esptool resets the chip into the ROM from there, with a watchdog reset after
the write. Everything is faked: no pyserial, no board, no clock.
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_reset as BR  # noqa: E402
from dbt import serial_ports as SP  # noqa: E402
from dbt.tests.test_board_reset import (  # noqa: E402,F401
    ACM0, ACM1, CDC, JTAG, ROM, _Bus, _reboot)

LOC_A = "1-2.1:1.0"
LOC_B = "1-2.3:1.0"


def test_a_cdc_board_that_returns_as_usb_serial_jtag_on_its_port_is_flashable(
        monkeypatch, tmp_path, capsys):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
               on_write=[(0.5, [(ACM1, *JTAG, LOC_A, 76)])])
    _reboot("--download")
    assert bus.serial_events() == [("write", b"\r"), ("write", b"reboot download\r")]
    assert ACM1 in capsys.readouterr().out


def test_the_1200_baud_touch_is_accepted_the_same_way(monkeypatch, tmp_path, capsys):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
               on_touch=[(0.5, [(ACM1, *JTAG, LOC_A, 76)])])
    _reboot("--download")
    assert ("open", ACM0, 1200) in bus.log
    assert ACM1 in capsys.readouterr().out


def test_the_resolution_leaves_with_a_watchdog_reset(monkeypatch, tmp_path):
    _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
         on_write=[(0.5, [(ACM1, *JTAG, LOC_A, 76)])])
    target = SP.PortRecord(ACM0, *CDC, location=LOC_A, devnum=75)
    res = SP.Resolution(device=ACM0, cls=SP.CLASS_CDC, record=target)
    flashable = BR.ensure_flashable(res, BR.Seams(
        list_records=lambda: [SP.PortRecord(ACM1, *JTAG, location=LOC_A, devnum=76)],
        serial_factory=lambda d, r: _quiet_serial(), sleep=lambda s: None,
        monotonic=iter(range(0, 1000)).__next__, say=lambda m: None))
    assert flashable.cls == SP.CLASS_JTAG and flashable.device == ACM1
    assert flashable.reset_args() == ["--after", "watchdog-reset"]


class _quiet_serial:
    dtr = None

    def write(self, data):
        pass

    def read(self, size):
        return b"[/]$ "

    def close(self):
        pass


def test_a_usb_serial_jtag_device_on_another_usb_port_is_never_taken(monkeypatch, tmp_path):
    _Bus(monkeypatch, tmp_path,
         [(ACM0, *CDC, LOC_A, 75), ("/dev/ttyACM7", *JTAG, LOC_B, 30)], file_port=ACM0,
         on_write=[(0.5, [("/dev/ttyACM7", *JTAG, LOC_B, 30)])])
    with pytest.raises(SystemExit) as exc:
        _reboot("--download")
    assert exc.value.code != 0
    assert "303a:1001" in str(exc.value)


def test_a_usb_serial_jtag_device_with_no_known_port_is_never_taken(monkeypatch, tmp_path):
    _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
         on_write=[(0.5, [(ACM1, *JTAG)])])
    with pytest.raises(SystemExit) as exc:
        _reboot("--download")
    assert exc.value.code != 0


def test_the_s3_flow_still_waits_for_the_rom_port(monkeypatch, tmp_path, capsys):
    _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
         on_write=[(0.5, [(ACM1, *ROM, LOC_A, 76)])])
    _reboot("--download")
    assert ACM1 in capsys.readouterr().out


def test_a_rom_port_on_the_boards_port_wins_over_a_jtag_one_beside_it(monkeypatch, tmp_path,
                                                                     capsys):
    _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
         on_write=[(0.5, [("/dev/ttyACM8", *ROM, LOC_A, 76), ("/dev/ttyACM9", *JTAG, LOC_A, 77)])])
    _reboot("--download")
    out = capsys.readouterr().out
    assert "/dev/ttyACM8" in out and "ttyACM9" not in out
