"""USB-02 — a bin app that reads its argv via `duneos_bin_args()` must declare
FS_READ (permissions bit 32): `duneos_bin_args` opens /tmp/.exec_args, which the
VFS permission layer gates on FS_READ. With `permissions: 0` the open fails,
argc is 0, and the app never sees its argument (confirmed on CardPuter hardware
for `usbmode` / `reboot`, USB-01 #75).

Everything is read from the git index (`git ls-files` + `git show :path`), never
the working tree, so the gate measures what is committed, not what this machine
has staged (the repo's test-hygiene rules: read tracked content, never a
gitignored artefact, never shell out to tools/dbt.py).
"""

import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

FS_READ = 1 << 5  # bit 32


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked_files(pathspec: str) -> list[str]:
    return [p for p in _git("ls-files", "--", pathspec).splitlines() if p]


def _tracked_text(path: str) -> str:
    return _git("show", f":{path}")


def _app_manifests() -> list[str]:
    return sorted(p for p in _tracked_files("apps")
                  if Path(p).name == "duneos.yaml")


def _reads_args(app_dir: str) -> bool:
    for path in _tracked_files(app_dir):
        if path.endswith(".c") and "duneos_bin_args(" in _tracked_text(path):
            return True
    return False


ARG_READING_APPS = sorted(
    str(Path(m).parent) for m in _app_manifests()
    if _reads_args(str(Path(m).parent)))


def test_some_apps_read_args():
    """Guard against a vacuous suite: the scan must find real apps (LEG-38)."""
    assert "apps/system/bin/usbmode" in ARG_READING_APPS
    assert "apps/system/bin/reboot" in ARG_READING_APPS
    assert "apps/system/bin/umount" in ARG_READING_APPS


@pytest.mark.parametrize("app_dir", ARG_READING_APPS)
def test_bin_args_app_declares_fs_read(app_dir):
    manifest = yaml.safe_load(_tracked_text(f"{app_dir}/duneos.yaml"))
    perms = manifest.get("permissions", 0)
    assert perms & FS_READ, (
        f"{app_dir} calls duneos_bin_args() but its manifest permissions "
        f"({perms}) lack FS_READ (bit {FS_READ}); /tmp/.exec_args open will "
        f"fail and argc will be 0")
