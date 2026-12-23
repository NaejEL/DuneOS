"""The LINUX-01 board scripts run only bins that the board's default profile carries in flash.

A bin that is only on the SD card, or on no card at all, either fails the step or, worse, a stale copy
answers instead of the image's. The profiles come from the index (LEG-38); the scripts are new files read
from the working tree. Also: `sh`'s own diagnostics leave through shell_errline (one write per line).
"""

import re
import shlex
from pathlib import Path

import pytest

from dbt import shell
from dbt.tests.profile_index import tracked_profile

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARD_DIR = REPO_ROOT / "tests" / "board"

SCRIPT_PROFILES = {
    "linux-01-shell.yaml": ["cardputer-default", "m5stack-core-default", "t-embed-default",
                            "guition-jc4880p443c-default"],
    "linux-01-shell-resident.yaml": ["cardputer-default", "m5stack-core-default"],
    "linux-01-shell-sh.yaml": ["t-embed-default"],
    "linux-01-shell-grep.yaml": ["m5stack-core-default"],
}

BUILTINS = {"echo", "export", "test", "[", "cd", "for", "do", "done", "then", "fi", "if", "else"}


def _commands(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step["command"]
        elif step["kind"] == "repeat":
            yield from _commands(step["steps"])


def _bins(command: str) -> set[str]:
    found = set()
    command = re.sub(r"\d*>&\d", "", command)
    for segment in re.split(r"&&|\|\||;|\||&", command):
        try:
            words = shlex.split(segment)
        except ValueError:
            words = segment.split()
        while words and words[0] in ("do", "then", "else"):
            words = words[1:]
        if words and words[0] not in BUILTINS:
            found.add(words[0])
        if words and words[0] == "run" and len(words) > 1:
            found.add(words[1])
    return found


def _script_bins(name: str) -> set[str]:
    steps = shell.parse_script(BOARD_DIR / name)
    out: set[str] = set()
    for command in _commands(steps):
        out |= _bins(command)
    return out


@pytest.mark.parametrize("script", sorted(SCRIPT_PROFILES))
def test_a_script_runs_only_bins_its_boards_carry_in_flash(script):
    needed = _script_bins(script)
    assert list(_commands(shell.parse_script(BOARD_DIR / script)))
    for profile in SCRIPT_PROFILES[script]:
        flash = set(tracked_profile(profile)["apps_flash"])
        assert needed <= flash, f"{script} on {profile}: not in flash: {sorted(needed - flash)}"


def test_every_script_a_header_cites_exists():
    head = (BOARD_DIR / "linux-01-shell.yaml").read_text(encoding="utf-8")
    cited = set(re.findall(r"linux-01-shell-[a-z]+\.yaml", head))
    assert cited == {n for n in SCRIPT_PROFILES if n != "linux-01-shell.yaml"}
    for name in cited:
        assert (BOARD_DIR / name).is_file(), name


def test_sh_writes_a_diagnostic_line_in_one_write():
    sh = REPO_ROOT / "apps" / "system" / "bin" / "sh"
    assert '#include "sh_diag.h"' in (sh / "sh.c").read_text(encoding="utf-8")
    src = (sh / "sh_diag.h").read_text(encoding="utf-8")
    body = re.search(r"static inline void sh_outln\(const char \*s\)\s*\{(.*?)\n\}", src, re.S)
    assert body and "shell_errline(s, sh_ewrite)" in body.group(1)
