"""25.7 — `dbt shell run`, `wait` and the board selection they share.

An in-memory board (shell_fakes) stands in for the port; the clock is fake, so
timeouts cost nothing and nothing here needs pyserial or a board.
"""
import errno
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, serial_ports as SP, shell  # noqa: E402
from dbt.tests.shell_fakes import Bench, Clock, FakeBoard, Reply  # noqa: E402

ESP = 0x303A
ACM0, ACM1 = "/dev/ttyACM0", "/dev/ttyACM1"
CDC32 = SP.PortRecord(ACM0, ESP, 0x4DAE, location="3-2:1.0", devnum=5)
CDC34 = SP.PortRecord(ACM1, ESP, 0x4DAE, location="3-4:1.0", devnum=6)


def _setup(monkeypatch, tmp_path, handler=None, records=None, **board_kw):
    clock = Clock()
    board = FakeBoard(clock, handler, **board_kw)
    bench = Bench(monkeypatch, tmp_path, board,
                  [CDC32] if records is None else records, clock)
    return bench, board, clock


def _shell(capsys, *argv):
    code = 0
    try:
        cli.main(["shell", *argv])
    except SystemExit as exc:
        code = exc.code or 0
    out, err = capsys.readouterr()
    return code, out, err


def _hello(cmd):
    return Reply("hello\nworld\n", 0)


def test_output_and_status_zero(monkeypatch, tmp_path, capsys):
    _setup(monkeypatch, tmp_path, _hello)
    code, out, err = _shell(capsys, "run", "echo hello")
    assert code == 0
    assert out == "hello\nworld\n"
    for junk in ("\r", "\x1b", "__DBT_", "[/]$", "echo hello"):
        assert junk not in out
    assert "[exit 0]" in err


@pytest.mark.parametrize("status,code,shown", [(3, 3, "3"), (200, 1, "200"),
                                               (-12, 1, "-12"), (0, 0, "0")])
def test_status_mapping(monkeypatch, tmp_path, capsys, status, code, shown):
    _setup(monkeypatch, tmp_path, lambda c: Reply("x\n", status))
    got, _out, err = _shell(capsys, "run", "false")
    assert got == code
    assert f"[exit {shown}]" in err


def test_sentinel_echo_and_spoof(monkeypatch, tmp_path, capsys):
    spoof = "__DBT_deadbeef:0\n[/]$ \n"
    _setup(monkeypatch, tmp_path, lambda c: Reply(spoof, 7))
    code, out, err = _shell(capsys, "run", "noisy")
    assert code == 7 and "[exit 7]" in err

    board_writes = []
    for _ in range(2):
        bench, board, _clock = _setup(monkeypatch, tmp_path, lambda c: Reply("a\n", 0))
        _shell(capsys, "run", "x")
        board_writes.append([w for w in board.writes if b"__DBT_" in w][0])
    marks = [w.split(b"__DBT_")[1].split(b":")[0] for w in board_writes]
    assert marks[0] != marks[1]


def test_job_text_on_the_line_of_the_end_mark_still_gives_the_status(
        monkeypatch, tmp_path, capsys):
    """A background job printed a partial line just before the end mark: the mark is
    not at the start of a line, and the status must still be read."""
    _setup(monkeypatch, tmp_path, lambda c: Reply("hello\n[1] 42 job says hi", 5))
    code, out, err = _shell(capsys, "run", "sleep 1 &")
    assert code == 5 and "[exit 5]" in err
    assert out == "hello\n[1] 42 job says hi\n"
    assert "__DBT_" not in out


def test_status_followed_by_job_text_on_the_same_line(monkeypatch, tmp_path, capsys):
    """The board's own line `__DBT_nonce:3` can be followed, before its newline, by a
    job's text: the digits end at the first non-digit."""
    _bench, board, _clock = _setup(monkeypatch, tmp_path, lambda c: Reply("a\n", 3))
    real_emit = board._emit

    def emit(text, at=None):
        if ":3\r\n" in text:
            text = text.replace(":3\r\n", ":3Done\r\n")
        real_emit(text, at)
    board._emit = emit
    code, out, err = _shell(capsys, "run", "x")
    assert code == 3 and "[exit 3]" in err
    assert out == "a\n"


