"""25.7 — `dbt shell script`: the format, the report, the alerts, the logs."""
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, serial_ports as SP, shell  # noqa: E402
from dbt.tests.shell_fakes import Bench, Clock, FakeBoard, Reply  # noqa: E402

ESP = 0x303A
OLD = SP.PortRecord("/dev/ttyACM0", ESP, 0x4DAE, location="3-2:1.0", devnum=5)
MARKER = "[I][klog] --- ring kept from previous boot ---"


def _write(tmp_path, text, name="s.yaml"):
    path = tmp_path / name
    path.write_text(text)
    return path


def _check(capsys, path):
    code = 0
    try:
        cli.main(["shell", "script", "--check", str(path)])
    except SystemExit as exc:
        code = exc.code or 0
    return code, capsys.readouterr().err


def _board_handler(klog="[I] boot ok\n"):
    def handler(cmd):
        if cmd == "dmesg -x":
            return Reply(klog)
        if cmd == "echo hi":
            return Reply("hi\n")
        if cmd == "bad":
            return Reply("oops\n", status=2)
        return Reply("")
    return handler


def _go(monkeypatch, tmp_path, capsys, script, handler=None, *argv, records=None):
    clock = Clock()
    board = FakeBoard(clock, handler or _board_handler())
    Bench(monkeypatch, tmp_path, board, [OLD] if records is None else records, clock)
    path = _write(tmp_path, script)
    code = 0
    try:
        cli.main(["shell", "script", str(path), *argv])
    except SystemExit as exc:
        code = exc.code or 0
    out, err = capsys.readouterr()
    return code, out, err, board


@pytest.mark.parametrize("text,needle", [
    ("steps:\n  - kind: run\n    cmd: x\n", "step 1"),
    ("steps:\n  - kind: nope\n", "step 1"),
    ("steps:\n  - kind: wait_prompt\n  - kind: run\n", "step 2"),
    ("steps:\n  - kind: run\n    command: x\n    status: weird\n", "'status'"),
    ("steps:\n  - kind: run\n    command: x\n    expect: ['(']\n", "'expect'"),
    ("steps:\n  - kind: klog\n    alerts: maybe\n", "'alerts'"),
    ("steps:\n  - kind: klog\n    previous: true\n    this_boot: true\n", "'previous'"),
    ("steps:\n  - kind: repeat\n    count: 0\n    steps: []\n", "'count'"),
    ("steps:\n  - kind: repeat\n    count: 2\n    steps:\n      - kind: sleep\n", "step 1.1"),
    ("steps:\n  - kind: sleep\n    seconds: 0\n", "'seconds'"),
    ("extra: 1\nsteps:\n  - kind: sleep\n    seconds: 1\n", "'extra'"),
    ("steps: []\n", "steps"),
    ("- not a mapping\n", "mapping"),
])
def test_schema_rejects(tmp_path, capsys, text, needle):
    code, err = _check(capsys, _write(tmp_path, text))
    assert code != 0 and needle in err


def test_schema_accepts_every_kind(tmp_path, capsys):
    path = _write(tmp_path, """
description: all kinds
steps:
  - kind: wait_prompt
    timeout: 30
  - kind: run
    command: echo hi
    timeout: 5
    interrupt_after: 2
    status: nonzero
    expect: ['hi']
    expect_not: ['bad']
  - kind: reboot
  - kind: klog
    this_boot: true
    save: k.txt
    alerts: none
    alerts_pattern: 'foo|bar'
  - kind: sleep
    seconds: 1.5
  - kind: repeat
    count: 2
    steps:
      - kind: repeat
        count: 2
        steps:
          - kind: run
            command: echo hi
            status: any
""")
    code, _err = _check(capsys, path)
    assert code == 0


def test_check_opens_no_port(monkeypatch, tmp_path, capsys):
    clock = Clock()
    bench = Bench(monkeypatch, tmp_path, FakeBoard(clock), [OLD], clock)
    path = _write(tmp_path, "steps:\n  - kind: wait_prompt\n")
    cli.main(["shell", "script", "--check", str(path)])
    assert bench.opens == []


