"""FIT-01 - the text of `help` is a data file of every image that has a resident shell.

A string in the shell is 1.3 KB of resident RAM per shell, used or not. The text is
apps/system/shell_core/help.txt, installed as share/<app>/help.txt by the `data:` of each
shell; the shell reads it only when `help` runs.
"""

import re
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
SHELL_CORE = REPO_ROOT / "apps" / "system" / "shell_core"
RESIDENT_SHELLS = ("apps/system/usb_shell", "apps/system/uart_shell", "apps/system/jtag_shell",
                   "apps/system/telnetd", "apps/user/g_shell")


def test_every_resident_shell_ships_the_help_file():
    for app in RESIDENT_SHELLS:
        manifest = yaml.safe_load((REPO_ROOT / app / "duneos.yaml").read_text())
        srcs = [d["src"] for d in manifest.get("data", [])]
        assert "$ROOT/apps/system/shell_core/help.txt" in srcs, app


def test_the_help_text_is_not_a_string_in_the_shell_any_more():
    code = (SHELL_CORE / "shell_cmds.c").read_text()
    assert "Built-in commands:\\0" not in code
    assert "k_help" not in code
    assert "Pipes/redir:" not in code


def test_the_help_file_marks_the_lines_of_one_build_only():
    lines = (SHELL_CORE / "help.txt").read_text().splitlines()
    assert lines[0] == "Built-in commands:"
    assert max(len(line) for line in lines) < 111
    marked = [line for line in lines if re.match(r"\{[ot]\}", line)]
    assert {line[:3] for line in marked} == {"{o}", "{t}"}
    assert len(lines) == len(set(lines))
