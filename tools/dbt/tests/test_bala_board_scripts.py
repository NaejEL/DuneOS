"""No automated board step ever enables the balancing app's motors.

The motors are enabled by a person at the device, through two screens. A script under
tests/board may start `bala` only with `--motors-off` first, or `probe ...`, `bala_leds demo|watch ...`, and stop or kill; any other
argument, or the word `enable` next to `bala`, fails here. Reads the git index (LEG-38).
"""

import re
import shlex
import subprocess
from pathlib import Path

import pytest

from dbt.tests.profile_index import expand_doc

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


def _raw_commands(text):
    return [m.group(1).strip().strip("'\"")
            for m in re.finditer(r"^\s*(?:-\s*)?command:\s*(.+)$", text, re.M)]


def _words(command: str) -> list[str]:
    try:
        return shlex.split(command)
    except ValueError:
        return command.split()


def _segment_violation(command: str) -> str | None:
    words = _words(command)
    if "bala_leds" in words:
        rest = words[words.index("bala_leds") + 1:]
        if rest and rest[0] in ("demo", "watch"):
            return None
        return f"runs bala_leds with {rest[0] if rest else 'nothing'!r}"
    if "bala" not in words:
        return None
    if words[0] in ("kill", "killall") or words == ["service", "bala", "stop"]:
        return None
    rest = words[words.index("bala") + 1:]
    if rest and rest[0] == "probe":
        return None
    if rest[:1] != ["--motors-off"]:
        return "runs bala without --motors-off as its first argument: it enables the motors at launch"
    rest = rest[1:]
    if rest in ([], ["--remote"]):
        return None
    if len(rest) == 3 and rest[:2] == ["--remote", "--port"] and rest[2].isdigit():
        return None
    return f"runs bala with {rest[0]!r}"


def _without_redirections(command: str) -> str:
    command = re.sub(r"\s*\d*>&\d+", "", command)
    return re.sub(r"\s*\d*>>?\s*\S+", "", command)


def violation(command: str) -> str | None:
    """Why `command` could enable the motors, or None. Every segment of a pipeline or chain is judged."""
    command = _without_redirections(command)
    words = _words(command)
    if ("bala_leds" in words or "bala" in words) and any("enable" in w for w in words):
        return "mentions enable next to bala"
    for segment in re.split(r"&&|\|\||;|\||&", command):
        why = _segment_violation(segment)
        if why:
            return why
    return None


@pytest.mark.parametrize("command", [
    "bala --motors-off", "bala probe", "bala probe --watch 5", "bala --motors-off &", "bala probe --timing 100 &",
    "bala --motors-off > /dev/null 2>&1 &", "service bala stop", "killall bala", "ps", "bala --motors-off --remote &",
    "bala --motors-off --remote --port 8080", "bala_leds demo", "bala_leds demo --hold 200", "bala_leds watch 60",
    "bala_leds watch 60 --off", "bala_leds watch 5 --gauge",
    "bala_leds demo && bala_leds watch 5", "bala probe; ps",
])
def test_the_allowed_forms_pass(command):
    assert violation(command) is None


