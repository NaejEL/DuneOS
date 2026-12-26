"""A profile that ships a daemon ships `service`: without it the only way to take one down
for good is a reboot that brings it straight back.

Reads the git index, never the working tree (LEG-38): `git add` before running
the suite, or you measure the previous tree.
"""

import subprocess
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]

DAEMONS = {"syslogd", "wpa_supplicant", "ntpd", "telnetd", "battery_daemon"}


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


@pytest.fixture(scope="module")
def profiles():
    out = {}
    for line in git("ls-files", "-s", "profiles/*/profile.yaml").splitlines():
        meta, _, path = line.partition("\t")
        sha = meta.split()[1]
        doc = expand_doc(yaml.safe_load(git("cat-file", "blob", sha)) or {})
        out[path.split("/")[1]] = set(doc.get("apps_flash") or [])
    return out


def test_every_profile_with_a_daemon_ships_the_service_command(profiles):
    with_daemons = {name for name, apps in profiles.items() if apps & DAEMONS}
    assert {"cardputer-default", "t-embed-full", "guition-jc4880p443c-default"} <= with_daemons, sorted(with_daemons)
    missing = sorted(name for name in with_daemons if "service" not in profiles[name])
    assert not missing, f"profiles ship a daemon without `service`: {missing}"


def test_the_service_bin_is_tracked_abi_1_with_fs_read_only():
    base = "apps/system/bin/service"
    assert {f"{base}/duneos.yaml", f"{base}/service.c"} <= set(git("ls-files", base).split())
    sha = git("ls-files", "-s", f"{base}/duneos.yaml").split()[1]
    manifest = yaml.safe_load(git("cat-file", "blob", sha))
    assert manifest["name"] == "service"
    assert manifest["required_abi_version"] == 1
    # FS_READ alone: duneos_bin_args() reads /tmp/.exec_args (ADR 047), start reads init.yaml.
    assert manifest["permissions"] == 32
