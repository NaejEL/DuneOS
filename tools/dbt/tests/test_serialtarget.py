"""SERIAL-RX-01 AC6: the serial SD target on a fake board.

A FakeLink stands for the shell and the card behind it: it answers the few commands dbt types,
keeps the card as a dict and records every command, so the tests can say what dbt named and
what it never did (list a folder, name a file it did not write).
"""
import argparse
import hashlib
import json
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_reset as BR  # noqa: E402
from dbt import requires, sdtarget, serial_ports as SP, shell, serialtarget as ST  # noqa: E402
from dbt import xymodem as XM  # noqa: E402
from dbt.sdtarget import DeployError, Inputs, MtpDevice, resolve_target  # noqa: E402
from dbt.tests.shell_fakes import Bench, Clock, FakeBoard  # noqa: E402

CORE = "m5stack-core"


class FakeLink:
    def __init__(self, card=None, board=CORE, mounted=True):
        self.card = dict(card or {})
        self.board, self.mounted = board, mounted
        self.commands: list[str] = []
        self.batches: list[list[str]] = []
        self.corrupt: dict[str, int] = {}      # rel -> deliveries to damage
        self.lose_port_after: int | None = None
        self.baud_seen: list[int] = []
        self.always_fail: set[str] = set()     # rb stops on this file every time (a full card)
        self.stop_once: str | None = None      # ... or only the first time

    def open(self):
        self.commands.append("<open>")

    def port_name(self):
        return "/dev/ttyUSB0"

    def close(self):
        self.commands.append("<close>")

    def run(self, command, timeout=30.0):
        self.commands.append(command)
        if command == "cat /board.info":
            return f"board: {self.board}\npsram: 0\n", 0
        if command == "cat /proc/mounts":
            return ("/dev/mtdblock3 / littlefs rw 0 0\n" + ("/dev/mmcblk0p1 /sd vfat rw 0 0\n" if self.mounted else "")), 0
        if command.startswith("cat /sd/"):
            data = self.card.get(command[len("cat /sd/"):])
            return (data.decode(), 0) if data is not None else ("cat: No such file or directory", 1)
        if command.startswith("sha256sum "):
            out = []
            for path in command.split()[1:]:
                data = self.card.get(path[len("/sd/"):])
                if data is not None:
                    out.append(f"{hashlib.sha256(data).hexdigest()}  {path}")
            return "\n".join(out) + "\n", 0 if len(out) == len(command.split()) - 1 else 1
        if command.startswith("wc -c /sd/"):
            data = self.card.get(command[len("wc -c /sd/"):])
            return (f"{len(data)} {command[5:]}\n", 0) if data is not None else ("wc: No such file or directory", 1)
        if command.startswith("rm -f /sd/"):
            self.card.pop(command[len("rm -f /sd/"):], None)
            return "", 0
        if command.startswith("rm /sd/"):
            self.card.pop(command[len("rm /sd/"):], None)
            return "", 0
        return "", 0

    def send_batch(self, command, files, baud, progress=None, fallback=None):
        self.commands.append(f"<rb {command}>")
        self.baud_seen.append(baud)
        self.batches.append([n for n, _ in files])
        result = XM.BatchResult()
        for i, (name, data) in enumerate(files):
            if name in self.always_fail or name == self.stop_once:
                self.stop_once = None if name == self.stop_once else self.stop_once
                result.failed[name] = "the card is full"
                for later, _ in files[i + 1:]:
                    result.failed[later] = "not sent: the batch stopped"
                break
            if self.lose_port_after is not None and i >= self.lose_port_after:
                raise DeployError("lost the port while sending")
            if self.corrupt.get(name):
                self.corrupt[name] -= 1
                data = data[:-1] + b"?" if data else b"?"
            self.card[name] = data
            result.sent.append(name)
            result.blocks += max(1, len(data) // 1024)
        return result


def make(link=None, **kw):
    link = link or FakeLink()
    return link, ST.SerialTarget(link, say=lambda *_: None, **kw)


def tree(tmp_path, files):
    root = tmp_path / "tree"
    for rel, data in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    return root


def push(target, root, files):
    for rel in files:
        target.put_file(rel, root / rel)


FILES = {"bin/a.dap": b"a" * 3000, "share/app/data.bin": b"d" * 100, "etc/x.txt": b"x"}


# ----- which board gets this target ---------------------------------------------

def _board(name):
    return requires.load_board_cfg(name, REPO_ROOT)


def test_only_a_uart_board_without_usb_transfer_is_a_serial_board():
    assert ST.serial_capable(_board("m5stack-core"))
    assert not ST.serial_capable(_board("m5stack-cardputer"))
    assert not ST.serial_capable(_board("lilygo-t-embed-cc1101"))
    assert not ST.serial_capable({"board": {"console": "uart", "usb": {"mtp": {"backend": "sd"}}}})
    assert not ST.serial_capable({"board": {"console": "uart", "usb": {"msc": {}}}})
    assert not ST.serial_capable({"board": {"console": "uart", "usb": {"mtp": {}}}})
    assert ST.serial_capable({"board": {"console": "uart"}})
    assert not ST.serial_capable({"board": {"console": "none"}})


CARDPUTER = MtpDevice(3, 2, sdtarget.DEVICE_ID_VID, sdtarget.DEVICE_ID_PID, "s")


def test_a_serial_board_goes_to_the_serial_shell_never_to_an_mtp_device():
    choice = resolve_target(None, None, Inputs(mtp_devices=[CARDPUTER], serial_board=True))
    assert choice.kind == "serial" and choice.device is None


def test_the_order_is_path_then_mounted_card_then_hint_then_serial():
    assert resolve_target("/x", None, Inputs(serial_board=True)).kind == "dir"
    mounted = Inputs(serial_board=True, marker_volumes=["/media/sd"])
    assert resolve_target(None, None, mounted).path == "/media/sd"
    hint = Inputs(serial_board=True, sd_hint="/mnt/card")
    assert resolve_target(None, None, hint, is_dir=lambda p: True).path == "/mnt/card"
    assert resolve_target(None, None, hint, is_dir=lambda p: False).kind == "serial"


def test_serial_can_be_forced_and_mtp_is_refused_on_a_serial_board():
    assert resolve_target(None, None, Inputs(mtp_devices=[CARDPUTER]), serial="").kind == "serial"
    assert resolve_target(None, None, Inputs(), serial="/dev/ttyUSB1").path == "/dev/ttyUSB1"
    refused = resolve_target(None, "", Inputs(serial_board=True))
    assert refused.refusal and "serial" in refused.refusal


def test_other_boards_keep_their_choice():
    choice = resolve_target(None, None, Inputs(mtp_devices=[CARDPUTER]))
    assert choice.kind == "mtp"


class Exploding:
    def detect(self):
        raise AssertionError("an MTP device was probed for a serial board")

    def open(self, device):
        raise AssertionError("an MTP device was opened for a serial board")


def test_open_target_never_touches_mtp_for_the_m5(monkeypatch, tmp_path, capsys):
    monkeypatch.setattr(sdtarget, "gather_directories", lambda: Inputs())
    monkeypatch.setattr(sdtarget, "default_board", lambda: CORE)
    sdtarget.set_provider(Exploding())
    try:
        args = argparse.Namespace(to=None, mtp=None, serial=None, force=False, port=None, baud=None)
        target = sdtarget.open_target(args, auto=True)
    finally:
        sdtarget.set_provider(None)
    assert isinstance(target, ST.SerialTarget)
    assert "serial shell" in capsys.readouterr().out


def test_a_profile_board_decides_not_the_active_one(monkeypatch, tmp_path):
    monkeypatch.setattr(sdtarget, "gather_directories", lambda: Inputs())
    monkeypatch.setattr(sdtarget, "default_board", lambda: "m5stack-cardputer")
    sdtarget.set_provider(Exploding())
    try:
        args = argparse.Namespace(to=None, mtp=None, serial=None, force=False, port=None, baud=None)
        target = sdtarget.open_target(args, auto=True, board=CORE)
    finally:
        sdtarget.set_provider(None)
    assert isinstance(target, ST.SerialTarget) and target.expected_board == CORE


# ----- which port ------------------------------------------------------------------

def bridge(device, n=1):
    return SP.PortRecord(device, 0x10C4, 0xEA60, f"S{n}", None, f"1-{n}", n)


def test_the_only_bridge_is_chosen_and_two_are_refused():
    one = ST.pick_port([bridge("/dev/ttyUSB0")], None, None, None)
    assert one.device == "/dev/ttyUSB0" and not one.refusal
    two = ST.pick_port([bridge("/dev/ttyUSB0"), bridge("/dev/ttyUSB1", 2)], None, None, None)
    assert two.refusal and "/dev/ttyUSB0" in two.refusal and "/dev/ttyUSB1" in two.refusal
    assert "--port" in two.refusal
    assert ST.pick_port([], None, None, None).refusal
    assert ST.pick_port([bridge("/dev/ttyUSB0"), bridge("/dev/ttyUSB1", 2)],
                        "/dev/ttyUSB1", None, None).device == "/dev/ttyUSB1"
    configured = ST.pick_port([bridge("/dev/ttyUSB0"), bridge("/dev/ttyUSB1", 2)],
                              None, "/dev/ttyUSB1", None)
    assert configured.device == "/dev/ttyUSB1" and not configured.refusal


def test_a_native_usb_board_is_not_taken_for_a_bridge():
    cdc = SP.PortRecord("/dev/ttyACM0", 0x303A, 0x4DAE, "x", None, "1-3", 3)
    assert ST.pick_port([cdc], None, None, None).refusal


# ----- the board and the card -------------------------------------------------------

def test_another_board_is_refused_before_anything_is_written(tmp_path):
    link, target = make(FakeLink(board="m5stack-cardputer"), expected_board=CORE)
    root = tree(tmp_path, FILES)
    with pytest.raises(DeployError, match="m5stack-cardputer"):
        push(target, root, FILES)
        target.close()
    assert link.batches == [] and not any(c.startswith("rm") for c in link.commands)


def test_a_missing_card_is_refused(tmp_path):
    link, target = make(FakeLink(mounted=False), expected_board=CORE)
    with pytest.raises(DeployError, match="no SD card"):
        target.put_file("a", tree(tmp_path, {"a": b"1"}) / "a")
    assert link.batches == []


def test_a_second_session_is_refused_by_the_port_lock(monkeypatch, tmp_path):
    clock = Clock()
    board = FakeBoard(clock)
    record = bridge("/dev/ttyUSB0")
    Bench(monkeypatch, tmp_path, board, [record], clock)

    def locate():
        return SP.Resolution(device="/dev/ttyUSB0", record=record, cls=SP.CLASS_OTHER)

    seams = BR.Seams()
    seams.sleep, seams.monotonic = clock.sleep, clock.monotonic
    seams.list_records = lambda: [record]
    with shell.device_lock(SP.usb_port_path(record.location) or "/dev/ttyUSB0"):
        link = ST.SessionLink(locate, seams)
        with pytest.raises(DeployError, match="another dbt shell session"):
            link.open()


# ----- what is sent -------------------------------------------------------------------

def test_a_tree_goes_in_one_session_and_every_file_is_checked(tmp_path):
    link, target = make(expected_board=CORE)
    root = tree(tmp_path, FILES)
    push(target, root, FILES)
    assert link.batches == []                    # nothing moves until it is all known
    target.close()
    assert sorted(target.sent) == sorted(FILES)
    assert len(link.batches) == 2                # the files, then the manifest alone and last
    assert sorted(link.batches[0]) == sorted(FILES)
    assert link.batches[1] == [sdtarget.MANIFEST_NAME]
    assert all(link.card[r] == d for r, d in FILES.items())
    assert set(link.baud_seen) == {ST.FAST_BAUD}
    assert any(c.startswith("sha256sum") for c in link.commands)
    typed = [c for c in link.commands if c.startswith("<rb ")][0]
    assert "cd /sd && stty 460800 && rb -y; stty 115200" in typed and typed.startswith("<rb cd /sd && ")
    manifest = json.loads(link.card[sdtarget.MANIFEST_NAME])
    assert sorted(manifest["files"]) == sorted(FILES)


def test_the_line_goes_back_to_115200_in_the_typed_command_for_any_rate(tmp_path):
    link, target = make(baud=921600)
    root = tree(tmp_path, {"a": b"1"})
    push(target, root, ["a"])
    target.close()
    typed = [c for c in link.commands if c.startswith("<rb ")][0]
    assert "stty 921600 && rb -y; stty 115200" in typed
    link2, target2 = make(baud=115200)
    push(target2, root, ["a"])
    target2.close()
    typed = [c for c in link2.commands if c.startswith("<rb ")][0]
    assert "stty" not in typed and "rb -y" in typed


def test_an_unchanged_tree_sends_no_file(tmp_path):
    link, target = make()
    root = tree(tmp_path, FILES)
    push(target, root, FILES)
    target.close()
    link2 = FakeLink(card=link.card)
    again = ST.SerialTarget(link2, say=lambda *_: None)
    push(again, root, FILES)
    again.close()
    assert again.sent == [] and sorted(again.skipped) == sorted(FILES)
    assert link2.batches == []                   # nothing to send, the manifest is the same
    assert not any(c.startswith("sha256sum") and "bin/a.dap" in c for c in link2.commands)


def test_one_changed_file_sends_one_file(tmp_path):
    link, target = make()
    root = tree(tmp_path, FILES)
    push(target, root, FILES)
    target.close()
    (root / "etc/x.txt").write_bytes(b"changed")
    link2 = FakeLink(card=link.card)
    again = ST.SerialTarget(link2, say=lambda *_: None)
    push(again, root, FILES)
    again.close()
    assert again.sent == ["etc/x.txt"]
    assert link2.card["etc/x.txt"] == b"changed"


def test_force_sends_everything_without_asking_the_card(tmp_path):
    link, target = make()
    root = tree(tmp_path, FILES)
    push(target, root, FILES)
    target.close()
    link2 = FakeLink(card=link.card)
    again = ST.SerialTarget(link2, force=True, say=lambda *_: None)
    push(again, root, FILES)
    again.close()
    assert sorted(again.sent) == sorted(FILES)


def test_a_file_already_on_the_card_is_not_sent_again_after_an_interrupted_deploy(tmp_path):
    root = tree(tmp_path, FILES)
    link = FakeLink()
    link.lose_port_after = 2
    first = ST.SerialTarget(link, say=lambda *_: None)
    push(first, root, FILES)
    with pytest.raises(DeployError):
        first.close()
    assert len(link.card) == 2                   # two files made it, their manifest did not

    link2 = FakeLink(card=link.card)
    second = ST.SerialTarget(link2, say=lambda *_: None)
    push(second, root, FILES)
    second.close()
    assert len(second.skipped) == 2 and len(second.sent) == 1
    assert sorted(link2.batches[0]) == sorted(set(FILES) - set(second.skipped))
    assert link2.batches[-1] == [sdtarget.MANIFEST_NAME]


def test_a_checksum_mismatch_is_removed_sent_once_more_then_reported(tmp_path):
    root = tree(tmp_path, FILES)
    link = FakeLink()
    link.corrupt = {"bin/a.dap": 1}
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, FILES)
    target.close()
    assert "bin/a.dap" in target.sent and not target.failed
    assert link.card["bin/a.dap"] == FILES["bin/a.dap"]
    assert "rm /sd/bin/a.dap" in link.commands
    assert link.batches[1] == ["bin/a.dap"]

    link = FakeLink()
    link.corrupt = {"bin/a.dap": 2}
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, FILES)
    target.close()
    assert [r for r, _ in target.failed] == ["bin/a.dap"]
    assert "bin/a.dap" not in link.card
    manifest = json.loads(link.card[sdtarget.MANIFEST_NAME])
    assert "bin/a.dap" not in manifest["files"]
    assert "1 failed" in target.summary()


