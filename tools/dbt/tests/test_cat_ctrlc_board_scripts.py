"""The Ctrl-C board scripts can run as written (ADR 087).

Every command of tests/board/cat-ctrlc-*.yaml names a shell builtin or a bin shipped in
apps/system/bin, uses only words the shell parses, and the script never lists /sd, erases a file
of /data, opens /dev/dsp or touches a pin. A command that waits for a key or for time carries an
`interrupt_after`, or ends by itself. Reads the git index (LEG-38).
"""
import re
import subprocess
from pathlib import Path

import pytest

from dbt import shell

REPO_ROOT = Path(__file__).resolve().parents[3]
FORBIDDEN = ("/sd", "/data", "/dev/dsp", "gpio", "rm ", "i2c", "tone", "play", "wpa_cli", "known")
WAITS = {"cat", "wc", "sleep", "ping", "tail", "head", "grep", "sed"}


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True, text=True,
                          check=True).stdout


SCRIPTS = [p for p in _git("ls-files", "tests/board").splitlines()
           if re.fullmatch(r"tests/board/cat-ctrlc-[a-z]+\.yaml", p)]


def _builtins():
    text = _git("show", ":apps/system/shell_core/shell_cmds.c")
    m = re.search(r'"export",\s*"unset".*?\};', text, re.S)
    return set(re.findall(r'"([^"]+)"', m.group(0))) | {"echo", "cd", "true", "false", "wait", "jobs"}


def _bins():
    return {Path(p).parts[3] for p in _git("ls-files", "apps/system/bin").splitlines()
            if len(Path(p).parts) > 4}


def _runs(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step
        elif step["kind"] == "repeat":
            yield from _runs(step["steps"])


def test_the_scripts_are_checked_in():
    assert sorted(SCRIPTS) == ["tests/board/cat-ctrlc-jtag.yaml", "tests/board/cat-ctrlc-uart.yaml"]


@pytest.mark.parametrize("name", SCRIPTS)
def test_every_command_is_one_the_shell_runs(name, tmp_path):
    text = _git("show", f":{name}")
    path = tmp_path / "s.yaml"
    path.write_text(text, encoding="utf-8")
    known = _builtins() | _bins()
    commands = [s for s in _runs(shell.parse_script(path))]
    assert commands
    for step in commands:
        cmd = step["command"]
        assert shell.check_command(cmd) is None, cmd
        for part in re.split(r"\s*(?:\|\||&&|;|\||&)\s*", cmd):
            part = part.strip()
            if not part or part in ("do", "done"):
                continue
            word = re.sub(r"^(while|do|then)\s+", "", part).split()[0]
            if word in ("true", "false"):
                continue
            assert word in known, f"{name}: `{word}` is neither a builtin nor a bin ({cmd})"
        first = cmd.split()[0]
        words = cmd.split()
        ends_alone = first == "sleep" and len(words) == 2 and words[1].isdigit() and int(words[1]) <= 30
        reads_a_file = any(w.startswith("/") for w in words[1:]) and "-f" not in words
        if first in WAITS and "&" not in cmd and not ends_alone and not reads_a_file:
            assert step["status"] == 130 and step["interrupt_after"], \
                f"{name}: `{cmd}` waits and is never interrupted"


@pytest.mark.parametrize("name", SCRIPTS)
def test_a_script_keeps_clear_of_the_owners_data(name):
    body = "\n".join(line for line in _git("show", f":{name}").splitlines()
                     if not line.lstrip().startswith("#"))
    for word in FORBIDDEN:
        assert word not in body, f"{name}: {word}"


def test_a_run_step_can_type_into_the_running_command(tmp_path):
    path = tmp_path / "s.yaml"
    path.write_text("steps:\n  - kind: run\n    command: sleep 3\n    send:\n      after: 1\n"
                    "      text: \"ab\"\n      repeat: 3\n", encoding="utf-8")
    assert shell.parse_script(path)[0]["send"] == (1.0, b"ababab")
    path.write_text("steps:\n  - kind: run\n    command: sleep 3\n    send: {text: ''}\n",
                    encoding="utf-8")
    with pytest.raises(shell.ScriptError):
        shell.parse_script(path)
