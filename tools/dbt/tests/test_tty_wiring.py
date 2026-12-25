"""The slot-death path of the supervisor releases the terminal of a task that dies (ADR 087).

supervisor.c cannot be built on the host, so the wiring is read from the git index (LEG-38): the
task that owned the console terminal gives it up where the supervisor reaps its slot, so a shell
restarted in another slot can claim it and has Ctrl-C again. The predicate is proved able to fail.
"""
import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
PATH = "kernel/duneos_kernel/src/supervisor.c"


def _index(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"], capture_output=True,
                          text=True, check=True).stdout


def _releases_with_the_children(text):
    return re.search(r"duneos_child_parent_gone\(&s_children, msg\.task, gone\);\s*"
                     r"duneos_tty_release\(duneos_console_tty\(\), msg\.task\);", text) is not None


def test_a_dying_owner_releases_the_console_terminal():
    assert _releases_with_the_children(_index(PATH))


def test_the_predicate_can_fail():
    text = _index(PATH)
    assert not _releases_with_the_children(text.replace("duneos_tty_release(duneos_console_tty(), msg.task);", ""))


SHELL = "apps/system/shell_core/shell_core.c"


def _brings_the_speed_home(text):
    return re.search(r"shell_feed\(&blk, &blen, line\);\s*#ifdef SHELL_TTY\s*if \(s_sigint\) sh_tty_home\(\);", text) is not None


def test_the_prompt_loop_brings_the_line_speed_home_after_a_ctrl_c():
    assert _brings_the_speed_home(_index(SHELL))


def test_the_shell_predicate_can_fail():
    text = _index(SHELL)
    assert not _brings_the_speed_home(text.replace("if (s_sigint) sh_tty_home();", ""))