# ----- the personal files of the card ---------------------------------------------------

def test_dbt_never_lists_the_card_nor_names_a_file_it_did_not_write(tmp_path):
    card = {"mine/photo.jpg": b"p", "notes.txt": b"n", "share/app/old.bin": b"o"}
    manifest = {"version": 1, "files": {"share/app/old.bin": {
        "size": 1, "sha256": hashlib.sha256(b"o").hexdigest(), "app": "app"}}}
    card[sdtarget.MANIFEST_NAME] = json.dumps(manifest).encode()
    link = FakeLink(card=card)
    target = ST.SerialTarget(link, say=lambda *_: None)
    root = tree(tmp_path, {"share/app/new.bin": b"new"})
    push(target, root, ["share/app/new.bin"])
    removed = target.sweep_app("app", {"share/app/new.bin"})
    target.close()
    assert removed == ["share/app/old.bin"]
    assert "photo" not in " ".join(link.commands) and "notes.txt" not in " ".join(link.commands)
    assert "mine" not in " ".join(link.commands)
    assert link.card["mine/photo.jpg"] == b"p" and link.card["notes.txt"] == b"n"
    for command in link.commands:
        assert command.split()[0] not in ("ls", "find", "du", "df", "tree")
        assert not command.startswith("rm") or command == "rm /sd/share/app/old.bin"


