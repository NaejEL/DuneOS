"""No automated board step ever enables the balancing app's motors.

The motors are enabled by a person at the device, through two screens. A script under
tests/board may start `bala` with no argument or `probe ...`, and stop or kill it; any other
argument, or the word `enable` next to `bala`, fails here. Reads the git index (LEG-38).
"""

import shlex
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
HEADLESS = "tests/board/bala-headless.yaml"


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _scripts():
    return [p for p in _git("ls-files", "tests/board").splitlines()
            if p.endswith((".yaml", ".yml"))]


def _commands(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step["command"]
        elif step["kind"] == "repeat":
            yield from _commands(step["steps"])


def violation(command: str) -> str | None:
    """Why `command` could enable the motors, or None."""
    try:
        words = shlex.split(command)
    except ValueError:
        words = command.split()
    if "bala" not in words:
        return None
    if "enable" in words or any("enable" in w for w in words):
        return "mentions enable next to bala"
    if words[0] in ("stop", "kill"):
        return None
    at = words.index("bala")
    rest = words[at + 1:]
    if not rest or rest[0] == "probe":
        return None
    return f"runs bala with {rest[0]!r}"


@pytest.mark.parametrize("command", [
    "bala", "bala probe", "bala probe --watch 5", "run -b bala", "run -b bala probe --timing 100",
    "stop bala", "kill bala", "ps",
])
def test_the_allowed_forms_pass(command):
    assert violation(command) is None


@pytest.mark.parametrize("command", [
    "bala enable", "run -b bala enable", "bala --motors", "run bala go", "bala probe enable",
    "echo enable | bala",
])
def test_the_forbidden_forms_are_caught(command):
    assert violation(command) is not None


def test_no_board_script_can_enable_the_motors(tmp_path):
    from dbt import shell

    scripts = _scripts()
    assert HEADLESS in scripts
    for path in scripts:
        copy = tmp_path / Path(path).name
        copy.write_text(_git("show", f":{path}"), encoding="utf-8")
        try:
            steps = shell.parse_script(copy)
        except shell.ScriptError:
            continue
        for command in _commands(steps):
            assert violation(command) is None, f"{path}: {command!r} {violation(command)}"


def test_the_rule_is_stated_at_the_top_of_the_headless_script():
    head = "\n".join(_git("show", f":{HEADLESS}").splitlines()[:12])
    assert "RULE" in head and "motors" in head and "probe" in head


def test_the_headless_script_parses_and_covers_h1_to_h8(tmp_path):
    from dbt import shell

    copy = tmp_path / "bala-headless.yaml"
    copy.write_text(_git("show", f":{HEADLESS}"), encoding="utf-8")
    steps = shell.parse_script(copy)

    commands = [s["command"] for s in steps if s["kind"] == "run"]
    assert "bala probe" in commands
    assert "bala probe --timing 1000" in commands
    assert "stop launcher" in commands and "run -b bala" in commands
    assert "stop bala" in commands and "kill bala" in commands
    assert "start launcher" in commands
    assert [s["kind"] for s in steps].count("reboot") == 3
    klogs = [s for s in steps if s["kind"] == "klog"]
    assert len(klogs) == 3
    assert all(k["alerts"] == "none" and k["this_boot"] for k in klogs)
    assert any(s["kind"] == "sleep" and s["seconds"] == 60 for s in steps)
