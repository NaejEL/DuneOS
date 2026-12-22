"""RESET-01 — the shell command, the 1200/2400-baud touch and `dbt reboot`.

No pyserial, no hardware, no real clock: the serial factory, the port listing,
the sleep and the clock are all injected or monkeypatched.
"""

import sys
from pathlib import Path
from types import SimpleNamespace

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_reset as BR  # noqa: E402
from dbt import cli, serial_ports as SP  # noqa: E402

ROM = (0x303A, 0x0009)
JTAG = (0x303A, 0x1001)
CDC = (0x303A, 0x4DAE)
ACM0 = "/dev/ttyACM0"
ACM1 = "/dev/ttyACM1"


PROMPT = b"[/]$ "


class _FakeSerial:
    def __init__(self, log, device, rate):
        self.log = log
        self.device = device
        self.rate = rate
        self._dtr = None
        self._heard = b""
        self.log.append(("open", device, rate))

    @property
    def dtr(self):
        return self._dtr

    @dtr.setter
    def dtr(self, value):
        self.log.append(("dtr", value))
        self._dtr = value

    def write(self, data):
        self.log.append(("write", data))
        if data == b"\r":
            self._heard = PROMPT

    def read(self, size):
        heard, self._heard = self._heard, b""
        return heard

    def close(self):
        self.log.append(("close",))


def _seams(log, records=lambda: [], now=None):
    clock = now if now is not None else [0.0]

    def sleep(seconds):
        clock[0] += seconds

    return BR.Seams(list_records=records,
                    serial_factory=lambda d, r: _FakeSerial(log, d, r),
                    sleep=sleep, monotonic=lambda: clock[0], say=lambda m: None)


def test_touch_opens_at_the_trigger_rate_and_pulses_dtr_without_writing():
    for rate in (1200, 2400):
        log = []
        BR.touch(ACM0, rate, _seams(log))
        assert log == [("open", ACM0, rate), ("dtr", True), ("dtr", False),
                       ("close",)]


def test_shell_command_uses_a_non_trigger_rate_and_ends_in_the_command():
    for command in ("reboot download", "reboot"):
        log = []
        BR.shell_command(ACM0, command, _seams(log))
        opened = log[0]
        assert opened[2] not in (1200, 2400)
        written = [e[1] for e in log if e[0] == "write"]
        assert written == [b"\r", command.encode() + b"\r"]
        assert ("dtr", False) not in log


def test_the_two_touch_rates_are_the_kernel_trigger_rates():
    header = (REPO_ROOT / "kernel/duneos_kernel/include/duneos/usb_touch.h").read_text()
    assert f"DUNEOS_USB_TOUCH_RATE_DOWNLOAD  {BR.TOUCH_RATE_DOWNLOAD}u" in header
    assert f"DUNEOS_USB_TOUCH_RATE_REBOOT    {BR.TOUCH_RATE_REBOOT}u" in header


def test_test_block_manifest_arms_no_watchdog_and_no_profile_ships_it():
    manifest = yaml.safe_load(
        (REPO_ROOT / "apps/user/test_block/duneos.yaml").read_text())
    assert "heap_size" not in manifest
    assert "wdt_timeout_ms" not in manifest
    assert (REPO_ROOT / "apps/user/test_block/test_block.c").is_file()
    for path in (REPO_ROOT / "profiles").glob("*/profile.yaml"):
        profile = expand_doc(yaml.safe_load(path.read_text()))
        for key in ("apps_flash", "apps_sd"):
            assert "test_block" not in (profile.get(key) or []), path


class _Bus:
    """A port listing that changes with the clock after each serial event."""

    def __init__(self, monkeypatch, tmp_path, records, file_port=None,
                 on_write=None, on_touch=None):
        self.log = []
        self.now = [0.0]
        self.timeline = [(0.0, list(records))]
        self.on_write = on_write
        self.on_touch = on_touch
        port_file = tmp_path / ".duneos_port"
        if file_port:
            port_file.write_text(file_port + "\n")
        monkeypatch.setattr(SP, "_PORT_FILE", port_file)
        monkeypatch.delenv("DUNEOS_PORT", raising=False)
        monkeypatch.setattr(SP, "_by_id_map", lambda: {})
        monkeypatch.setattr(SP, "list_records", self.list_records)
        monkeypatch.setattr(BR, "_open_serial", self.open_serial)
        monkeypatch.setattr(BR, "time", SimpleNamespace(
            sleep=self.sleep, monotonic=lambda: self.now[0]))

    def sleep(self, seconds):
        self.now[0] += seconds

    def list_records(self, by_id=None):
        current = [r for t, r in self.timeline if t <= self.now[0]][-1]
        return [SP.PortRecord(*r) if len(r) < 4 else SP.PortRecord(
            r[0], r[1], r[2], location=r[3], devnum=r[4] if len(r) > 4 else None)
            for r in current]

    def schedule(self, steps):
        self.timeline += [(self.now[0] + dt, recs) for dt, recs in steps]

    def open_serial(self, device, rate):
        ser = _FakeSerial(self.log, device, rate)
        bus = self
        close = ser.close

        def closing():
            close()
            if ("dtr", False) in bus.log[-3:]:
                if bus.on_touch:
                    bus.schedule(bus.on_touch)
            elif any(e[0] == "write" for e in bus.log[-3:]) and bus.on_write:
                bus.schedule(bus.on_write)

        ser.close = closing
        return ser

    def serial_events(self):
        return [e for e in self.log if e[0] in ("write", "dtr")]