def test_a_system_deploy_flow_opens_one_rb_session(tmp_path, monkeypatch):
    """copy_tree_to_card, sweep_stale_data, the init.yaml and finish_target, as cmd_system_deploy
    runs them: the sweep must not send what is queued, nor init.yaml and the manifest a second batch."""
    from dbt import system
    monkeypatch.setattr(system.profile_groups, "apps_flash", lambda p: ["app"])
    monkeypatch.setattr(system.profile_groups, "apps_sd", lambda p: [])
    old = {"version": 1, "files": {"share/app/old.bin": {
        "size": 1, "sha256": hashlib.sha256(b"o").hexdigest(), "app": "app"}}}
    link = FakeLink(card={"share/app/old.bin": b"o",
                          sdtarget.MANIFEST_NAME: json.dumps(old).encode()})
    target = ST.SerialTarget(link, say=lambda *_: None)
    stage = tree(tmp_path, {"share/app/new.bin": b"new", "etc/a.txt": b"a"})
    assert system.copy_tree_to_card(stage, target) is None
    assert system.sweep_stale_data(stage, target, {}) == ["share/app/old.bin"]
    assert target.put_bytes("init.yaml", b"services: []\n") == "written"
    assert sdtarget.finish_target(target) is False
    assert len(link.batches) == 2
    assert sorted(link.batches[0]) == sorted(["share/app/new.bin", "etc/a.txt", "init.yaml"])
    assert link.batches[1] == [sdtarget.MANIFEST_NAME]
    assert "share/app/old.bin" not in link.card
    assert link.card["init.yaml"] == b"services: []\n"


