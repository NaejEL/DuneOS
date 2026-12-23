"""LINUX-03 — the clock is ntpd's, not the WiFi daemon's: SNTP is not linked into
wpa_supplicant, which holds no TIME bit, and the one place it asks for the clock is
the `ntpd -q` it starts where ntpd does not stay resident. Read from the git index
(LEG-38): `git add` before running the suite."""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
TIME = 1 << 12


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _wpa_files():
    return [f for f in _git("ls-files", "apps/system/wpa_supplicant").split()
            if f.endswith((".c", ".h"))]


def test_no_wpa_supplicant_source_calls_sntp():
    files = _wpa_files()
    assert files
    for f in files:
        text = _git("show", f":{f}")
        assert not re.search(r"\bsntp_\w+\s*\(", text), f
        assert "sntp.h" not in text, f
        assert "settimeofday" not in text, f


def test_wpa_supplicant_manifest_has_no_time_bit_and_no_sntp_source():
    m = yaml.safe_load(_git("show", ":apps/system/wpa_supplicant/duneos.yaml"))
    assert not m["permissions"] & TIME
    assert not any("sntp" in src for src in m.get("sources", []))


def test_sntp_lives_with_ntpd_and_not_in_the_sdk():
    tracked = set(_git("ls-files", "apps/system/ntpd", "sdk/net").split())
    assert "apps/system/ntpd/sntp.c" in tracked
    assert "apps/system/ntpd/sntp.h" in tracked
    assert "sdk/net/sntp.c" not in tracked
    assert "sdk/net/include/duneos/sntp.h" not in tracked


def test_the_fallback_starts_ntpd_with_dash_q():
    text = _git("show", ":apps/system/wpa_supplicant/wpa_supplicant.c")
    assert '"ntpd"' in text and '"-q"' in text
    assert "duneos_app_running(\"ntpd\")" in text


def test_every_profile_that_stages_wpa_supplicant_stages_ntpd():
    for path in _git("ls-files", "profiles").split():
        if not path.endswith("profile.yaml"):
            continue
        text = _git("show", f":{path}")
        if re.search(r"^\s*- wpa_supplicant\s*$", text, re.M):
            assert re.search(r"^\s*- ntpd\s*$", text, re.M), path


def _board_has_ethernet(board):
    doc = yaml.safe_load(_git("show", f":boards/{board}/board.yaml")) or {}
    nets = (doc.get("board") or {}).get("network") or []
    return any(n.get("type") != "wifi" for n in nets if isinstance(n, dict))


def test_every_ethernet_profile_starts_ntpd_resident():
    # wpa_supplicant only runs `ntpd -q` while the station is associated: a board whose link is
    # Ethernet gets its clock from a resident ntpd, which syncs on any default route.
    seen = 0
    for path in _git("ls-files", "profiles").split():
        if not path.endswith("profile.yaml"):
            continue
        doc = yaml.safe_load(_git("show", f":{path}"))
        if not _board_has_ethernet(doc["board"]):
            continue
        seen += 1
        started = [e for e in doc.get("init_flash", []) + doc.get("init_sd", [])
                   if Path(e["path"]).name == "ntpd.dap" and e.get("restart", "no") != "no"]
        assert started, path
    assert seen, "no profile of an Ethernet board: the check looked at nothing"


def test_ntpd_keeps_its_failure_streak_across_the_respawns_of_q():
    text = _git("show", ":apps/system/ntpd/ntpd.c")
    assert '"/run/ntpd_streak"' in text
    assert "streak_load(st)" in text and "streak_store(" in text
    # the refused-ntp.conf exit goes through the same bounded counter, in its own byte...
    refused = text[text.index("ntpd_conf_parse(text"):]
    assert "log_repeat_failed(&rep)" in refused.split("duneos_exit(2)")[0]
    assert "log_repeat_t rep = { st[STREAK_CONF] }" in refused
    # ...which a configuration that parses puts back to zero
    ok = refused.split("duneos_exit(2)")[1].split("static int sync_once")[0]
    assert "st[STREAK_CONF] = 0" in ok and "streak_store(st)" in ok