def _reboot(*argv):
    cli.main(["reboot", *argv])


def test_reboot_help_names_download_and_port(capsys):
    with pytest.raises(SystemExit) as exc:
        cli.main(["reboot", "--help"])
    assert exc.value.code == 0
    out = capsys.readouterr().out
    assert "--download" in out and "--port" in out


BOOT_BACK = [(0.5, []), (2.0, [(ACM0, *CDC)])]


def test_plain_reboot_with_a_shell_that_answers_needs_no_touch(monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
               on_write=BOOT_BACK)
    _reboot()
    assert [e for e in bus.log if e[0] == "open"] == [("open", ACM0, 115200)]
    assert bus.serial_events() == [("write", b"\r"), ("write", b"reboot\r")]


def test_plain_reboot_with_a_slow_boot_after_the_shell_is_not_touched(
        monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
               on_write=[(0.5, []), (BR.SHELL_WAIT_S + 3.0, [(ACM0, *CDC)])])
    _reboot()
    assert bus.serial_events() == [("write", b"\r"), ("write", b"reboot\r")]


def test_plain_reboot_with_a_silent_shell_touches_at_2400(monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
               on_touch=BOOT_BACK)
    _reboot()
    assert [e for e in bus.log if e[0] == "open"] == [("open", ACM0, 115200),
                                                      ("open", ACM0, 2400)]
    assert bus.now[0] >= BR.SHELL_WAIT_S


def test_plain_reboot_that_never_comes_back_exits_non_zero(monkeypatch, tmp_path):
    _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0)
    with pytest.raises(SystemExit) as exc:
        _reboot()
    assert exc.value.code != 0
    assert "2400" in str(exc.value) and "docs/user/flashing.md" in str(exc.value)
    assert "G0" not in str(exc.value) and "knob" not in str(exc.value)


def test_download_reboot_prints_the_rom_device_after_the_shell_command(
        monkeypatch, tmp_path, capsys):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
               on_write=[(0.5, [(ACM1, *ROM)])])
    _reboot("--download")
    assert bus.serial_events() == [("write", b"\r"), ("write", b"reboot download\r")]
    assert ACM1 in capsys.readouterr().out


def test_download_reboot_falls_back_to_the_1200_touch(monkeypatch, tmp_path, capsys):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
               on_touch=[(0.5, [(ACM1, *ROM)])])
    _reboot("--download")
    assert ("open", ACM0, 1200) in bus.log
    assert bus.serial_events()[-2:] == [("dtr", True), ("dtr", False)]
    assert ACM1 in capsys.readouterr().out


def test_download_reboot_with_nothing_answering_exits_non_zero(monkeypatch, tmp_path):
    _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0)
    with pytest.raises(SystemExit) as exc:
        _reboot("--download")
    assert exc.value.code != 0
    assert "1200" in str(exc.value) and "docs/user/flashing.md" in str(exc.value)
    assert "BOOT button" not in str(exc.value) and "knob" not in str(exc.value)


LOC_A = "1-2.1:1.0"
LOC_B = "1-2.3:1.0"


def test_plain_reboot_follows_the_board_to_a_new_tty_name(monkeypatch, tmp_path,
                                                          capsys):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
               on_touch=[(0.5, []), (2.0, [(ACM1, *CDC, LOC_A, 76)])])
    _reboot()
    assert ("open", ACM0, 2400) in bus.log
    assert ACM1 in capsys.readouterr().out