def test_an_unchanged_system_deploy_sends_only_init_yaml_in_one_session(tmp_path, monkeypatch):
    from dbt import system
    monkeypatch.setattr(system.profile_groups, "apps_flash", lambda p: ["app"])
    monkeypatch.setattr(system.profile_groups, "apps_sd", lambda p: [])
    stage = tree(tmp_path, {"share/app/new.bin": b"new"})

    def run(link):
        target = ST.SerialTarget(link, say=lambda *_: None)
        system.copy_tree_to_card(stage, target)
        system.sweep_stale_data(stage, target, {})
        target.put_bytes("init.yaml", b"services: []\n")
        sdtarget.finish_target(target)

    first = FakeLink()
    run(first)
    second = FakeLink(card=first.card)
    run(second)
    assert len(first.batches) == 2
    assert second.batches[0] == ["init.yaml"]


def test_an_unrecorded_file_the_deploy_overwrites_is_asked_for_by_name_only(tmp_path):
    link = FakeLink(card={"bin/a.dap": b"unknown"})
    target = ST.SerialTarget(link, say=lambda *_: None)
    root = tree(tmp_path, {"bin/a.dap": b"new"})
    push(target, root, ["bin/a.dap"])
    target.close()
    assert [c for c in link.commands if c.startswith("sha256sum")][0] == "sha256sum /sd/bin/a.dap"
    assert link.card["bin/a.dap"] == b"new"


