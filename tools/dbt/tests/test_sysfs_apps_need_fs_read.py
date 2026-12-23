"""An app that reads /sys or /proc, directly or through an SDK helper that does
(battery_sys_*, backlight_*, the status bar), must declare FS_READ: reading any
attribute or proc file needs FS_READ only (ADR 084), and a writing consumer of the
backlight adds FB | FS_WRITE. Read from the git index, never the working tree.
"""

import re
import subprocess
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

FS_READ = 1 << 5
FS_WRITE = 1 << 6
FB = 1 << 9

READERS = re.compile(
    r'"/sys/|"/proc/|battery_sys_(read|level)\b|backlight_(open|get|apply_saved)\b|ui_statusbar')
BACKLIGHT_WRITERS = re.compile(r'backlight_(set|apply_saved)\b')


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked(pathspec: str) -> list[str]:
    return [p for p in _git("ls-files", "--", pathspec).splitlines() if p]


def _sources(app_dir: str) -> str:
    return "\n".join(_git("show", f":{p}") for p in _tracked(app_dir)
                     if p.endswith((".c", ".h")))


APPS = sorted(str(Path(p).parent) for p in _tracked("apps")
              if Path(p).name == "duneos.yaml")
READING_APPS = [a for a in APPS if READERS.search(_sources(a))]
WRITING_APPS = [a for a in APPS if BACKLIGHT_WRITERS.search(_sources(a))]


def _perms(app_dir: str) -> int:
    return (yaml.safe_load(_git("show", f":{app_dir}/duneos.yaml")) or {}).get("permissions", 0)


def test_the_scan_finds_real_consumers():
    assert "apps/user/settings" in READING_APPS
    assert "apps/user/test_fb" in READING_APPS
    assert "apps/system/bin/ifconfig" in READING_APPS
    assert "apps/system/bin/battery" in READING_APPS
    assert "apps/user/launcher" in READING_APPS


@pytest.mark.parametrize("app_dir", READING_APPS)
def test_a_sys_or_proc_reader_declares_fs_read(app_dir):
    assert _perms(app_dir) & FS_READ, (
        f"{app_dir} reads /sys or /proc (or calls an SDK helper that does) but "
        f"its permissions ({_perms(app_dir)}) lack FS_READ ({FS_READ})")


@pytest.mark.parametrize("app_dir", WRITING_APPS)
def test_a_backlight_writer_declares_fb_and_fs_write(app_dir):
    perms = _perms(app_dir)
    assert perms & FB and perms & FS_WRITE, (
        f"{app_dir} sets the backlight but its permissions ({perms}) lack FB | FS_WRITE")
