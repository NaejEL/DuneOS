"""TWDT-01 — an app loop must not read a failed select() as a timeout.

esp_vfs_select returns -1 at once (errno EINTR, IDF v6.0.1 vfs_calls.c) when a
VFS refuses its registration. A loop written `if (select(...) <= 0) {...;
continue;}` then runs flat out at its own priority, starves IDLE0 and the task
watchdog resets the board. Such a loop goes through `duneos_input_select`
(sdk/input/libinput_fd.c), which waits out the timeout on an error.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

SPINNERS = ["launcher/launcher.c", "settings/settings.c", "wifi/wifi.c",
            "wifiscan/wifiscan.c"]

# A raw select() whose result is compared "<= 0" (timeout and error alike).
RAW_SELECT_LE0 = re.compile(r"(?<![\w])select\s*\([^;]*?\)\s*<=\s*0")
RAW_SELECT_ASSIGNED_LE0 = re.compile(
    r"(\w+)\s*=\s*select\s*\([^;]*;\s*if\s*\(\s*\1\s*<=\s*0")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked(pathspec: str) -> list[str]:
    return [p for p in _git("ls-files", "--", pathspec).splitlines()
            if p.endswith(".c")]


def _text(path: str) -> str:
    return _git("show", f":{path}")


def test_the_scan_sees_the_four_loops():
    """Guard against a vacuous suite (LEG-38)."""
    tracked = set(_tracked("apps/user"))
    for rel in SPINNERS:
        assert f"apps/user/{rel}" in tracked


def test_no_app_loop_spins_on_select_error():
    offenders = []
    for path in _tracked("apps/user") + _tracked("sdk"):
        src = _text(path)
        if RAW_SELECT_LE0.search(src) or RAW_SELECT_ASSIGNED_LE0.search(src):
            offenders.append(path)
    assert not offenders, (
        "select() <= 0 read as a timeout spins when select fails at once; "
        "use duneos_input_select: " + ", ".join(offenders))


def test_the_four_loops_use_the_sdk_helper():
    for rel in SPINNERS:
        assert "duneos_input_select(" in _text(f"apps/user/{rel}"), rel