# ----- the icons, names, progress ---------------------------------------------------------

def test_single_icon_images_are_left_out_when_the_pack_carries_them(tmp_path):
    files = {"share/icons/dune/32/a.dr": b"1", "share/icons/dune/icons.pack": b"PACK",
             "share/icons/other/32/b.dr": b"2"}
    link, target = make()
    push(target, tree(tmp_path, files), sorted(files))
    target.close()
    assert sorted(link.batches[0]) == ["share/icons/dune/icons.pack", "share/icons/other/32/b.dr"]
    assert target.omitted == ["share/icons/dune/32/a.dr"]
    assert "not sent" in target.summary()


def test_a_name_the_shell_would_misread_is_reported_failed(tmp_path):
    files = {"my file.txt": b"1", "a;b": b"2", "ok.txt": b"3", "n" * 129: b"4"}
    link, target = make()
    root = tmp_path / "t"
    root.mkdir()
    for rel, data in files.items():
        (root / rel.replace("/", "_")).write_bytes(data)
        target.put_file(rel, root / rel.replace("/", "_"))
    target.close()
    assert sorted(r for r, _ in target.failed) == sorted(["my file.txt", "a;b", "n" * 129])
    assert "ok.txt" in target.sent


def test_the_card_cannot_be_read_back_over_serial():
    _, target = make()
    with pytest.raises(DeployError, match="serial"):
        target.get_file("share/x")


def test_progress_shows_bytes_and_time_left():
    line = ST.format_progress(1000, 4000, 30.0)
    assert "1000/4000" in line and "25%" in line and "1:30 left" in line
    assert "left" not in ST.format_progress(4000, 4000, 30.0)


# ----- the rate ---------------------------------------------------------------------------

class _Ser:
    def __init__(self):
        self.baudrate = 115200
        self.log = []

    def write(self, data):
        self.log.append(bytes(data))


class _FakeSender:
    answers_at = 115200
    seen: list = []

    def __init__(self, ser, progress=None, now=None, sleep=None):
        self.ser = ser

    def wait_start(self, timeout):
        _FakeSender.seen.append(self.ser.baudrate)
        return self.ser.baudrate == _FakeSender.answers_at

    def send_batch(self, files):
        result = XM.BatchResult()
        result.sent = [n for n, _ in files]
        return result


def _link(monkeypatch, tmp_path):
    clock = Clock()
    board = FakeBoard(clock)
    record = bridge("/dev/ttyUSB0")
    bench = Bench(monkeypatch, tmp_path, board, [record], clock)
    seams = BR.Seams()
    seams.sleep, seams.monotonic = clock.sleep, clock.monotonic
    seams.list_records = lambda: [record]
    seams.serial_factory = bench.open_serial
    link = ST.SessionLink(lambda: SP.Resolution(device="/dev/ttyUSB0", record=record,
                                                cls=SP.CLASS_OTHER), seams, say=lambda *_: None)
    return link, board


def test_when_460800_is_not_answered_the_transfer_is_retried_at_115200(monkeypatch, tmp_path):
    link, board = _link(monkeypatch, tmp_path)
    monkeypatch.setattr(XM, "Sender", _FakeSender)
    _FakeSender.seen, _FakeSender.answers_at = [], 115200
    link.open()
    ser = link.session.ser
    result = link.send_batch("cd /sd; stty 460800; rb -y; stty 115200", [("a", b"1")], 460800)
    assert _FakeSender.seen == [460800, 115200]
    assert result.sent == ["a"]
    assert ser.baudrate == 115200
    link.close()


def test_a_board_that_answers_at_460800_is_not_asked_again(monkeypatch, tmp_path):
    link, board = _link(monkeypatch, tmp_path)
    monkeypatch.setattr(XM, "Sender", _FakeSender)
    _FakeSender.seen, _FakeSender.answers_at = [], 460800
    link.open()
    link.send_batch("rb -y", [("a", b"1")], 460800)
    assert _FakeSender.seen == [460800]
    assert link.session.ser.baudrate == 115200
    link.close()


