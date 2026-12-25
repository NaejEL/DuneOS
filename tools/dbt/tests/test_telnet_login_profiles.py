"""TELNET-LOGIN-01: an image that ships `telnetd` ships `login` (every connection runs it) and
`passwd` (the only way to set the password it asks for). Profiles are read from the git index,
groups expanded as `dbt system` does (LEG-38)."""

import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).parent))

from profile_index import tracked_profile  # noqa: E402


def _profiles() -> list[str]:
    out = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "--", "profiles"],
                         capture_output=True, text=True, check=True).stdout
    return sorted(Path(p).parent.name for p in out.splitlines() if p.endswith("/profile.yaml"))


PROFILES = _profiles()


def _apps(name: str) -> set[str]:
    doc = tracked_profile(name)
    return set(doc.get("apps_flash") or []) | set(doc.get("apps_sd") or [])


def test_a_profile_ships_telnetd_for_this_to_check_anything():
    assert any("telnetd" in _apps(p) for p in PROFILES)


@pytest.mark.parametrize("name", PROFILES)
def test_telnetd_never_ships_without_its_login_and_passwd(name):
    apps = _apps(name)
    if "telnetd" not in apps:
        pytest.skip("no telnetd")
    assert {"login", "passwd"} <= apps


def test_the_shipped_manifests_name_the_sources_the_login_needs():
    import yaml
    for app, path in (("login", "apps/system/bin/login/duneos.yaml"),
                      ("passwd", "apps/system/bin/passwd/duneos.yaml"),
                      ("telnetd", "apps/system/telnetd/duneos.yaml")):
        text = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                              capture_output=True, text=True, check=True).stdout
        doc = yaml.safe_load(text)
        assert doc["name"] == app
        assert "$ROOT/lib/auth/shadow.c" in doc["sources"]
    login = yaml.safe_load(subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", ":apps/system/bin/login/duneos.yaml"],
        capture_output=True, text=True, check=True).stdout)
    assert "$ROOT/lib/auth/sha512.c" in login["sources"]
    telnetd = yaml.safe_load(subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", ":apps/system/telnetd/duneos.yaml"],
        capture_output=True, text=True, check=True).stdout)
    assert "$ROOT/lib/auth/sha512.c" not in telnetd["sources"], \
        "the hash code belongs to login, which is loaded only during a login"
