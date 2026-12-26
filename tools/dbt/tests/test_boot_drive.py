"""Which RP2350 board `dbt flash kernel` and `dbt system flash` write, with several plugged in."""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.toolchain._boot_drive import Board, Drive, Refusal, choose, drives, send_to_drive, wait_for_start  # noqa: E402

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


def _clock():
    from dbt.board_reset import Seams
    now = [0.0]
    return Seams(sleep=lambda s: now.__setitem__(0, now[0] + s), monotonic=lambda: now[0])


def test_a_copy_counts_once_the_board_is_back():
    seen = iter([[TOUCH], [TOUCH], [TOUCH, SMALL]])
    assert wait_for_start(DRIVE_A, [TOUCH], look=lambda: next(seen), seams=_clock()) == SMALL


def test_a_board_that_stays_on_its_drive_is_not_a_success():
    assert wait_for_start(DRIVE_A, [TOUCH], look=lambda: [TOUCH], seams=_clock()) is None


def test_without_a_known_usb_port_a_new_serial_port_tells():
    drive = Drive(Path("/Volumes/RP2350"), None)
    seen = iter([[TOUCH], [TOUCH, SMALL]])
    assert wait_for_start(drive, [TOUCH], look=lambda: next(seen), seams=_clock()) == SMALL


@pytest.mark.parametrize("starts, copies, rc", [([SMALL], 1, 0), ([None, SMALL], 2, 0), ([None, None], 2, 1)])
def test_a_cut_copy_is_made_again_once_and_then_refused(tmp_path, monkeypatch, capsys, starts, copies, rc):
    from dbt.toolchain import _boot_drive, pico_sdk
    build, target = tmp_path / "build-waveshare-rp2350-lcd-147", tmp_path / "RP2350"
    build.mkdir()
    target.mkdir()
    (target / "INFO_UF2.TXT").write_text("UF2")
    (build / "duneos.uf2").write_bytes(b"image")
    results, made = iter(starts), []
    monkeypatch.setattr(_boot_drive, "find", lambda *a: Drive(target, "3-4.2"))
    monkeypatch.setattr(_boot_drive, "boards", lambda: [])
    def started(drive, before):
        made.append((target / "duneos.uf2").read_bytes())
        return next(results)
    monkeypatch.setattr(_boot_drive, "wait_for_start", started)
    assert pico_sdk.flash_kernel(build, "", 0, []) == rc
    assert made == [b"image"] * copies
    assert ("did not start" in capsys.readouterr().err) == bool(rc)