def test_when_nothing_answers_at_either_rate_every_file_is_reported_and_the_line_returns(monkeypatch, tmp_path):
    link, board = _link(monkeypatch, tmp_path)
    monkeypatch.setattr(XM, "Sender", _FakeSender)
    _FakeSender.seen, _FakeSender.answers_at = [], 0
    link.open()
    result = link.send_batch("rb -y", [("a", b"1"), ("b", b"2")], 460800)
    assert sorted(result.failed) == ["a", "b"] and not result.sent
    assert link.session.ser.baudrate == 115200
    assert bytes([XM.CAN]) * 5 in link.session.ser.board.writes
    link.close()


def test_a_board_left_at_460800_is_cancelled_there_then_asked_again_at_115200(monkeypatch, tmp_path):
    link, board = _link(monkeypatch, tmp_path)
    calls = []

    class Third(_FakeSender):
        def wait_start(self, timeout):
            calls.append(self.ser.baudrate)
            return len(calls) == 3

    monkeypatch.setattr(XM, "Sender", Third)
    link.open()
    ser = link.session.ser
    typed = []
    real_write = link.session._write
    monkeypatch.setattr(link.session, "_write", lambda b: (typed.append(bytes(b)), real_write(b))[1])
    result = link.send_batch("cd /sd; stty 460800; rb -y; stty 115200", [("a", b"1")], 460800,
                             fallback="cd /sd; rb -y")
    assert calls == [460800, 115200, 115200]
    assert result.sent == ["a"]
    assert b"cd /sd; rb -y\r\n" in typed
    assert ser.baudrate == 115200
    link.close()


def test_a_shell_that_never_comes_back_is_a_deploy_error_not_a_traceback(monkeypatch, tmp_path):
    link, board = _link(monkeypatch, tmp_path)
    monkeypatch.setattr(XM, "Sender", _FakeSender)
    _FakeSender.seen, _FakeSender.answers_at = [], 115200
    link.open()

    def silent(budget=None):
        raise shell.NoPrompt("ERROR: no shell prompt")

    monkeypatch.setattr(link.session, "wait_prompt", silent)
    with pytest.raises(DeployError, match="no shell prompt"):
        link._leave()
    link.close()


# ----- verifier round 2 ----------------------------------------------------------------------

def test_a_sha256sum_batch_never_holds_more_than_fifteen_files():
    link, target = make()
    names = [f"a/{i}" for i in range(40)]
    target._sums(names)
    asked = [c for c in link.commands if c.startswith("sha256sum")]
    assert len(asked) == 3
    assert all(len(c.split()) - 1 <= ST.SUM_OPERANDS for c in asked)
    assert sum(len(c.split()) - 1 for c in asked) == 40


def test_a_port_lost_mid_transfer_is_a_deploy_error_not_a_traceback():
    class Lost:
        def wait_prompt(self, *a):
            raise OSError(5, "device reports readiness to read but returned no data")

    link = ST.SessionLink.__new__(ST.SessionLink)
    link.session, link.seams, link.say = Lost(), BR.Seams(), lambda *_: None
    with pytest.raises(DeployError, match="serial port was lost"):
        link.send_batch("rb -y", [("a", b"1")], 115200)


def test_baud_alone_forces_the_serial_target(monkeypatch):
    monkeypatch.setattr(sdtarget, "gather", lambda **kw: Inputs())
    monkeypatch.setattr(sdtarget, "default_board", lambda: "m5stack-cardputer")
    args = argparse.Namespace(to=None, mtp=None, serial=None, force=False, port=None, baud=115200)
    target = sdtarget.open_target(args, auto=False)
    assert isinstance(target, ST.SerialTarget) and target.baud == 115200


# ----- a batch that stops midway never deletes what it did not receive -------------------------

def test_a_batch_that_stops_midway_touches_nothing_it_did_not_receive(tmp_path):
    files = {"a": b"a" * 10, "b": b"b" * 10, "c": b"c" * 10}
    root = tree(tmp_path, files)
    old = {"b": b"old b", "c": b"old c", "init.yaml": b"boot"}
    link = FakeLink(card=old)
    link.stop_once = "b"
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, files)
    target.close()
    assert not target.failed
    assert not [c for c in link.commands if c.startswith("rm /sd/")]
    assert link.card["init.yaml"] == b"boot"
    assert link.batches[1][-1] == "b" and "c" in link.batches[1]


def test_a_file_that_always_fails_goes_last_and_does_not_block_the_others(tmp_path):
    files = {"a": b"a" * 10, "b": b"b" * 10, "c": b"c" * 10}
    root = tree(tmp_path, files)
    link = FakeLink(card={"b": b"old b", "c": b"old c"})
    link.always_fail = {"b"}
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, files)
    target.close()
    assert [r for r, _ in target.failed] == ["b"]
    assert link.card["a"] == files["a"] and link.card["c"] == files["c"]
    assert link.card["b"] == b"old b"
    assert not [c for c in link.commands if c.startswith("rm /sd/")]
    assert not [c for c in link.commands if c.startswith("rm -f /sd/b")]


