"""The call sites the 2026-12-18 board-run fixes hang on.

The behaviour is proved by the host suites (test_child_wait, test_init_after,
test_radar_pace); these fail if the shipped code stops going through them.
Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _index(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _function(src: str, signature: str) -> str:
    start = src.index(signature)
    return src[start:src.index("\n}\n", start)]


def test_service_stop_refuses_every_shell_above_the_caller():
    body = _function(_index("kernel/duneos_kernel/src/supervisor.c"),
                     "static app_slot_t *svc_target(")
    assert "duneos_child_chain_reaches" in body
    assert "slot->task == osal_task_current()" not in body


def test_radar_loop_never_waits_less_than_the_yield():
    src = _index("apps/user/radar/radar.c")
    assert "radar_wait_ms(" in src
    assert "struct timeval tv = { 0, dt * 1000 }" not in src


def test_init_registers_the_observer_before_it_launches():
    body = _function(_index("kernel/duneos_kernel/src/init.c"),
                     "int duneos_init_run(")
    assert body.index("duneos_supervisor_set_exit_observer") < body.rindex("launch_one(body.index("duneos_supervisor_set_exit_observer") < body.index("launch_one(&cfg->services")cfg->services")
