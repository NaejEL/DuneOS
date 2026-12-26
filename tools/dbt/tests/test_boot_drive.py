"""Which RP2350 board `dbt flash kernel` and `dbt system flash` write, with several plugged in."""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.toolchain._boot_drive import Board, Drive, Refusal, choose, drives, send_to_drive  # noqa: E402

SMALL = Board("/dev/ttyACM0", "3-4.2", "waveshare-rp2350-lcd-147")
TOUCH = Board("/dev/ttyACM1", "3-1.2", "waveshare-rp2350-touch-lcd-28")
BARE = Board("/dev/ttyACM2", "3-2", "DuneOS bare image")
DRIVE_A = Drive(Path("/run/media/me/RP2350"), "3-4.2")
DRIVE_B = Drive(Path("/run/media/me/RP23501"), "3-1.2")


def test_a_mounted_drive_is_taken_as_it_is():
    assert choose([], [DRIVE_A], SMALL.name) == DRIVE_A
    assert choose([TOUCH], [DRIVE_A], SMALL.name) == DRIVE_A


def test_of_two_running_boards_the_one_the_image_is_for_is_taken():
    assert choose([SMALL, TOUCH], [], SMALL.name) == SMALL
    assert choose([SMALL, TOUCH], [], TOUCH.name) == TOUCH


def test_a_board_is_named_by_its_port_or_its_usb_port():
    twin = Board("/dev/ttyACM3", "3-3", SMALL.name)
    with pytest.raises(Refusal, match="--port or --usb"):
        choose([SMALL, twin], [], SMALL.name)
    assert choose([SMALL, twin], [], SMALL.name, port="/dev/ttyACM3") == twin
    assert choose([SMALL, twin], [], SMALL.name, usb="3-4.2") == SMALL
    assert choose([SMALL], [DRIVE_A, DRIVE_B], SMALL.name, usb="3-1.2") == DRIVE_B
    assert choose([SMALL, BARE], [], TOUCH.name, usb=BARE.usb) == BARE
    with pytest.raises(Refusal, match="another"):
        choose([SMALL, TOUCH], [], TOUCH.name, usb=SMALL.usb)
    # The other board's drive is not taken for the one that was named.
    assert choose([SMALL], [DRIVE_B], SMALL.name, port=SMALL.device) == SMALL


@pytest.mark.parametrize("running, mounted, port, usb, says", [
    ([], [], None, None, "no boot drive is mounted"),
    ([], [DRIVE_A, DRIVE_B], None, None, "2 boot drives are mounted"),
    ([TOUCH], [], None, None, "the board attached is another"),
    ([BARE], [], None, None, "the board attached is another"),
    ([SMALL], [], "/dev/ttyUSB7", None, "/dev/ttyUSB7 is not an RP2350"),
    ([SMALL], [], None, "9-9", "no RP2350 on USB port 9-9"),
])
def test_every_refusal_says_why(running, mounted, port, usb, says):
    with pytest.raises(Refusal, match=says):
        choose(running, mounted, SMALL.name, port, usb)


def test_a_build_directory_tells_its_board():
    from dbt.builddir import board_of, kernel_build_dir
    assert board_of(kernel_build_dir(SMALL.name)) == board_of(kernel_build_dir(SMALL.name, "ram")) == SMALL.name


def test_only_mounted_boot_drives_are_listed(tmp_path):
    for name in ("RP2350", "RP23501", "OTHER"):
        (tmp_path / name).mkdir()
    (tmp_path / "RP2350" / "INFO_UF2.TXT").write_text("UF2")
    (tmp_path / "OTHER" / "INFO_UF2.TXT").write_text("UF2")
    mounts = "".join(f"/dev/sd{c} {tmp_path / n} vfat rw 0 0\n" for c, n in
                     zip("abc", ("RP2350", "RP23501", "OTHER")))
    assert [d.path.name for d in drives(mounts, tmp_path)] == ["RP2350"]


def test_each_image_is_left_the_way_it_understands():
    calls = []

    class Port:
        def __init__(self, device, rate):
            calls.append((device, rate))

        def write(self, data):
            calls.append(data)

        def flush(self):
            pass

        def close(self):
            pass

    from dbt.board_reset import Seams
    send_to_drive(SMALL, Seams(serial_factory=Port))
    assert calls == [(SMALL.device, 1200)]
    calls.clear()
    send_to_drive(BARE, Seams(serial_factory=Port))
    assert calls == [(BARE.device, 115200), b"\rbootsel\r"]
