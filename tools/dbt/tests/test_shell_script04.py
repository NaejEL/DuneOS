"""SCRIPT-04: the job limits are named macros that fit the kernel's child
budget, the shell's stack stays as sized, the help names the new syntax and
the idle hook sits only where the line editor times out. Read from the git
index (never the working tree); behaviour is covered by the host C suites."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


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
    per_parent = _define(
        _tracked_text("kernel/duneos_kernel/include/duneos/child_table.h"),
        "DUNEOS_CHILD_PER_PARENT")
    assert jobs + stream - 1 <= per_parent


def test_usb_shell_keeps_its_stack_size():
    m = re.search(r"^stack_size:\s*(\d+)", _tracked_text("apps/system/usb_shell/duneos.yaml"),
                  flags=re.M)
    assert m and int(m.group(1)) == 11264


def test_help_names_the_new_syntax():
    src = _tracked_text("apps/system/shell_core/shell_cmds.c")
    m = re.search(r"static void cmd_help\(.*?\n}\n", src, flags=re.S)
    assert m
    for word in ("jobs", "wait", "&", "$!", "( "):
        assert word in m.group(0), word


def test_the_idle_hook_runs_only_when_the_editor_times_out():
    src = _tracked_text("apps/system/shell_core/shell_core.c")
    body = re.sub(r"^static int\s+shell_jobs_idle\(void\);\n", "", src, flags=re.M)
    assert body.count("shell_jobs_idle()") == 1
    at = body.index("shell_jobs_idle()")
    branch = body.rfind("if (r <= 0) {", 0, at)
    assert branch != -1 and at - branch < 120
