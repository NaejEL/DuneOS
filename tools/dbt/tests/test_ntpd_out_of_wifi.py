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