def test_timeout_interrupts(monkeypatch, tmp_path, capsys):
    def handler(cmd):
        return Reply("partial\n", hang=True)
    _bench, board, clock = _setup(monkeypatch, tmp_path, handler)
    code, out, err = _shell(capsys, "run", "spin", "--timeout", "2")
    assert code == 124
    assert "timed out after 2 s" in err
    assert board.writes.count(b"\x03") == 1
    assert clock.now < 60


def test_no_prompt(monkeypatch, tmp_path, capsys):
    _setup(monkeypatch, tmp_path, prompt_at=False)
    code, _out, err = _shell(capsys, "run", "echo x", "--prompt-timeout", "5")
    assert code == 124
    assert "no shell prompt answered on /dev/ttyACM0" in err


def test_interrupt_after(monkeypatch, tmp_path, capsys):
    _bench, board, clock = _setup(monkeypatch, tmp_path,
                                  lambda c: Reply("tick\n", hang=True),
                                  interrupt_status=130)
    code, _out, err = _shell(capsys, "run", "poll_smoke", "--interrupt-after", "18")
    assert board.writes.count(b"\x03") == 1
    assert clock.now >= 18
    assert "[exit 130]" in err and code == 1


def test_unterminated_block(monkeypatch, tmp_path, capsys):
    _bench, board, _clock = _setup(monkeypatch, tmp_path,
                                   lambda c: Reply(block=True))
    code, _out, err = _shell(capsys, "run", "for i in 1 2")
    assert code != 0
    assert "unterminated block" in err
    assert board.writes.count(b"\x03") == 1


@pytest.mark.parametrize("jtag", [False, True])
def test_waits_for_prompt(monkeypatch, tmp_path, capsys, jtag):
    rec = SP.PortRecord(ACM0, ESP, 0x1001 if jtag else 0x4DAE, location="3-2:1.0")
    _bench, board, clock = _setup(monkeypatch, tmp_path, _hello, records=[rec],
                                  noise_until=5.0)
    code, out, _err = _shell(capsys, "run", "echo hello")
    assert code == 0 and out == "hello\nworld\n"
    first_cmd = next(i for i, w in enumerate(board.writes) if b"echo hello" in w)
    assert all(w == b"\r\n" for w in board.writes[:first_cmd])
    assert board.writes[0] == b"\r\n"
    assert clock.now >= 5.0


def test_rejects_long_or_multiline(monkeypatch, tmp_path, capsys):
    bench, _board, _clock = _setup(monkeypatch, tmp_path)
    for bad in ("x" * 256, "echo a\necho b", "x" * 300):
        code, _out, err = _shell(capsys, "run", bad)
        assert code == 125 and "ERROR" in err
    assert bench.opens == []


def test_long_command_within_the_line_limit_is_sent(monkeypatch, tmp_path, capsys):
    room = shell.LINE_LIMIT - shell.SENTINEL_OVERHEAD
    _bench, board, _clock = _setup(monkeypatch, tmp_path, _hello)
    code, _o, _e = _shell(capsys, "run", "e" * room)
    assert code == 0
    sent = next(w for w in board.writes if b"__DBT_" in w)
    assert len(sent.rstrip()) <= shell.LINE_LIMIT


def test_shell_rate(monkeypatch, tmp_path, capsys):
    bench, _board, _clock = _setup(monkeypatch, tmp_path, _hello)
    _shell(capsys, "run", "echo hello")
    _shell(capsys, "wait", "--timeout", "5")
    _shell(capsys, "klog")
    assert bench.opens and {rate for _d, rate in bench.opens} == {115200}


def test_ambiguous_boards_refused(monkeypatch, tmp_path, capsys):
    bench, _board, _clock = _setup(monkeypatch, tmp_path, _hello,
                                   records=[CDC32, CDC34])
    code, _out, err = _shell(capsys, "run", "echo hello")
    assert code == 125
    assert "--usb 3-2" in err and "--usb 3-4" in err
    assert bench.opens == []


