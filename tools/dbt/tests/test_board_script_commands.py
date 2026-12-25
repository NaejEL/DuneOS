"""Every command of a board script exists in the profile the script names.

A script that runs `gpioinfo` fails with status 127 on a profile that leaves it out of the flash image,
and a script that waits for a "UARTn ready" line never passes on a board whose UART opens on demand.
Both only show on the board. A script names the profiles it is run on with a `# Profiles:` line; each
command word of its run steps must be a shell built-in or an app of the profile's flash image (a
headless run has no card to look at), and a script that expects a UART line names only profiles whose
board has a UART that opens at boot.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import profile_groups, shell  # noqa: E402

BUILTINS = {"cd", "pwd", "echo", "export", "unset", "env", "test", "[", "set", "true", "false", "exit",
            "help", "source", "local", "return", "shift", "break", "continue", "wait", "jobs", "read",
            "for", "do", "done", "if", "then", "elif", "else", "fi", "while", "case", "esac", "in"}
KEYWORD_HEADS = {"for", "do", "done", "if", "then", "elif", "else", "fi", "while", "case", "esac"}


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], text=True, capture_output=True,
                          check=True).stdout


def _scripts():
    out = []
    for path in _git("ls-files", "tests/board/*.yaml").split():
        m = re.search(r"^#\s*Profiles:\s*(.+)$", _git("show", f":{path}"), re.M)
        if m:
            out.append((path, m.group(1).replace(",", " ").split()))
    return out


SCRIPTS = _scripts()


def _runs(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step
        elif step["kind"] == "repeat":
            yield from _runs(step["steps"])


def command_words(command: str) -> set[str]:
    """The first word of each simple command of a line: after ; | & && || and the loop words."""
    found = set()
    for part in re.split(r"\s*(?:;|\|\||&&|\||&)\s*", command):
        toks = re.findall(r"""'[^']*'|"[^"]*"|\S+""", part)
        while toks and (toks[0] in KEYWORD_HEADS or re.match(r"^\w+=", toks[0])):
            if toks[0] == "for":
                toks = []
                break
            toks = toks[1:]
        if toks and not toks[0].startswith((">", "<", "/", "$", "(", "{")):
            found.add(toks[0].strip("'\""))
    return found


def _flash_apps(profile: str) -> set[str]:
    path = REPO_ROOT / "profiles" / profile / "profile.yaml"
    assert path.is_file(), f"no profile {profile}"
    cfg = yaml.safe_load(path.read_text())
    return set(profile_groups.apps_flash(cfg)) | set(profile_groups.apps_sd(cfg))


def test_the_scripts_that_name_profiles_are_found():
    names = {p for p, _ in SCRIPTS}
    assert {"tests/board/hal-ll-gpio.yaml", "tests/board/hal-ll-uart-cardputer.yaml"} <= names


def test_the_word_scanner_reads_loops_pipes_and_background_lines():
    got = command_words("for n in 1 2 3; do i2cget -y 0 0x68 0x75 | grep x; done; X=1 cat /a &")
    assert got == {"i2cget", "grep", "cat"}, got
    assert command_words("echo uart-alive") == {"echo"}


@pytest.mark.parametrize("path,profiles", SCRIPTS, ids=lambda v: v if isinstance(v, str) else "")
def test_every_command_of_a_script_is_in_its_profiles(path, profiles):
    steps = shell.parse_script(REPO_ROOT / path)
    words = set()
    for step in _runs(steps):
        words |= command_words(step["command"])
    words -= BUILTINS
    for profile in profiles:
        missing = sorted(words - _flash_apps(profile))
        assert not missing, f"{path}: {missing} are on neither the flash image nor the SD card of {profile}"


def _board_of(profile: str) -> dict:
    cfg = yaml.safe_load((REPO_ROOT / "profiles" / profile / "profile.yaml").read_text())
    board = yaml.safe_load((REPO_ROOT / "boards" / cfg["board"] / "board.yaml").read_text())
    return board["board"]


@pytest.mark.parametrize("path,profiles", SCRIPTS, ids=lambda v: v if isinstance(v, str) else "")
def test_a_script_that_waits_for_a_uart_line_names_only_boards_that_print_it(path, profiles):
    text = _git("show", f":{path}")
    if not re.search(r"UART\\d ready", text):
        pytest.skip("the script waits for no UART line")
    for profile in profiles:
        uarts = _board_of(profile).get("uart") or []
        assert any("pin_group" not in u for u in uarts), f"{profile}: no UART opens at boot"