@pytest.mark.parametrize("command", [
    "bala", "bala &", "killall bala; bala", "service bala stop; bala", "killall bala && bala", "bala --remote", "bala --remote &", "bala --remote --motors-off", "bala --remote --motors-off --port 8080",
    "bala --remote --port 8080", "bala go > /dev/null 2>&1 &",
    "bala enable", "bala enable &", "bala --motors", "bala go", "bala probe enable",
    "echo enable | bala", "bala --remote enable", "bala --remote --enable", "bala --remote --port",
    "bala --remote --port 80 --motors",
    "bala leds", "bala leds demo", "bala leds watch 5", "bala_leds", "bala_leds enable",
    "bala_leds demo enable", "bala_leds drive", "bala_leds watch 5 --enable", "bala demo",
    "bala_leds demo && bala go", "bala_leds watch 5; bala_leds drive", "bala probe || bala go",
    "bala_leds demo | bala go", "bala_leds demo & bala go",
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
            commands = list(_commands(shell.parse_script(copy)))
        except shell.ScriptError:
            commands = _raw_commands(copy.read_text(encoding="utf-8"))
        for command in commands:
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
    assert "service launcher stop" in commands and "bala --motors-off > /dev/null 2>&1 &" in commands
    assert "service bala stop" in commands and "killall bala" in commands
    assert "service launcher start" in commands
    assert [s["kind"] for s in steps].count("reboot") == 4
    klogs = [s for s in steps if s["kind"] == "klog"]
    assert len(klogs) == 5
    assert all(k["this_boot"] for k in klogs)
    assert sum(k["alerts"] == "none" for k in klogs) == 3
    assert any(s["kind"] == "sleep" and s["seconds"] == 60 for s in steps)


_BUILTINS = {"cd", "pwd", "echo", "test", "set", "exit", "help", "true", "false"}


def _needed_programs(command: str):
    """Programs the shell must find on the image to run `command` (builtins need none)."""
    for part in command.split("|"):
        words = shlex.split(part)
        if not words:
            continue
        if words[0] not in _BUILTINS:
            yield words[0]


def test_every_command_of_the_headless_script_is_in_the_core_image(tmp_path):
    import yaml
    from dbt import shell

    copy = tmp_path / "bala-headless.yaml"
    copy.write_text(_git("show", f":{HEADLESS}"), encoding="utf-8")
    commands = list(_commands(shell.parse_script(copy)))
    profile = expand_doc(yaml.safe_load(_git("show", ":profiles/m5stack-core-default/profile.yaml")))
    image = set(profile["apps_flash"])
    for command in commands:
        for program in _needed_programs(command):
            assert program in image, f"{command!r}: {program!r} is not in m5stack-core-default"


def _parse_headless(tmp_path):
    from dbt import shell

    copy = tmp_path / "bala-headless.yaml"
    copy.write_text(_git("show", f":{HEADLESS}"), encoding="utf-8")
    return shell.parse_script(copy)


def test_no_expect_relies_on_matching_across_lines(tmp_path):
    for step in _parse_headless(tmp_path):
        for rx in step.get("expect", []) + step.get("expect_not", []):
            assert not rx.flags & re.DOTALL, rx.pattern
            assert "(?s" not in rx.pattern and "\\n" not in rx.pattern, rx.pattern


def test_h4_h5_and_h7_read_only_this_boots_klog_lines(tmp_path):
    from dbt import shell

    steps = _parse_headless(tmp_path)
    assert not [s for s in steps if s["kind"] == "run" and s["command"] == "dmesg"]
    klogs = [s for s in steps if s["kind"] == "klog"]
    h4, h5, *h7 = klogs
    marker = "I (1) klog: ring kept from previous boot\n"
    safe = ("I (1200) supervisor: 'bala' stopped at a safe point after 40 ms\n"
            "I (1201) bala: motors 0 (stop)\n")
    assert shell.klog_missing(h4, marker + safe) is None
    assert shell.klog_missing(h5, "I (900) boot: start\n" + marker + safe) is None
    for step in h7:
        assert shell.klog_missing(step, marker + "I (700) bala_safe: base zeroed\n") is None
    # the previous boot's lines must not satisfy a step
    assert shell.klog_missing(h5, safe + marker + "I (900) boot: start\n") is not None
    assert shell.klog_missing(h7[0], "I (7) bala_safe: base zeroed\n" + marker) is not None


def test_launcher_is_stopped_before_bala_and_the_telemetry_file_exists_before_it_runs(tmp_path):
    cmds = [s["command"] for s in _parse_headless(tmp_path) if s["kind"] == "run"]
    first_bala = next(i for i, c in enumerate(cmds) if c.startswith("bala "))
    assert cmds.index("service launcher stop") < first_bala
    assert cmds.index("cat /proc/meminfo") < cmds.index("service launcher stop")
    assert cmds.index("echo ready > /tmp/bala.txt") < cmds.index("bala --motors-off > /dev/null 2>&1 &")


def test_the_identification_code_is_not_in_the_device_image():
    files = _git("ls-files", "apps/user/bala").splitlines()
    assert not [f for f in files if "/" not in f[len("apps/user/bala/"):] and "bala_ident" in f]


REMOTE_SCRIPTS = ("tests/board/bala-remote-headless.yaml", "tests/board/bala-remote-peer.yaml")


def test_the_remote_scripts_are_tracked_and_state_the_rule():
    tracked = _scripts()
    for path in REMOTE_SCRIPTS:
        assert path in tracked
        head = "\n".join(_git("show", f":{path}").splitlines()[:8])
        assert "RULE" in head and "motors" in head


def test_the_remote_sources_and_scripts_never_name_the_motor_enable():
    paths = [p for p in _git("ls-files", "apps/user/test_bala_remote").splitlines()
             if p.endswith((".c", ".h", ".yaml"))]
    assert paths, "the test client's sources are not tracked"
    for path in paths + list(REMOTE_SCRIPTS):
        assert "enable" not in _git("show", f":{path}").lower(), path


def test_a_script_that_starts_bala_with_the_motors_on_fails_the_check(tmp_path):
    """The perturbation: the shipped script with one `--motors-off` taken out must be refused."""
    from dbt import shell

    text = _git("show", f":{HEADLESS}")
    assert "bala --motors-off > /dev/null 2>&1 &" in text
    bad = tmp_path / "bad.yaml"
    bad.write_text(text.replace("bala --motors-off > /dev/null 2>&1 &", "bala > /dev/null 2>&1 &", 1), encoding="utf-8")
    commands = list(_commands(shell.parse_script(bad)))
    assert any(violation(c) for c in commands)
