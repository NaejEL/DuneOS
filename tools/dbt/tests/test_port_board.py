from dbt import port_board as PB
from dbt import serial_ports as SP

CDC = SP.PortRecord("/dev/ttyACM0", 0x303A, 0x4DAE, "A", None, "1-1:1.0", 3)
CDC2 = SP.PortRecord("/dev/ttyACM1", 0x303A, 0x4DAE, "A", None, "1-2:1.0", 4)
BRIDGE = SP.PortRecord("/dev/ttyUSB0", 0x10C4, 0xEA60, "B", None, "3-4:1.0", 5)


def res(rec, cls=SP.CLASS_CDC):
    return SP.Resolution(device=rec.device, cls=cls, record=rec)


def test_match_passes():
    assert PB.check("m5", "esp32s3", res(CDC), [CDC], False, lambda r: "m5", lambda d, r: None) is None


def test_mismatch_is_refused():
    msg = PB.check("m5", "esp32s3", res(CDC), [CDC], False, lambda r: "tembed", lambda d, r: None)
    assert "tembed" in msg and "m5" in msg


def test_unknown_with_one_device_goes_ahead():
    assert PB.check("m5", "esp32s3", res(CDC), [CDC], False, lambda r: None, lambda d, r: None) is None


def test_unknown_port_with_the_wrong_chip_is_refused_without_a_port_flag():
    probes = []

    def probe(device, resolution):
        probes.append(device)
        return "ESP32-P4"

    msg = PB.check("m5", "esp32s3", res(CDC), [CDC], False, lambda r: None, probe)
    assert "esp32p4" in msg and "esp32s3" in msg and "refusing" in msg
    assert probes == ["/dev/ttyACM0"]


def test_unknown_port_with_the_right_chip_goes_ahead():
    assert PB.check("m5", "esp32s3", res(CDC), [CDC], False, lambda r: None,
                    lambda d, r: "ESP32-S3 (revision v0.2)") is None


def test_a_port_identified_by_board_info_is_not_probed():
    def probe(device, resolution):
        raise AssertionError("the chip is read only when /board.info told nothing")

    assert PB.check("m5", "esp32s3", res(CDC), [CDC], False, lambda r: "m5", probe) is None


def test_unknown_with_two_devices_is_refused():
    msg = PB.check("m5", "esp32s3", res(CDC), [CDC, CDC2], False, lambda r: None, lambda d, r: None)
    assert "cannot tell which board" in msg


def test_explicit_port_with_the_wrong_chip_is_refused():
    msg = PB.check("m5", "esp32s3", res(CDC), [CDC], True, None, lambda d, r: "ESP32-P4")
    assert "esp32p4" in msg


def test_explicit_port_with_the_right_chip_goes_ahead():
    assert PB.check("m5", "esp32s3", res(CDC), [CDC], True, None,
                    lambda d, r: "ESP32-S3 (revision v0.2)") is None


def test_parse_board_info():
    assert PB.parse_board_info("name: x\nboard: m5stack-core\n") == "m5stack-core"
    assert PB.parse_board_info("nothing") is None


def test_usb_bridge_is_accepted_only_when_allowed():
    assert SP.resolve_usb([BRIDGE], "3-4").device is None
    assert SP.resolve_usb([BRIDGE], "3-4", allow_bridge=True).device == "/dev/ttyUSB0"


def test_two_candidates_on_one_usb_path_are_refused():
    other = SP.PortRecord("/dev/ttyUSB1", 0x10C4, 0xEA60, "C", None, "3-4:1.1", 6)
    got = SP.resolve_usb([BRIDGE, other], "3-4", allow_bridge=True)
    assert got.device is None and got.refusal


def test_guard_reads_the_chip_through_esptool_when_the_shell_answers_nothing(monkeypatch):
    """esptool is mocked at subprocess level: no hardware, no PyPI."""
    import subprocess
    import types

    import pytest

    from dbt import board_reset
    from dbt.toolchain import esp_idf

    calls = []

    def fake_run(cmd, **kwargs):
        calls.append(cmd)
        return types.SimpleNamespace(stdout="Chip is ESP32-P4 (revision v1.0)\n", stderr="")

    monkeypatch.setattr(esp_idf, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(subprocess, "run", fake_run)
    monkeypatch.setattr(PB.SP, "list_records", lambda: [CDC])
    monkeypatch.setattr(PB, "shell_board_info", lambda r: "")
    monkeypatch.setattr(PB, "wanted_target", lambda board: "esp32s3")
    assert board_reset.probe_chip(CDC.device, res(CDC)) == "ESP32-P4"

    with pytest.raises(SystemExit) as refused:
        PB.guard("m5stack-cardputer", res(CDC), False)
    assert "esp32p4" in str(refused.value)
    assert any("chip_id" in c for c in calls)