def test_plain_reboot_sees_a_drop_and_reappear_between_two_polls(
        monkeypatch, tmp_path, capsys):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
               on_touch=[(0.2, [(ACM0, *CDC, LOC_A, 76)])])
    _reboot()
    assert ("open", ACM0, 2400) in bus.log
    assert "Board rebooted" in capsys.readouterr().out


def test_plain_reboot_sees_a_devnum_change_with_no_disappearance(
        monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75)], file_port=ACM0,
               on_write=[(0.1, [(ACM0, *CDC, LOC_A, 76)])])
    _reboot()
    assert bus.serial_events() == [("write", b"\r"), ("write", b"reboot\r")]


def test_two_boards_the_one_that_reboots_is_the_one_tracked(monkeypatch, tmp_path,
                                                            capsys):
    other = (ACM1, *CDC, LOC_B, 12)
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC, LOC_A, 75), other],
               file_port=ACM0,
               on_touch=[(0.5, [other]),
                         (2.0, [other, ("/dev/ttyACM2", *CDC, LOC_A, 76)])])
    _reboot()
    assert "/dev/ttyACM2" in capsys.readouterr().out
    assert ("open", ACM1, 2400) not in bus.log


def test_two_boards_the_other_staying_up_is_not_taken_for_the_reboot(
        monkeypatch, tmp_path):
    _Bus(monkeypatch, tmp_path,
         [(ACM0, *CDC, LOC_A, 75), (ACM1, *CDC, LOC_B, 12)], file_port=ACM0)
    with pytest.raises(SystemExit) as exc:
        _reboot()
    assert exc.value.code != 0


def test_download_reboot_picks_the_rom_port_at_the_boards_location(
        monkeypatch, tmp_path, capsys):
    other_rom = ("/dev/ttyACM5", *ROM, LOC_B, 30)
    _Bus(monkeypatch, tmp_path,
         [(ACM0, *CDC, LOC_A, 75), (ACM1, *CDC, LOC_B, 12)], file_port=ACM0,
         on_write=[(0.5, [other_rom, ("/dev/ttyACM6", *ROM, LOC_A, 76)])])
    _reboot("--download")
    out = capsys.readouterr().out
    assert "/dev/ttyACM6" in out and "ttyACM5" not in out


@pytest.mark.parametrize("records, file_port", [
    ([(ACM0, *JTAG)], ACM0),
    ([(ACM0, *ROM)], ACM0),
    ([("/dev/ttyUSB0", 0x10C4, 0xEA60)], "/dev/ttyUSB0"),
    ([], None),
])
@pytest.mark.parametrize("flag", [[], ["--download"]])
def test_reboot_refuses_a_target_that_is_not_a_running_duneos_board(
        monkeypatch, tmp_path, records, file_port, flag):
    bus = _Bus(monkeypatch, tmp_path, records, file_port=file_port)
    with pytest.raises(SystemExit) as exc:
        _reboot(*flag)
    assert exc.value.code != 0
    assert bus.log == []


def _two_boards():
    return [(ACM0, *CDC, "3-2:1.0", 5), (ACM1, *CDC, "3-4:1.0", 6)]


def test_reboot_by_usb_reaches_the_board_on_that_path(monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, _two_boards(),
               on_write=[(0.2, []), (1.0, [(ACM0, *CDC, "3-2:1.0", 5),
                                           (ACM1, *CDC, "3-4:1.0", 7)])])
    _reboot("--usb", "3-4")
    opened = {e[1] for e in bus.log if e[0] == "open"}
    assert opened == {ACM1}


def test_reboot_download_by_usb_reaches_the_board_on_that_path(monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, _two_boards(),
               on_write=[(0.2, [(ACM0, *CDC, "3-2:1.0", 5),
                                ("/dev/ttyACM5", *ROM, "3-4:1.0", 8)])])
    _reboot("--download", "--usb", "3-4")
    opened = {e[1] for e in bus.log if e[0] == "open"}
    assert opened == {ACM1}


def test_reboot_by_usb_with_no_board_on_the_path_exits(monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, _two_boards())
    with pytest.raises(SystemExit) as exc:
        _reboot("--usb", "9-9")
    assert "9-9" in str(exc.value)
    assert bus.log == []


def test_reboot_usb_and_port_exclude_each_other():
    with pytest.raises(SystemExit) as exc:
        cli.main(["reboot", "--usb", "3-4", "--port", ACM0])
    assert exc.value.code == 2