def test_usb_selects_the_board_on_that_path(monkeypatch, tmp_path, capsys):
    clock = Clock()
    boards = {ACM0: FakeBoard(clock, lambda c: Reply("one\n")),
              ACM1: FakeBoard(clock, lambda c: Reply("two\n"))}
    bench = Bench(monkeypatch, tmp_path, boards, [CDC32, CDC34], clock)
    code, out, _err = _shell(capsys, "run", "who", "--usb", "3-4")
    assert code == 0 and out == "two\n"
    assert {d for d, _r in bench.opens} == {ACM1}


def test_usb_path_without_a_board_is_refused(monkeypatch, tmp_path, capsys):
    bench, _b, _c = _setup(monkeypatch, tmp_path, records=[CDC32, CDC34])
    code, _out, err = _shell(capsys, "run", "echo", "--usb", "9-9")
    assert code == 125
    assert "9-9" in err and "3-2" in err and "3-4" in err
    assert bench.opens == []


def test_usb_with_port_is_refused_by_parsing(capsys):
    with pytest.raises(SystemExit) as exc:
        cli.main(["shell", "run", "x", "--usb", "3-2", "--port", ACM0])
    assert exc.value.code == 2


def test_usb_path_follows_reenumeration(monkeypatch, tmp_path, capsys):
    clock = Clock()
    board = FakeBoard(clock, _hello)
    moved = SP.PortRecord(ACM1, ESP, 0x4DAE, location="3-2:1.0", devnum=9)
    listings = iter([[CDC32], [moved], [moved]])
    state = {"cur": [CDC32]}

    def records():
        try:
            state["cur"] = next(listings)
        except StopIteration:
            pass
        return state["cur"]

    bench = Bench(monkeypatch, tmp_path, {ACM1: board}, records, clock)
    code, _out, err = _shell(capsys, "wait", "--usb", "3-2", "--timeout", "10")
    assert code == 0
    assert (ACM1, 115200) in bench.opens
    assert any(d == ACM0 for d, _r in bench.opens)


def test_second_session_on_one_board_is_refused(monkeypatch, tmp_path):
    clock = Clock()
    board = FakeBoard(clock, _hello)
    bench = Bench(monkeypatch, tmp_path, board, [CDC32], clock)
    seams = shell.make_seams()
    locate = shell.make_locator(type("A", (), {"usb": None, "port": None})(), seams)
    with shell.Session(locate, seams) as first:
        first.open()
        with shell.Session(locate, seams) as second:
            with pytest.raises(shell.ShellError, match="another dbt shell"):
                second.open()
    assert bench.opens


def test_reconnect_by_port_survives_the_board_leaving_the_listing(monkeypatch, tmp_path):
    clock = Clock()
    board = FakeBoard(clock, _hello)
    Bench(monkeypatch, tmp_path, board, [CDC34], clock)
    seams = shell.make_seams()
    locate = shell.make_locator(type("A", (), {"usb": None, "port": ACM0})(), seams)
    res = locate()
    assert res.refusal is None and res.device == ACM0


def test_port_lost_mid_run_is_reported(monkeypatch, tmp_path, capsys):
    clock = Clock()
    board = FakeBoard(clock, lambda c: Reply(hang=True))
    Bench(monkeypatch, tmp_path, board, [CDC32], clock)
    real_read = board.read

    def read(size=4096):
        if board.writes and any(b"__DBT_" in w for w in board.writes):
            raise OSError(errno.EIO, "device disconnected")
        return real_read(size)
    board.read = read
    code, _out, err = _shell(capsys, "run", "long")
    assert code == 125 and "lost the port" in err


def test_send_types_into_the_running_command(monkeypatch, tmp_path):
    clock = Clock()
    board = FakeBoard(clock, lambda c: Reply("tick\n", hang=True), interrupt_status=130)
    Bench(monkeypatch, tmp_path, board, [CDC32], clock)
    seams = shell.make_seams()
    locate = shell.make_locator(type("A", (), {"usb": None, "port": None})(), seams)
    with shell.Session(locate, seams) as session:
        session.open()
        result = session.run("sleep 100", 30, 5, send=(2.0, b"zzzz"))
    assert result.status == 130
    assert board.writes.count(b"zzzz") == 1
    assert board.writes.index(b"zzzz") < board.writes.index(b"\x03")