def test_report_and_exit(monkeypatch, tmp_path, capsys):
    script = """
steps:
  - kind: wait_prompt
  - kind: run
    command: echo hi
    expect: ['^hi$']
  - kind: run
    command: bad
    status: 0
  - kind: run
    command: echo hi
    expect: ['absent']
  - kind: run
    command: echo hi
    expect_not: ['hi']
  - kind: run
    command: bad
    status: nonzero
"""
    code, out, _err, _b = _go(monkeypatch, tmp_path, capsys, script)
    lines = out.splitlines()
    assert code != 0
    assert lines[0].startswith("PASS") and "[1]" in lines[0]
    assert lines[1].startswith("PASS") and "echo hi" in lines[1]
    assert lines[2].startswith("FAIL") and "expected status 0, got 2" in lines[2]
    assert lines[3].startswith("FAIL") and "'absent'" in lines[3]
    assert lines[4].startswith("FAIL") and "forbidden" in lines[4]
    assert lines[5].startswith("PASS")
    assert lines[-1] == "3 passed, 3 failed"


def test_all_passing_exits_zero(monkeypatch, tmp_path, capsys):
    script = "steps:\n  - kind: run\n    command: echo hi\n    expect: ['hi']\n"
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script)
    assert code == 0 and out.splitlines()[-1] == "1 passed, 0 failed"


def test_fail_fast(monkeypatch, tmp_path, capsys):
    script = """
steps:
  - kind: run
    command: bad
  - kind: run
    command: echo hi
"""
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script)
    assert out.splitlines()[-1] == "1 passed, 1 failed"
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script, None, "--fail-fast")
    assert code != 0 and out.splitlines()[-1] == "0 passed, 1 failed"


def test_repeat_runs_its_steps_each_time(monkeypatch, tmp_path, capsys):
    script = ("steps:\n  - kind: repeat\n    count: 3\n    steps:\n"
              "      - kind: run\n        command: echo hi\n")
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script)
    assert code == 0 and out.splitlines()[-1] == "3 passed, 0 failed"
    assert "#3/3" in out


def test_timeout_step_is_a_failure_not_a_hang(monkeypatch, tmp_path, capsys):
    script = "steps:\n  - kind: run\n    command: spin\n    timeout: 2\n"
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script,
                            lambda c: Reply(hang=True))
    assert code != 0 and "timed out after 2 s" in out


def test_port_lost(monkeypatch, tmp_path, capsys):
    script = "steps:\n  - kind: run\n    command: echo hi\n"
    code, _out, err, _b = _go(monkeypatch, tmp_path, capsys, script, records=[])
    assert code == 125 and "no serial port" in err


def test_port_not_found_again_after_reboot(monkeypatch, tmp_path, capsys):
    clock = Clock()
    board = FakeBoard(clock, _board_handler())
    seen = {"after": False}

    def records():
        return [] if seen["after"] else [OLD]

    bench = Bench(monkeypatch, tmp_path, {OLD.device: board}, records, clock)
    real = board.feed

    def feed(data):
        if b"reboot" in data:
            seen["after"] = True
        real(data)
    board.feed = feed
    path = _write(tmp_path, "steps:\n  - kind: reboot\n    timeout: 20\n")
    with pytest.raises(SystemExit) as exc:
        cli.main(["shell", "script", str(path)])
    assert exc.value.code == 125
    assert bench.opens


def test_reboot_follows_the_board_and_waits_for_its_prompt(monkeypatch, tmp_path, capsys):
    clock = Clock()
    new = SP.PortRecord("/dev/ttyACM1", ESP, 0x4DAE, location="3-2:1.0", devnum=9)
    first = FakeBoard(clock, _board_handler())
    second = FakeBoard(clock, _board_handler(), noise_until=3.0)
    state = {"after": None}

    def records():
        if state["after"] is None:
            return [OLD]
        return [] if clock.now < state["after"] + 2 else [new]

    bench = Bench(monkeypatch, tmp_path, {OLD.device: first, new.device: second},
                  records, clock)
    real = first.feed

    def feed(data):
        if b"reboot" in data:
            state["after"] = clock.now
        real(data)
    first.feed = feed
    path = _write(tmp_path, """
steps:
  - kind: reboot
  - kind: run
    command: echo hi
    expect: ['^hi$']
""")
    code = 0
    try:
        cli.main(["shell", "script", str(path)])
    except SystemExit as exc:
        code = exc.code or 0
    out = capsys.readouterr().out
    assert code == 0 and out.splitlines()[-1] == "2 passed, 0 failed"
    assert (new.device, 115200) in bench.opens


def test_exit_shell_types_the_line_unchained_and_waits_for_the_prompt(monkeypatch, tmp_path, capsys):
    seen = []

    def handler(cmd):
        seen.append(cmd)
        return Reply("")
    script = ("steps:\n  - kind: repeat\n    count: 2\n    steps:\n"
              "      - kind: exit_shell\n        command: 'false; exit'\n        timeout: 6\n")
    code, out, _e, board = _go(monkeypatch, tmp_path, capsys, script, handler)
    assert code == 0 and out.splitlines()[-1] == "2 passed, 0 failed"
    assert seen.count("false; exit") == 2
    assert not any(b"__DBT_" in w for w in board.writes)


