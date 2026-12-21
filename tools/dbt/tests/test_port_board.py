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
