"""The ESP32-S3 ROM USB-OTG download port, and the esptool reset flags it needs.

After `reboot download` on a native-USB board the chip enumerates as the ROM's
own USB-OTG CDC (VID 0x303a, PID 0x0009). esptool's default DTR/RTS reset is
refused there (`OSError: [Errno 71] Protocol error`): the chip is already in
download mode, so it must be told not to reset before, and to leave through the
watchdog after.
"""
import os

ROM_USB_OTG_VID = 0x303A
ROM_USB_OTG_PID = 0x0009


def _same_port(a: str, b: str) -> bool:
    if os.name == "nt":
        return a.upper() == b.upper()
    return a == b or os.path.realpath(a) == os.path.realpath(b)


def _comports() -> list:
    try:
        from serial.tools.list_ports import comports
        return list(comports())
    except Exception:
        return []


def is_rom_usb_otg(port: str) -> bool:
    """True when `port` is the ESP32-S3 ROM USB-OTG download port."""
    for p in _comports():
        if p.device and _same_port(p.device, port):
            return (p.vid, p.pid) == (ROM_USB_OTG_VID, ROM_USB_OTG_PID)
    return False


def reset_args(port: str, after: str = "watchdog-reset") -> list[str]:
    """esptool global options for `port`: none on an ordinary port."""
    if not is_rom_usb_otg(port):
        return []
    return ["--before", "no-reset", "--after", after]
