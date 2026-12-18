"""SCRIPT-04: the job limits are named macros that fit the kernel's child
budget, the resident shell keeps a stack no larger than before and no idle
hook, and `help` names the syntax `sh` runs. Read from the git index (never the
working tree); behaviour is covered by the host C suites."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
CHILD_TABLE = "kernel/duneos_kernel/include/duneos/child_table.h"


def _tracked_text(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _define(text, name):
    m = re.search(rf"^#define\s+{name}\s+(\d+)\b", text, flags=re.M)
    assert m, name
    return int(m.group(1))


def test_job_limits_are_named_macros():
    jobs = _tracked_text("apps/system/shell_core/shell_jobs.h")
    assert _define(jobs, "SHELL_JOBS_MAX") > 0
    assert _define(jobs, "SHELL_JOB_TEXT_MAX") > 0


def test_a_full_job_table_and_a_foreground_pipeline_fit_the_child_budget():
    jobs = _define(_tracked_text("apps/system/shell_core/shell_jobs.h"), "SHELL_JOBS_MAX")
    stream = _define(_tracked_text("apps/system/shell_core/shell_wait.h"), "SHELL_STREAM_MAX")
    per_parent = _define(_tracked_text(CHILD_TABLE), "DUNEOS_CHILD_PER_PARENT")
    assert jobs + stream - 1 <= per_parent


def test_sh_and_its_children_fit_the_child_table():
    table = _tracked_text(CHILD_TABLE)
    assert 1 + _define(table, "DUNEOS_CHILD_PER_PARENT") <= _define(table, "DUNEOS_CHILD_MAX")


def test_the_line_editor_carries_no_job_hook():
    src = _tracked_text("apps/system/shell_core/shell_core.c")
    assert "shell_jobs_idle" not in src


def test_help_names_the_syntax_sh_runs():
    src = _tracked_text("apps/system/shell_core/shell_cmds.c")
    m = re.search(r"static void cmd_help\(.*?\n}\n", src, flags=re.S)
    assert m
    for word in ("jobs", "wait", "&", "$!", "( ", "sh"):
        assert word in m.group(0), word


def test_usb_shell_stack_is_no_larger_than_before():
    m = re.search(r"^stack_size:\s*(\d+)", _tracked_text("apps/system/usb_shell/duneos.yaml"),
                  flags=re.M)
    assert m is None or int(m.group(1)) <= 11264


def test_usb_shell_stack_is_smaller_where_the_shell_is_thin():
    text = _tracked_text("apps/system/usb_shell/duneos.yaml")
    full = int(re.search(r"^stack_size:\s*(\d+)", text, flags=re.M).group(1))
    thin = int(re.search(r"^stack_size_psram:\s*(\d+)", text, flags=re.M).group(1))
    assert thin < full <= 11264


def _preprocess(text, defined, undefined):
    """The lines of `text` that survive `#ifdef`/`#ifndef`/`#else`/`#endif` on the
    named macros; a conditional on any other macro is kept as it is."""
    out, stack = [], []
    for line in text.split("\n"):
        m = re.match(r"#\s*(ifdef|ifndef)\s+(\w+)\s*$", line)
        known = m and m.group(2) in defined | undefined
        if known:
            v = m.group(2) in defined
            stack.append((True, v if m.group(1) == "ifdef" else not v))
            continue
        if re.match(r"#\s*(if|ifdef|ifndef)\b", line):
            stack.append((False, True))
        elif re.match(r"#\s*else\b", line) and stack and stack[-1][0]:
            stack[-1] = (True, not stack[-1][1])
            continue
        elif re.match(r"#\s*endif\b", line):
            if stack.pop()[0]:
                continue
        if all(on for _, on in stack):
            out.append(line)
    return "\n".join(out)


def test_a_board_without_psram_builds_the_shell_with_no_hand_off():
    src = _tracked_text("apps/system/shell_core/shell_cmds.c")
    old = _preprocess(src, {"SHELL_FULL", "SHELL_OLD"}, {"SHELL_SH", "SHELL_THIN"})
    for name in ("handoff", "shell_needs_sh", "state_write", "state_read", "cmd_path",
                 "shell_hand_word", "SHELL_JOBS_MAX", "job_register", "run_subshell"):
        assert name not in old, name
    assert "ext_bin_ok" not in old     # the SCRIPT-04 pipeline path
    sh = _preprocess(src, {"SHELL_FULL", "SHELL_SH"}, {"SHELL_OLD", "SHELL_THIN"})
    assert "run_subshell" in sh and "state_read" in sh


def _board_has_psram(board):
    text = _tracked_text(f"boards/{board}/board.yaml")
    m = re.search(r"^\s*psram_size_mb:\s*(\d+)", text, flags=re.M)
    return bool(m and int(m.group(1)) > 0)


def test_sh_ships_only_where_the_board_has_psram():
    names = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "profiles/*/profile.yaml"],
                           capture_output=True, text=True, check=True).stdout.split()
    assert names
    for path in names:
        text = _tracked_text(path)
        board = re.search(r"^board:\s*(\S+)", text, flags=re.M).group(1)
        ships = re.search(r"^\s*-\s*sh\s*$", text, flags=re.M) is not None
        assert ships <= _board_has_psram(board), path
