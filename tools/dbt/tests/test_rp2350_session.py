"""The board session's port handling, run on pseudo-terminals standing in for the board's serial port: the port is
chosen by USB identity, and a command after which the board resets waits for the old port to go before it looks for
the new one (reopening the port that was about to leave raised on the PC)."""
import errno
import os
import select
import sys
import threading
import time
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tests" / "board" / "rp2350"))

import session  # noqa: E402
from check_log import check_boot_log, check_image_log  # noqa: E402


def listed(device, vid=0x2E8A, pid=0x0009, product="DuneOS bare image"):
    return SimpleNamespace(device=device, vid=vid, pid=pid, product=product)


def test_the_port_is_chosen_by_usb_identity_and_never_by_name():
    others = [listed("/dev/ttyACM0", 0x303A, 0x1001, "USB JTAG/serial debug unit"),
              listed("/dev/ttyACM1", 0x2E8A, 0x000F, "RP2350 Boot")]
    assert session.choose_port(None, lambda: others + [listed("/dev/ttyACM2")]) == "/dev/ttyACM2"
    with pytest.raises(SystemExit, match="no serial port"):
        session.choose_port(None, lambda: others)
    with pytest.raises(SystemExit, match="several"):
        session.choose_port(None, lambda: [listed("/dev/ttyACM2"), listed("/dev/ttyACM3")])
    with pytest.raises(SystemExit, match="not a DuneOS image"):
        session.choose_port("/dev/ttyACM0", lambda: others + [listed("/dev/ttyACM2")])
    assert session.choose_port("/dev/ttyACM2", lambda: [listed("/dev/ttyACM2")]) == "/dev/ttyACM2"


class PtyPort:
    """The PC side of a pseudo-terminal; a read after the board side closed fails like the real port's."""

    def __init__(self, path, fd):
        self.port, self.fd = path, fd

    def write(self, data):
        os.write(self.fd, data)

    def read(self, size):
        ready, _, _ = select.select([self.fd], [], [], 0.2)
        return os.read(self.fd, size) if ready else b""

    def close(self):
        os.close(self.fd)


class Board:
    """Two instances of a board that resets: the first answers a command and goes away, the second comes up later."""

    def __init__(self, gap_s):
        self.gap_s = gap_s
        self.ports = {}
        self.listing = []
        self.opened = []
        self.dead = set()
        self.master = {}
        for name in ("/fake/1", "/fake/2"):
            master, slave = os.openpty()
            self.master[name] = master
            self.ports[name] = slave
        self.listing = ["/fake/1"]
        self.thread = threading.Thread(target=self.run, daemon=True)

    def comports(self):
        return [listed(p) for p in self.listing]

    def opener(self, path):
        self.opened.append(path)
        if path not in self.ports or path not in self.listing or path in self.dead:
            raise OSError(errno.ENOENT, "no such port", path)
        return PtyPort(path, self.ports[path])

    def run(self):
        command = os.read(self.master["/fake/1"], 100)
        os.write(self.master["/fake/1"], b"reply to " + command)
        time.sleep(0.3)
        self.dead.add("/fake/1")
        os.close(self.master["/fake/1"])
        time.sleep(self.gap_s)
        self.listing = []
        time.sleep(self.gap_s)
        self.listing = ["/fake/2"]
        time.sleep(0.2)
        os.write(self.master["/fake/2"], b"=== FAULT REPORT ===\r\nready: type help\r\n")


@pytest.mark.parametrize("gap", [0.05, 0.6])
def test_a_command_that_resets_the_board_waits_for_the_old_port_to_go_then_for_the_new_one(gap):
    board = Board(gap)
    ser = board.opener("/fake/1")
    board.thread.start()
    new, before = session.reset_through(ser, b"fault bad\r", 10, board.comports, board.opener)
    assert before.startswith("reply to fault bad")
    assert new.port == "/fake/2"
    assert "=== FAULT REPORT ===" in session._read_until(new, "ready: type help", 5)
    board.thread.join()


def test_a_board_that_never_resets_is_a_named_failure_not_a_hang():
    board = Board(0.05)
    ser = board.opener("/fake/1")
    os.write(board.master["/fake/1"], b"")
    with pytest.raises(SystemExit, match="did not reset"):
        session.wait_gone(ser, b"fault bad\r", 1, board.comports)


def test_a_log_of_another_board_is_refused():
    log = "board waveshare-rp2350-lcd-147\r\n"
    assert check_boot_log(log, audio_pins=(), board="waveshare-rp2350-lcd-147") == \
        [p for p in check_boot_log(log, audio_pins=()) ]
    assert any("wrong board" in p for p in check_boot_log(log, audio_pins=(), board="waveshare-rp2350-touch-lcd-28"))
    assert any("wrong board" in p for p in check_image_log("image contract, built x\r\n", "contract",
                                                          "waveshare-rp2350-lcd-147"))