def test_the_files_of_a_stopped_batch_are_never_removed_even_when_the_card_checksum_differs(tmp_path):
    link = FakeLink(card={"x": b"old"})
    link.always_fail = {"x"}
    target = ST.SerialTarget(link, say=lambda *_: None)
    target.put_bytes("x", b"new")
    target.flush()
    assert link.card["x"] == b"old"


# ----- names read from the card's manifest ---------------------------------------------------

def test_a_manifest_name_the_shell_would_misread_is_never_typed(tmp_path):
    link = FakeLink()
    target = ST.SerialTarget(link, say=lambda *_: None)
    for bad in ("../etc/x", "a/../../b", "/init.yaml", "a b", "x;rm -rf /", "$(x)"):
        with pytest.raises(sdtarget.SendError):
            target._delete(bad)
    assert not [c for c in link.commands if c.startswith("rm")]


# ----- an unreadable manifest is never replaced ---------------------------------------------------

def test_a_manifest_that_cannot_be_read_is_not_overwritten(tmp_path):
    link = FakeLink(card={sdtarget.MANIFEST_NAME: b"{not json"})
    target = ST.SerialTarget(link, say=lambda *_: None)
    root = tree(tmp_path, {"a": b"1"})
    push(target, root, ["a"])
    target.close()
    assert link.card[sdtarget.MANIFEST_NAME] == b"{not json"
    assert any(r == sdtarget.MANIFEST_NAME for r, _ in target.failed)
    assert link.card["a"] == b"1"


def test_a_failed_read_of_the_manifest_stops_the_deploy_before_anything_is_written(tmp_path):
    class Broken(FakeLink):
        def run(self, command, timeout=30.0):
            if command.startswith("cat /sd/.dbt"):
                return "cat: read error", 1
            return super().run(command, timeout)

    link = Broken()
    target = ST.SerialTarget(link, say=lambda *_: None)
    root = tree(tmp_path, {"a": b"1"})
    with pytest.raises(DeployError):
        push(target, root, ["a"])
    assert not link.batches


def test_a_telnet_shell_never_inherits_the_serial_console():
    src = (REPO_ROOT / "apps/system/telnetd/telnetd.c").read_text()
    assert 'unsetenv("TTY")' in src


# ----- a .part that is not dbt's is never removed ------------------------------------------------

def test_an_owners_part_file_is_left_alone_and_the_file_is_reported(tmp_path):
    files = {"a": b"a" * 10, "b": b"b" * 10}
    root = tree(tmp_path, files)
    link = FakeLink(card={"b.part": b"owner's own notes"})
    link.stop_once = "b"
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, files)
    target.close()
    assert link.card["b.part"] == b"owner's own notes"
    assert not [c for c in link.commands if c.startswith("rm")]
    assert [r for r, _ in target.failed] == ["b"]
    assert "b.part" in target.failed[0][1] and "not touched" in target.failed[0][1]
    assert link.card["a"] == files["a"]
    assert "b" not in json.loads(link.card[sdtarget.MANIFEST_NAME])["files"]


def test_a_part_that_is_the_start_of_the_file_being_sent_is_removed_before_the_retry(tmp_path):
    files = {"a": b"a" * 10, "b": b"b" * 10}
    root = tree(tmp_path, files)
    link = FakeLink(card={"b.part": b"bbbb"})
    link.stop_once = "b"
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, files)
    target.close()
    assert not target.failed
    assert "b.part" not in link.card
    assert link.card["b"] == files["b"]


# ----- the manifest goes last and vouches only for what is on the card ----------------------------

def test_the_manifest_never_lists_a_file_that_was_not_confirmed(tmp_path):
    files = {"a": b"a" * 10, "b": b"b" * 10}
    root = tree(tmp_path, files)
    link = FakeLink()
    link.always_fail = {"b"}
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, files)
    target.close()
    assert link.batches[-1] == [sdtarget.MANIFEST_NAME]
    assert all(sdtarget.MANIFEST_NAME not in b for b in link.batches[:-1])
    assert set(json.loads(link.card[sdtarget.MANIFEST_NAME])["files"]) == {"a"}


def test_the_manifest_is_the_last_thing_sent_even_after_a_retry(tmp_path):
    files = {"a": b"a" * 10, "b": b"b" * 10, "c": b"c" * 10}
    root = tree(tmp_path, files)
    link = FakeLink()
    link.stop_once = "a"
    target = ST.SerialTarget(link, say=lambda *_: None)
    push(target, root, files)
    target.close()
    assert not target.failed
    assert link.batches[-1] == [sdtarget.MANIFEST_NAME]
    assert sum(sdtarget.MANIFEST_NAME in b for b in link.batches) == 1


# ----- an unreadable manifest is never replaced, through close() -----------------------------------

