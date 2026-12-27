"""25.7 — `dbt shell klog`: the whole dump, or only the current boot."""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, serial_ports as SP, shell  # noqa: E402
from dbt.tests.shell_fakes import Bench, Clock, FakeBoard, Reply  # noqa: E402

MARKER = "[I][klog] --- ring kept from previous boot ---"
DUMP = ("[I] old boot line\n" + MARKER + "\n[I] middle boot\n" + MARKER
        + "\n[I] this boot a\n[W] this boot b\n")


def _klog(monkeypatch, tmp_path, capsys, *argv, handler=lambda c: Reply(DUMP)):
    clock = Clock()
    Bench(monkeypatch, tmp_path, FakeBoard(clock, handler),
          [SP.PortRecord("/dev/ttyACM0", 0x303A, 0x4DAE, location="3-2:1.0")], clock)
    code = 0
    try:
        cli.main(["shell", "klog", *argv])
    except SystemExit as exc:
        code = exc.code or 0
    out, _err = capsys.readouterr()
    return code, out


def test_klog_prints_the_whole_dump(monkeypatch, tmp_path, capsys):
    code, out = _klog(monkeypatch, tmp_path, capsys)
    assert code == 0 and out == DUMP


def test_klog_this_boot_prints_after_the_last_marker(monkeypatch, tmp_path, capsys):
    code, out = _klog(monkeypatch, tmp_path, capsys, "--this-boot")
    assert code == 0
    assert out == "[I] this boot a\n[W] this boot b\n"


def test_klog_out_writes_the_file_and_prints_nothing(monkeypatch, tmp_path, capsys):
    target = tmp_path / "klog.txt"
    code, out = _klog(monkeypatch, tmp_path, capsys, "--this-boot", "--out", str(target))
    assert code == 0 and out == ""
    assert target.read_text() == "[I] this boot a\n[W] this boot b\n"


def _board(typed, known):
    def handler(cmd):
        typed.append(cmd)
        return known.get(cmd) or Reply(f"{cmd}: command not found\n", 127)
    return handler


@pytest.mark.parametrize("known,want", [
    ({"dmesg -x": Reply(DUMP)}, ["dmesg -x"]),
    ({"dmesg -x": Reply("usage\n", 1), "dmesg": Reply(DUMP)}, ["dmesg -x", "dmesg"]),
    ({"klog": Reply(DUMP)}, ["dmesg -x", "dmesg", "klog"]),
])
def test_klog_asks_for_the_levels_and_falls_back_on_an_older_image(
        monkeypatch, tmp_path, capsys, known, want):
    typed = []
    code, out = _klog(monkeypatch, tmp_path, capsys, handler=_board(typed, known))
    assert (code, out, typed) == (0, DUMP, want)


def test_klog_on_a_board_without_any_of_them_is_an_error(monkeypatch, tmp_path, capsys):
    code, out = _klog(monkeypatch, tmp_path, capsys, handler=_board([], {}))
    assert code == shell.EXIT_ERROR and out == ""


def test_previous_reads_pstore_and_falls_back_on_the_marker(monkeypatch, tmp_path, capsys):
    cat = f"cat {shell.PSTORE_CONSOLE}"
    code, out = _klog(monkeypatch, tmp_path, capsys, "--previous",
                      handler=_board([], {cat: Reply("[    1.000000] a: b\n")}))
    assert (code, out) == (0, "[    1.000000] a: b\n")
    missing = Reply("cat: No such file or directory\n", 1)
    code, out = _klog(monkeypatch, tmp_path, capsys, "--previous",
                      handler=_board([], {cat: missing, "klog": Reply(DUMP)}))
    assert (code, out) == (0, "[I] middle boot\n")


def test_previous_on_a_board_that_kept_none_says_what_the_board_answered():
    class Board:
        def run(self, command, timeout):
            if command.startswith("cat "):
                return shell.RunResult("cat: /sys/x: No such file or directory\n", 1, "ok")
            return shell.RunResult("[    1.0] a\n", 0, "ok")

    with pytest.raises(shell.ShellError, match=r"ended with status 1: cat: /sys/x: No such file"):
        shell._fetch_previous(Board(), 5)


def test_klog_this_boot_without_a_marker_is_the_whole_dump():
    assert shell.klog_part("a\nb\n", True) == "a\nb\n"
