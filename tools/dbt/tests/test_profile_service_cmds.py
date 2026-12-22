"""SPEC-svc-01 criterion 8 — a profile with service commands ships stop and start.

A profile that ships `restart` or `services` lets its user see and poke at
services; without `stop` and `start` the only way to take one down for good is
a reboot that brings it straight back.

Reads the git index, never the working tree (LEG-38): `git add` before running
the suite, or you measure the previous tree.
"""

import subprocess
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]

SERVICE_CMDS = {"restart", "services"}
CONTROL_CMDS = {"stop", "start"}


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


def test_every_profile_with_service_commands_ships_stop_and_start(profiles):
    missing = {name: sorted(CONTROL_CMDS - apps)
               for name, apps in profiles.items()
               if apps & SERVICE_CMDS and not CONTROL_CMDS <= apps}
    assert not missing, f"profiles ship restart/services without stop/start: {missing}"


def test_the_check_is_not_vacuous(profiles):
    with_cmds = {name for name, apps in profiles.items() if apps & SERVICE_CMDS}
    # t-embed-gfx ships `services` but not `restart` (SPEC-svc-01 Q1).
    assert {"cardputer-default", "t-embed-gfx"} <= with_cmds, sorted(with_cmds)


def test_stop_and_start_bins_are_tracked_abi_1_with_fs_read_only():
    tracked = set(git("ls-files", "apps/system/bin/stop", "apps/system/bin/start").split())
    for cmd in sorted(CONTROL_CMDS):
        base = f"apps/system/bin/{cmd}"
        assert {f"{base}/duneos.yaml", f"{base}/{cmd}.c"} <= tracked, cmd
        sha = git("ls-files", "-s", f"{base}/duneos.yaml").split()[1]
        manifest = yaml.safe_load(git("cat-file", "blob", sha))
        assert manifest["name"] == cmd
        assert manifest["required_abi_version"] == 1
        # FS_READ alone: duneos_bin_args() reads /tmp/.exec_args (ADR 047).
        assert manifest["permissions"] == 32