def test_a_manifest_read_that_raised_is_never_replaced_by_close_after_an_abort(tmp_path):
    good = json.dumps({"version": 1, "files": {"keep": {
        "size": 1, "sha256": hashlib.sha256(b"k").hexdigest()}}}).encode()

    class Broken(FakeLink):
        def run(self, command, timeout=30.0):
            if command.startswith("cat /sd/.dbt"):
                return "cat: read error", 1
            return super().run(command, timeout)

    link = Broken(card={"keep": b"k", sdtarget.MANIFEST_NAME: good})
    target = ST.SerialTarget(link, say=lambda *_: None)
    with pytest.raises(DeployError):
        target.put_bytes("x", b"new")
        target.flush()
    sdtarget.finish_target(target)
    assert link.card[sdtarget.MANIFEST_NAME] == good
    assert target.manifest_unreadable


def test_the_base_target_also_refuses_to_replace_a_manifest_it_could_not_read(tmp_path):
    class Dir(sdtarget.Target):
        def __init__(self):
            super().__init__()
            self.written = []

        def _read_root(self, rel):
            raise DeployError("read error")

        def put_bytes(self, rel, data):
            self.written.append(rel)
            return "written"

    t = Dir()
    with pytest.raises(DeployError):
        t._load_entries()
    t.close()
    assert sdtarget.MANIFEST_NAME not in t.written


# ----- an old manifest entry with an unsafe name -------------------------------------------------

def test_a_stale_manifest_entry_with_an_unsafe_name_is_dropped_once(tmp_path):
    sha = hashlib.sha256(b"x").hexdigest()
    old = {"version": 1, "files": {"../evil": {"size": 1, "sha256": sha},
                                   "a b": {"size": 1, "sha256": sha}}}
    link = FakeLink(card={sdtarget.MANIFEST_NAME: json.dumps(old).encode()})
    target = ST.SerialTarget(link, say=lambda *_: None)
    root = tree(tmp_path, {"a": b"1"})
    push(target, root, ["a"])
    target.close()
    assert not target.failed
    assert set(json.loads(link.card[sdtarget.MANIFEST_NAME])["files"]) == {"a"}
    assert not [c for c in link.commands if c.startswith("rm")]


# ----- a table of interruptions: every step of a deploy, cut, then a normal deploy -----------------

PROFILE = {"bin/a.dap": b"a" * 3000, "share/app/data.bin": b"d" * 100, "etc/x.txt": b"x",
           "init.yaml": b"services: []\n"}
OWNER = {"notes.txt": b"the owner's", "data/wifi": b"secret", "bin/a.dap.part": b"owner part"}


class Cutting(FakeLink):
    """Fails the Nth step of a deploy, counting every command typed and every rb session."""
    def __init__(self, cut_at, how, **kw):
        super().__init__(**kw)
        self.cut_at, self.how, self.step = cut_at, how, 0

    def _tick(self):
        self.step += 1
        if self.step == self.cut_at:
            if self.how == "port":
                raise DeployError("lost the port")
            return True
        return False

    def run(self, command, timeout=30.0):
        if command.startswith(("cat /board.info", "cat /proc/mounts")):
            return super().run(command, timeout)
        if self._tick():
            return "error", 1
        return super().run(command, timeout)

    def send_batch(self, command, files, baud, progress=None, fallback=None):
        if self._tick():
            raise DeployError("lost the port while sending")
        return super().send_batch(command, files, baud, progress, fallback)


def _deploy(link, tmp_path, tag):
    target = ST.SerialTarget(link, say=lambda *_: None)
    root = tree(tmp_path / tag, PROFILE)
    try:
        push(target, root, list(PROFILE))
        sdtarget.finish_target(target)
    except (DeployError, sdtarget.SendError):
        try:
            sdtarget.finish_target(target)
        except (DeployError, sdtarget.SendError):
            pass
    return target


@pytest.mark.parametrize("how", ["port", "command"])
@pytest.mark.parametrize("cut_at", range(1, 11))
def test_a_deploy_cut_at_any_step_leaves_the_owners_files_and_the_next_deploy_completes(tmp_path, cut_at, how):
    card = dict(OWNER)
    card["bin/a.dap"] = b"old a"
    link = Cutting(cut_at, how, card=card)
    _deploy(link, tmp_path, "one")
    for rel, data in OWNER.items():
        assert link.card[rel] == data, f"{rel} changed by the cut deploy"
    manifest = link.card.get(sdtarget.MANIFEST_NAME)
    if manifest is not None:
        for rel, e in json.loads(manifest)["files"].items():
            assert rel in link.card and hashlib.sha256(link.card[rel]).hexdigest() == e["sha256"], \
                f"the manifest vouches for {rel}, which is not as listed on the card"
    again = FakeLink(card=link.card)
    second = _deploy(again, tmp_path, "two")
    assert not second.failed, second.failed
    for rel, data in PROFILE.items():
        if rel == "bin/a.dap":
            assert again.card[rel] == data
        else:
            assert again.card[rel] == data, rel
    for rel, data in OWNER.items():
        assert again.card[rel] == data
