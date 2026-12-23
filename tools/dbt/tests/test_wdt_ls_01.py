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


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _steps(tmp_path):
    path = tmp_path / "wdt-ls-01.yaml"
    path.write_text(_git("show", f":{SCRIPT}"), encoding="utf-8")
    return shell.parse_script(path)


def _runs(tmp_path):
    return [s for s in _steps(tmp_path) if s["kind"] == "run"]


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
    assert c["command"] == "cat /dev/zero > /dev/null"
    assert c["interrupt_after"] >= 8 and c["status"] == 130
    assert d["command"] == "klog"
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
