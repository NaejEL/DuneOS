"""PROC-01 — every image with a shell ships ps, kill, stop, services and start,
and `dbt system check` refuses one that does not.

Tracked content is read from the git index (LEG-38): `git add` before running
the suite, or you measure the previous tree.
"""

import subprocess
import sys
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import system  # noqa: E402

SHELLS = {"usb_shell", "uart_shell", "jtag_shell", "telnet_shell"}
TOOLS = {"ps", "kill", "stop", "services", "start"}
DEVKITS = ("esp32s3-devkitc-default", "esp32c3-devkitc-default",
           "esp32p4-devkitm-default")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def _blob(path):
    sha = git("ls-files", "-s", path).split()[1]
    return yaml.safe_load(git("cat-file", "blob", sha)) or {}


@pytest.fixture(scope="module")
def profiles():
    out = {}
    for line in git("ls-files", "-s", "profiles/*/profile.yaml").splitlines():
        meta, _, path = line.partition("\t")
        doc = expand_doc(yaml.safe_load(git("cat-file", "blob", meta.split()[1])) or {})
        out[path.split("/")[1]] = doc
    return out


def test_kill_manifest_is_tracked_abi_20_with_fs_read_only():
    tracked = set(git("ls-files", "apps/system/bin/kill").split())
    assert {"apps/system/bin/kill/duneos.yaml", "apps/system/bin/kill/kill.c",
            "apps/system/bin/kill/kill_cli.c"} <= tracked
    manifest = _blob("apps/system/bin/kill/duneos.yaml")
    assert manifest["name"] == "kill"
    assert manifest["required_abi_version"] == 20
    assert manifest["permissions"] == 32


def test_every_profile_with_a_shell_ships_the_process_tools(profiles):
    missing = {}
    for name, doc in profiles.items():
        apps = set(doc.get("apps_flash") or [])
        if apps & SHELLS and not TOOLS <= apps:
            missing[name] = sorted(TOOLS - apps)
    assert not missing, f"profiles with a shell lack process tools: {missing}"


def test_the_profile_check_is_not_vacuous(profiles):
    covered = {name for name, doc in profiles.items()
               if set(doc.get("apps_flash") or []) & SHELLS}
    assert {"cardputer-recovery", "t-embed-recovery", "cardputer-default",
            "t-embed-default", "kincony-a16-default"} <= covered, sorted(covered)


def test_the_devkit_profiles_still_have_no_apps(profiles):
    for name in DEVKITS:
        assert not profiles[name].get("apps_flash"), name


def test_every_tracked_profile_passes_the_rule(profiles):
    for name, doc in profiles.items():
        assert system.process_tools_error(doc) is None, name


def _profile(apps):
    return {"name": "p-under-test", "board": "tb", "apps_flash": list(apps)}


@pytest.mark.parametrize("shell,missing", [
    ("usb_shell", "kill"),
    ("usb_shell", "ps"),
    ("uart_shell", "stop"),
    ("usb_shell", "services"),
])
def test_check_profile_refuses_a_shell_without_a_process_tool(
        monkeypatch, tmp_path, capsys, shell, missing):
    (tmp_path / "boards" / "tb").mkdir(parents=True)
    (tmp_path / "boards" / "tb" / "board.yaml").write_text("board:\n  name: plain\n")
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(system, "_read_sdkconfig", lambda board: [])
    apps = [shell, "reboot", *(set(system.PROCESS_TOOLS) - {missing})]
    monkeypatch.setattr(system, "_app_map", lambda: {a: tmp_path for a in apps})
    monkeypatch.setattr(system, "load_manifest", lambda p: {"permissions": 0})
    monkeypatch.setattr(system, "validate_manifest", lambda m: None)
    monkeypatch.setattr(system, "check_app", lambda *a: [])

    assert system.check_profile(_profile(apps)) == 1
    out = capsys.readouterr().out
    assert "p-under-test" in out
    assert f"`{missing}`" in out


def test_check_profile_accepts_a_profile_without_a_shell(monkeypatch, tmp_path):
    (tmp_path / "boards" / "tb").mkdir(parents=True)
    (tmp_path / "boards" / "tb" / "board.yaml").write_text("board:\n  name: plain\n")
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(system, "_read_sdkconfig", lambda board: [])
    monkeypatch.setattr(system, "_app_map", lambda: {})
    assert system.check_profile(_profile([])) == 0
