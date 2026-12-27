"""The first-transfer script of the M5 run: it names only its own folder and leaves the card as it was."""
import hashlib
import importlib.util
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import xymodem as XM  # noqa: E402

spec = importlib.util.spec_from_file_location("serial_rx_first_transfer",
                                              REPO_ROOT / "tests/board/serial_rx_first_transfer.py")
script = importlib.util.module_from_spec(spec)
spec.loader.exec_module(script)

DIR = script.TEST_DIR


class Card:
    def __init__(self, existing=None, damage=None, board="m5stack-core"):
        self.files = dict(existing or {})
        self.dirs = set()
        self.damage = damage
        self.board = board
        self.commands = []

    def open(self): ...
    def close(self): ...

    def run(self, command, timeout=30.0):
        self.commands.append(command)
        if command == "cat /board.info":
            return f"board: {self.board}\n", 0
        if command == "cat /proc/mounts":
            return "/dev/mmcblk0p1 /sd vfat rw 0 0\n", 0
        if command == f"ls {DIR}":
            return "", 0 if DIR in self.dirs else 1
        if command == f"mkdir {DIR}":
            self.dirs.add(DIR)
            return "", 0
        if command.startswith("sha256sum "):
            out = [f"{hashlib.sha256(self.files[p]).hexdigest()}  {p}"
                   for p in command.split()[1:] if p in self.files]
            return "\n".join(out), 0
        if command == "stty":
            return "speed 115200 baud;\n", 0
        if command == f"rm -r {DIR}":
            self.dirs.discard(DIR)
            self.files = {k: v for k, v in self.files.items() if not k.startswith(DIR + "/")}
            return "", 0
        return "", 0

    def send_batch(self, command, files, baud, progress=None, fallback=None):
        assert command.startswith(f"cd {DIR} && ") and " && rb;" in command and "rb -y" not in command
        res = XM.BatchResult()
        for name, data in files:
            self.files[f"{DIR}/{name}"] = data[:-1] + b"?" if name == self.damage else data
            res.blocks += 1
        return res


def test_a_clean_transfer_passes_and_leaves_the_card_as_it_was():
    card = Card(existing={"/sd/.dbt-deploy.json": b"{}", "/sd/data/keep": b"k"})
    ok, report = script.run_transfer(card, script.payload(), lambda *_: None)
    assert ok, report
    assert card.files == {"/sd/.dbt-deploy.json": b"{}", "/sd/data/keep": b"k"}
    named = [c for c in card.commands if "/sd" in c and DIR not in c]
    assert named == []


def test_a_damaged_file_fails_the_run():
    card = Card(damage="a.bin")
    ok, report = script.run_transfer(card, script.payload(), lambda *_: None)
    assert not ok
    assert any(line.startswith("FAIL") and "a.bin" in line for line in report)
    assert DIR not in card.dirs


def test_an_existing_test_folder_is_never_reused():
    card = Card()
    card.dirs.add(DIR)
    ok, report = script.run_transfer(card, script.payload(), lambda *_: None)
    assert not ok and DIR in card.dirs
    assert not any(c.startswith("rm") for c in card.commands)


def test_another_board_is_refused_before_anything_is_written():
    card = Card(board="m5stack-cardputer")
    ok, _ = script.run_transfer(card, script.payload(), lambda *_: None)
    assert not ok and not card.dirs


def test_the_payload_has_an_exact_length_case_with_trailing_0x1a():
    names = dict(script.payload())
    assert names["sub/trailing.bin"].endswith(b"\x1a\x1a\x1a")
