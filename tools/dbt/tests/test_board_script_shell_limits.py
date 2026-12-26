"""A command line of a board script fits the shell that will read it.

The shell refuses, and runs nothing, a line over its line buffer, a `for` list over its word
count or byte budget, and a command over its word count ("shell: too many words"). A script that
trips one fails on the board only, after the kernel is built and flashed. The limits are read
from the shell's own sources in the git index, so raising one there moves the check with it.
"""

import re
import subprocess
from pathlib import Path

import pytest

from dbt import shell

REPO_ROOT = Path(__file__).resolve().parents[3]
CORE = "apps/system/shell_core/shell_core.c"
CMDS = "apps/system/shell_core/shell_cmds.c"


def _blob(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"], text=True,
                          capture_output=True, check=True).stdout


def _define(text: str, name: str) -> int:
    m = re.search(rf"^#define\s+{name}\s+(\d+)", text, re.M)
    assert m, f"{name} is not defined as a number any more: update this test"
    return int(m.group(1))


def limits() -> dict:
    core, cmds = _blob(CORE), _blob(CMDS)
    words = {int(n) for n in re.findall(r"expand_refused\((\d+)\)", cmds)}
    assert len(words) == 1, f"the command word limit is no longer one number: {words}"
    return {"line": _define(core, "LINE_MAX_LEN") - 1,
            "for_words": _define(cmds, "FOR_WORDS_MAX"),
            "for_bytes": _define(cmds, "FOR_WORDS_BYTES") - 1,
            "words": words.pop()}


SCRIPTS = sorted(REPO_ROOT / p for p in subprocess.run(
    ["git", "ls-files", "tests/board/*.yaml"], cwd=REPO_ROOT, text=True,
    capture_output=True, check=True).stdout.split())


def _runs(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step
        elif step["kind"] == "repeat":
            yield from _runs(step["steps"])


def _refusal(rx) -> bool:
    """The step expects the shell's own refusal: it is there to prove the limit."""
    return bool(rx.search("shell: too many words (max 22)") or rx.search("shell: too many words (max 32)")
                or rx.search("shell: line too long"))


def for_lists(command: str) -> list[str]:
    return re.findall(r"\bfor\s+\w+\s+in\s+([^;]*?)\s*;\s*do\b", command)


def words_of_commands(command: str) -> list[int]:
    """Words of each simple command, split at ; | & and the control words, quotes kept whole."""
    out = []
    for part in re.split(r"\s*(?:;|\|\||&&|\||&)\s*", command):
        part = re.sub(r"^\s*(?:do|then|else)\b", "", part)
        part = re.sub(r"^\s*for\s+\w+\s+in\b.*", "", part) if part.lstrip().startswith("for ") else part
        toks = re.findall(r"""'[^']*'|"[^"]*"|\S+""", part)
        if toks:
            out.append(len(toks))
    return out


def test_the_limits_are_read_from_the_shell():
    got = limits()
    assert got["line"] > 100 and got["for_words"] >= 8 and got["for_bytes"] >= 64 and got["words"] >= 8


def test_a_step_that_expects_the_refusal_is_the_only_one_allowed_past_a_limit():
    refusers = [p.name for p in SCRIPTS for s in _runs(shell.parse_script(p))
                if any(_refusal(rx) for rx in s["expect"])]
    assert refusers and set(refusers) <= {n for n in refusers if n.startswith("linux-01-shell")}


def test_the_scanner_catches_the_script_that_failed_on_the_core():
    got = limits()
    fifty = "for n in " + " ".join(str(i) for i in range(1, 51)) + "; do i2cget -y 0 0x68 0x75; done"
    assert len(for_lists(fifty)[0].split()) > got["for_words"]
    ok = "for n in 1 2 3; do i2cget -y 0 0x68 0x75; done"
    assert len(for_lists(ok)[0].split()) <= got["for_words"]
    assert max(words_of_commands("i2cget -y 0 0x68 0x75 | cat")) == 5


@pytest.mark.parametrize("script", SCRIPTS, ids=lambda p: p.name)
def test_every_command_of_a_board_script_fits_the_shell(script):
    got = limits()
    bad = []
    for step in _runs(shell.parse_script(script)):
        cmd = step["command"]
        if any(_refusal(rx)
               for rx in step["expect"]):
            continue
        if len(cmd) > got["line"]:
            bad.append(f"{len(cmd)} characters (max {got['line']}): {cmd[:60]}")
        for lst in for_lists(cmd):
            if len(lst.split()) > got["for_words"]:
                bad.append(f"for list of {len(lst.split())} words (max {got['for_words']}): {cmd[:60]}")
            if len(lst) > got["for_bytes"]:
                bad.append(f"for list of {len(lst)} bytes (max {got['for_bytes']}): {cmd[:60]}")
        if any(n > got["words"] for n in words_of_commands(cmd)):
            bad.append(f"a command of more than {got['words']} words: {cmd[:60]}")
    assert not bad, f"{script.name}: " + "; ".join(bad)