def _wait_prompt_bus(monkeypatch, tmp_path, with_prompt):
    from dbt.tests.shell_fakes import Bench, Clock, FakeBoard
    clock = Clock()
    new = (ACM1, *CDC, "3-4:1.0", 9)
    old = (ACM0, *CDC, "3-4:1.0", 7)
    board = FakeBoard(clock, noise_until=4.0 if with_prompt else 0.0,
                      prompt_at=None if with_prompt else False)
    stage = {"n": 0}

    def records():
        stage["n"] += 1
        recs = [old] if stage["n"] < 3 else [new]
        return [SP.PortRecord(r[0], r[1], r[2], location=r[3], devnum=r[4])
                for r in recs]
    bench = Bench(monkeypatch, tmp_path, {ACM0: board, ACM1: board}, records, clock)
    return bench, board, clock


def test_reboot_wait_prompt_returns_once_the_new_port_answers(monkeypatch, tmp_path):
    bench, board, clock = _wait_prompt_bus(monkeypatch, tmp_path, True)
    _reboot("--usb", "3-4", "--wait-prompt")
    assert (ACM1, 115200) in bench.opens
    assert clock.now >= 4.0


def test_reboot_wait_prompt_exits_124_when_nothing_answers(monkeypatch, tmp_path):
    _wait_prompt_bus(monkeypatch, tmp_path, False)
    with pytest.raises(SystemExit) as exc:
        _reboot("--usb", "3-4", "--wait-prompt")
    assert exc.value.code == 124


class _DeafAtStart:
    """A usb_shell that discards every received byte for `deaf_s` after the port opens."""

    def __init__(self, clock, deaf_s=2.0, answer=b""):
        self.clock = clock
        self.opened = clock[0]
        self.deaf_s = deaf_s
        self.answer = answer
        self.received = b""
        self._out = b""

    def write(self, data):
        if self.clock[0] - self.opened < self.deaf_s:
            return
        self.received += data
        if data == b"\r":
            self._out += PROMPT
        else:
            self._out += self.answer

    def read(self, size):
        out, self._out = self._out, b""
        return out

    def close(self):
        pass


def _deaf_seams(shell, said, clock):
    def sleep(seconds):
        clock[0] += seconds

    return BR.Seams(list_records=lambda: [], serial_factory=lambda d, r: shell,
                    sleep=sleep, monotonic=lambda: clock[0], say=said.append)


def test_a_command_sent_blind_into_the_discard_window_is_lost():
    clock = [0.0]
    shell = _DeafAtStart(clock)
    shell.write(b"reboot download\r")
    assert shell.received == b""


def test_shell_command_gets_through_a_shell_that_discards_its_first_two_seconds():
    clock = [0.0]
    shell = _DeafAtStart(clock, answer=b"rebooting into download mode\r\n")
    said = []
    reply = BR.shell_command(ACM0, "reboot download", _deaf_seams(shell, said, clock))
    assert shell.received.endswith(b"reboot download\r")
    assert clock[0] >= 2.0
    assert "rebooting into download mode" in reply


def test_shell_command_prints_what_was_sent_and_what_came_back():
    clock = [0.0]
    shell = _DeafAtStart(clock, deaf_s=0.0, answer=b"ok\r\n")
    said = []
    BR.shell_command(ACM0, "reboot download", _deaf_seams(shell, said, clock))
    text = "\n".join(said)
    assert "> \\r" in text and "> reboot download" in text
    assert "< [/]$ " in text and "< ok" in text


def test_a_shell_that_never_answers_still_gets_the_command_and_the_transcript_says_so():
    clock = [0.0]
    shell = _DeafAtStart(clock, deaf_s=1e9)
    said = []
    BR.shell_command(ACM0, "reboot download", _deaf_seams(shell, said, clock))
    assert any("no prompt came back" in line for line in said)
    assert clock[0] < 10.0


def test_the_shells_refusal_is_named_before_the_touch(monkeypatch, tmp_path):
    bus = _Bus(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
               on_touch=[(0.5, [(ACM1, *ROM)])])
    real = _FakeSerial.write

    def write(self, data):
        real(self, data)
        if data.startswith(b"reboot"):
            self._heard = b"reboot: cannot pass arguments (/tmp full, 0 B free) - command not run\r\n"

    monkeypatch.setattr(_FakeSerial, "write", write)
    said = []
    seams = BR.Seams(say=said.append)
    rec = SP.PortRecord(ACM0, *CDC)
    assert BR.recover(rec, True, seams).device == ACM1
    refusals = [m for m in said if "refused to run" in m]
    assert len(refusals) == 1 and "cannot pass arguments" in refusals[0]
    assert ("open", ACM0, 1200) in bus.log
    assert bus.now[0] < BR.SHELL_WAIT_S + 1.0
