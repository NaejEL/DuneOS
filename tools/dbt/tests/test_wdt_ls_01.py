"""WDT-LS-01 - the board script that proves a loop of spawned bins leaves IDLE0 time to run.

The script is read from the git index (LEG-38) and parsed with dbt's own parser.
"""

import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import shell  # noqa: E402

SCRIPT = "tests/board/wdt-ls-01.yaml"
SCRIPT_NO_PSRAM = "tests/board/wdt-ls-01-cardputer.yaml"


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _steps(tmp_path, script=SCRIPT):
    path = tmp_path / Path(script).name
    path.write_text(_git("show", f":{script}"), encoding="utf-8")
    return shell.parse_script(path)


def _runs(tmp_path, script=SCRIPT):
    return [s for s in _steps(tmp_path, script) if s["kind"] == "run"]


def test_every_command_of_the_script_fits_the_shell_line(tmp_path):
    runs = _runs(tmp_path)
    assert len(runs) == 4
    for step in runs:
        assert shell.check_command(step["command"]) is None, step["command"]


def test_the_script_has_the_four_steps_in_order(tmp_path):
    a, b, c, d = _runs(tmp_path)
    assert a["command"].startswith("for n in 01 02 ")
    assert a["command"].endswith("ls /bin > /dev/null; done")
    assert a["status"] == 0
    assert [r.pattern for r in a["expect"]] == ["L01 ", "L30 "]
    assert b["command"].count("ls /bin > /dev/null") == 1
    assert b["status"] == 0
    assert c["command"] == "sh -c 'cat /dev/zero > /dev/null'"
    assert c["interrupt_after"] >= 8 and c["status"] == 130
    assert d["command"] == "dmesg"
    assert [r.pattern for r in d["expect_not"]] == ["previous reset"]


def test_the_first_loop_runs_thirty_iterations_with_an_80_byte_payload(tmp_path):
    cmd = _runs(tmp_path)[0]["command"]
    words = re.search(r"for n in ([0-9 ]+);", cmd).group(1).split()
    assert words == [f"{i:02d}" for i in range(1, 31)]
    payload = re.search(r'echo "L\$n ([^"]*)"', cmd).group(1)
    assert len(payload) == 80


def test_the_second_loop_is_two_hundred_iterations_within_the_for_limits(tmp_path):
    cmd = _runs(tmp_path)[1]["command"]
    lists = re.findall(r"for \w+ in ([0-9 ]+);", cmd)
    assert len(lists) == 2
    sizes = [len(x.split()) for x in lists]
    assert sizes[0] * sizes[1] == 200
    assert all(n <= 32 and len(x) <= 256 for n, x in zip(sizes, lists))


def test_the_no_psram_script_is_the_same_but_for_a_direct_cat(tmp_path):
    full, nopsram = _runs(tmp_path), _runs(tmp_path, SCRIPT_NO_PSRAM)
    assert len(nopsram) == 4
    for step in nopsram:
        assert shell.check_command(step["command"]) is None, step["command"]
    assert nopsram[2]["command"] == "cat /dev/zero > /dev/null"
    assert nopsram[2]["interrupt_after"] >= 8 and nopsram[2]["status"] == 130
    for i in (0, 1, 3):
        assert nopsram[i]["command"] == full[i]["command"]
    assert nopsram[3]["command"] == "dmesg"


def test_each_script_header_names_its_board_and_the_reason_for_its_cat():
    full = _git("show", f":{SCRIPT}")
    nopsram = _git("show", f":{SCRIPT_NO_PSRAM}")
    assert "has /bin/sh" in full and "blocks 100 ms" in full and "4.9 s" in full
    assert "no-PSRAM" in nopsram and "no\n# /bin/sh" in nopsram


GUARDED = {
    "kernel/duneos_kernel/src/api.c": [
        "api_read", "api_write", "api_open", "api_close", "api_stat", "api_opendir",
        "api_readdir", "duneos_api_lseek", "duneos_api_ioctl", "duneos_api_fstat",
        "api_mkdir", "api_rmdir", "api_unlink", "api_rename", "api_dup2", "api_dprintf",
    ],
    "kernel/duneos_kernel/src/symbols.c": [
        "duneos_read", "duneos_write", "duneos_open", "duneos_close", "duneos_stat",
        "duneos_opendir", "duneos_readdir_guarded", "duneos_lseek_guarded",
        "duneos_ioctl_guarded", "duneos_fstat_guarded", "duneos_mkdir_guarded",
        "duneos_rmdir_guarded", "duneos_unlink_guarded", "duneos_rename_guarded",
        "duneos_dup2", "duneos_dprintf",
    ],
}


def _body(src, name):
    m = re.search(r"^static [^\n;]*\b%s\s*\(.*?\)\n\{\n(.*?)^\}" % re.escape(name), src, re.S | re.M)
    assert m, name
    return m.group(1)


def test_every_file_and_device_wrapper_asks_the_idle_guard_first():
    for path, names in GUARDED.items():
        src = _git("show", f":{path}")
        for name in names:
            body = _body(src, name).lstrip()
            assert body.startswith("duneos_idle_guard_point();"), (path, name)


def test_the_export_table_points_the_guarded_calls_at_their_wrappers():
    src = _git("show", ":kernel/duneos_kernel/src/symbols.c")
    for sym, fn in (("fstat", "duneos_fstat_guarded"), ("unlink", "duneos_unlink_guarded"),
                    ("rename", "duneos_rename_guarded"), ("mkdir", "duneos_mkdir_guarded"),
                    ("rmdir", "duneos_rmdir_guarded"), ("lseek", "duneos_lseek_guarded"),
                    ("ioctl", "duneos_ioctl_guarded"), ("readdir", "duneos_readdir_guarded")):
        assert re.search(r'SYM(?:_P)?\("%s",\s+%s\b' % (sym, fn), src), sym
    api = _git("show", ":kernel/duneos_kernel/src/api.c")
    assert ".fstat    = duneos_api_fstat," in api


def test_the_idle_hook_is_refused_twice_and_a_failed_start_turns_the_guard_off():
    osal = _git("show", ":kernel/duneos_kernel/src/osal_freertos.c")
    assert "if (s_idle_hook) return -EBUSY;" in osal
    point = _git("show", ":kernel/duneos_kernel/src/idle_guard_point.c")
    assert "duneos_idle_guard_disable(&s_guard)" in point