@pytest.mark.parametrize("command", ["echo hi", "exit 3; echo x"])
def test_exit_shell_refuses_a_line_that_does_not_end_the_shell(tmp_path, capsys, command):
    code, err = _check(capsys, _write(tmp_path, f"steps:\n  - kind: exit_shell\n    command: '{command}'\n"))
    assert code != 0 and "exit_shell" in err


def test_klog_previous_reads_the_boot_before(monkeypatch, tmp_path, capsys):
    script = "steps:\n  - kind: klog\n    previous: true\n    expect: ['a: mark']\n"

    def board(text):
        def handler(cmd):
            if cmd == f"cat {shell.PSTORE_CONSOLE}":
                return Reply(text) if text else Reply("cat: No such file\n", 1)
            return Reply("[    1.000000] a: mark\n")     # this boot's log must not satisfy the step
        return handler

    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script, board("[    9.000000] a: mark\n"))
    assert code == 0 and "(previous boot)" in out
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script, board(""))
    assert code != 0


def test_klog_alerts(monkeypatch, tmp_path, capsys):
    script = ("steps:\n  - kind: klog\n    alerts: none\n"
              "  - kind: klog\n    alerts: none\n    this_boot: true\n")
    after = f"[E] guru meditation\n{MARKER}\n[I] fine\n"
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script,
                            _board_handler(after))
    assert code == 0, out
    before = f"[I] fine\n{MARKER}\n[E] stack overflow in task\n"
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script,
                            _board_handler(before))
    assert code != 0 and out.splitlines()[-1] == "0 passed, 2 failed"
    assert "stack overflow" in out


@pytest.mark.parametrize("word", ["backtrace", "canary", "watchpoint", "guru",
                                  "panic", "abort", "corrupt", "starved", "liveness",
                                  "stack overflow", "task watchdog"])
def test_default_alerts_pattern_matches(word):
    import re
    rx = re.compile(shell.DEFAULT_ALERTS, re.I)
    assert rx.search(f"x {word.upper()} y")


def test_alerts_pattern_override_and_count(monkeypatch, tmp_path, capsys):
    script = ("steps:\n  - kind: klog\n    alerts: none\n    alerts_pattern: 'zzz'\n")
    code, out, _e, _b = _go(monkeypatch, tmp_path, capsys, script,
                            _board_handler("[E] panic\nalloc failed\nalloc failed\n"))
    assert code == 0 and "2 'alloc failed'" in out


def test_log_and_saves(monkeypatch, tmp_path, capsys):
    script = """
steps:
  - kind: run
    command: echo hi
  - kind: klog
    save: k.txt
"""
    log = tmp_path / "out" / "run.log"
    log.parent.mkdir()
    code, _out, _e, _b = _go(monkeypatch, tmp_path, capsys, script, None,
                             "--log", str(log))
    assert code == 0
    text = log.read_text()
    assert "$ echo hi" in text and "hi\n" in text and "[exit 0]" in text
    assert (log.parent / "k.txt").read_text() == "[I] boot ok\n"


def _tracked_board_scripts():
    out = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "tests/board"],
                         capture_output=True, text=True, check=True).stdout
    return [p for p in out.split() if p.endswith(".yaml")]


def _index_blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_checked_in_scripts_valid(tmp_path):
    tracked = _tracked_board_scripts()
    assert "tests/board/smoke.yaml" in tracked
    for rel in tracked:
        copy = tmp_path / Path(rel).name
        copy.write_text(_index_blob(rel))
        shell.parse_script(copy)


def test_smoke_script_has_the_required_steps(tmp_path):
    copy = tmp_path / "smoke.yaml"
    copy.write_text(_index_blob("tests/board/smoke.yaml"))
    steps = shell.parse_script(copy)
    kinds = [s["kind"] for s in steps]
    assert kinds[0] == "wait_prompt"
    assert any(s["kind"] == "run" and s["status"] == 0 for s in steps)
    klogs = [s for s in steps if s["kind"] == "klog"]
    assert len(klogs) == 2 and all(k["alerts"] == "none" for k in klogs)
    assert not klogs[0]["this_boot"] and klogs[1]["this_boot"]
    assert kinds.index("reboot") < steps.index(klogs[1])
