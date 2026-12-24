"""BENCH-FIX-01 — a launch whose result is thrown away is a screen nobody brings
back: the handoff and restart section of `supervisor_task()` once relaunched the
parent and ignored the answer. Every call that launches an app in the supervisor's
exit path must use its return value.

Reads the supervisor source from the git index."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SUPERVISOR = "kernel/duneos_kernel/src/supervisor.c"

LAUNCHERS = ("duneos_supervisor_launch_policy", "duneos_supervisor_launch",
             "launch_policy_keeping")
DISCARDED = re.compile(r"^\s*(?:\(\s*void\s*\)\s*)?(?:%s)\s*\(" % "|".join(LAUNCHERS), re.M)


def _source() -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{SUPERVISOR}"],
                          capture_output=True, text=True, check=True).stdout


def discarded_launches(text: str) -> list[int]:
    start = text.index("static void supervisor_task(")
    end = text.index("static bool slot_pid_in_use(")
    body = text[start:end]
    return [body.count("\n", 0, m.start()) + 1 for m in DISCARDED.finditer(body)]


def test_the_exit_path_uses_every_launch_result():
    assert discarded_launches(_source()) == []


def test_the_scan_sees_the_launches():
    text = _source()
    start = text.index("static void supervisor_task(")
    assert "launch_policy_keeping(" in text[start:]


def test_a_discarded_launch_is_caught():
    bad = ("static void supervisor_task(void *a)\n{\n"
           "    duneos_supervisor_launch_policy(parent, 1);\n}\n"
           "static bool slot_pid_in_use(int pid)\n")
    good = ("static void supervisor_task(void *a)\n{\n"
            "    int e = duneos_supervisor_launch_policy(parent, 1);\n}\n"
            "static bool slot_pid_in_use(int pid)\n")
    assert discarded_launches(bad) == [3]
    assert discarded_launches(good) == []


def test_a_launch_cast_to_void_is_caught():
    bad = ("static void supervisor_task(void *a)\n{\n"
           "    (void)duneos_supervisor_launch_policy(parent, 1);\n}\n"
           "static bool slot_pid_in_use(int pid)\n")
    assert discarded_launches(bad) == [3]
