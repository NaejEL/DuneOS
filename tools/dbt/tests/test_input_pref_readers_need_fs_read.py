"""SETTINGS-07 — an app that links libinput_fd.c needs FS_READ.

`duneos_input_open()` reads the two input preferences through `duneos_pref_get`,
which `open`s /data/settings/prefs; the kernel gates that on FS_READ at call time
(ADR 047). An app without bit 32 gets -EACCES and one `klog_w` deny line at every
start, and silently ignores the user's choice.

The tree is read from the git index, never the working tree; the proof that the
check can fail builds its own app under tmp_path.
"""

import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

FS_READ = 1 << 5  # bit 32
_READER = "libinput_fd.c"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked_manifests() -> dict[str, str]:
    paths = [p for p in _git("ls-files", "--", "apps").splitlines()
             if p.endswith("duneos.yaml")]
    return {p: _git("show", f":{p}") for p in paths}


def _readers(manifests: dict[str, str]) -> dict[str, int]:
    found = {}
    for path, text in manifests.items():
        doc = yaml.safe_load(text) or {}
        if any(str(s).endswith(_READER) for s in doc.get("sources") or []):
            found[str(Path(path).parent)] = doc.get("permissions", 0)
    return found


def _without_fs_read(readers: dict[str, int]) -> list[str]:
    return sorted(f"{app} (permissions {perms})"
                  for app, perms in readers.items() if not perms & FS_READ)


def test_the_scan_sees_settings_and_tvbgone():
    readers = _readers(_tracked_manifests())
    assert "apps/user/settings" in readers
    assert "apps/user/tvbgone" in readers


def test_every_libinput_reader_declares_fs_read():
    assert _without_fs_read(_readers(_tracked_manifests())) == []


def test_a_libinput_reader_without_fs_read_is_caught(tmp_path):
    bad = tmp_path / "apps" / "user" / "blind"
    bad.mkdir(parents=True)
    (bad / "duneos.yaml").write_text(
        "name: blind\npermissions: 769\nsources:\n  - $SDK/input/libinput_fd.c\n")
    ok = tmp_path / "apps" / "user" / "sighted"
    ok.mkdir()
    (ok / "duneos.yaml").write_text(
        "name: sighted\npermissions: 801\nsources:\n  - $SDK/input/libinput_fd.c\n")
    other = tmp_path / "apps" / "user" / "bystander"
    other.mkdir()
    (other / "duneos.yaml").write_text(
        "name: bystander\npermissions: 1\nsources:\n  - $SDK/input/libinput.c\n")

    manifests = {str(p.relative_to(tmp_path)): p.read_text()
                 for p in tmp_path.rglob("duneos.yaml")}
    bad_apps = _without_fs_read(_readers(manifests))
    assert len(bad_apps) == 1 and "blind" in bad_apps[0]
