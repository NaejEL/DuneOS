"""BENCH-FIX-01 — one network daemon at a time on a board without PSRAM is a rule of
the programs the person uses: Settings (hostapd), the wifi app and wifiscan
(wpa_supplicant) start a daemon only through sdk/net/net_exclusive.c, never with their own
launch call. A private launch would skip the message, the stop and the wait.

Reads tracked content from the git index."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

USERS = {
    "settings": ("apps/user/settings", "NETX_ACCESS_POINT"),
    "wifi": ("apps/user/wifi", "NETX_STATION"),
    "wifiscan": ("apps/user/wifiscan", "NETX_STATION"),
}
LAUNCH = re.compile(r"duneos_supervisor_launch(?:_policy)?\s*\(")
DAEMON = re.compile(r"hostapd|wpa_supplicant|DAEMON_NAME")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _sources(app_dir: str) -> dict[str, str]:
    return {p: _git("show", f":{p}") for p in _git("ls-files", "--", app_dir).splitlines()
            if p.endswith(".c")}


def private_launches(files: dict[str, str]) -> list[str]:
    """Launch calls whose statement names a network daemon."""
    bad = []
    for path, text in files.items():
        for stmt in re.split(r"[;{}]", text):
            if LAUNCH.search(stmt) and DAEMON.search(stmt):
                bad.append(path)
                break
    return bad


def test_no_app_launches_a_network_daemon_by_itself():
    for app, (app_dir, _role) in USERS.items():
        assert private_launches(_sources(app_dir)) == [], app


def test_each_app_starts_its_daemon_through_the_shared_rule():
    for app, (app_dir, role) in USERS.items():
        text = "\n".join(_sources(app_dir).values())
        assert f"netx_start(&ops, {role})" in text, app


def test_each_manifest_links_the_shared_code():
    for app, (app_dir, _role) in USERS.items():
        manifest = _git("show", f":{app_dir}/duneos.yaml")
        assert "$SDK/net/net_exclusive.c" in manifest, app
        assert "$SDK/net/net_exclusive_sys.c" in manifest, app


def test_a_private_launch_is_caught():
    bad = {"a.c": 'if (duneos_supervisor_launch("/bin/" DAEMON_NAME ".dap") != 0) return -1;'}
    ok = {"b.c": 'duneos_supervisor_launch(path); /* hostapd */\nnetx_start(&ops, NETX_STATION);'}
    assert private_launches(bad) == ["a.c"]
    assert private_launches(ok) == []
