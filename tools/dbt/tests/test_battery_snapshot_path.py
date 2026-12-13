"""DUP-06 — /tmp/battery has one definition, AMBIENT_BATTERY_PATH.

Three spellings used to coexist: the ambient.h macro, a boardgen-emitted
gauge-path macro only battery_daemon read, and a bare literal in bin/battery.
Tracked files are read from the git index (LEG-38).
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen  # noqa: E402

AMBIENT_H = "kernel/duneos_kernel/include/duneos/ambient.h"
# Built from pieces so that this file does not match its own scan.
_QUOTED_PATH = '"' + "/tmp" + "/battery" + '"'
_OLD_MACRO = "DUNEOS_BATTERY_" + "TMPFS_PATH"

CONSUMERS = (
    "apps/system/battery_daemon/battery_daemon.c",
    "apps/system/battery_pub/battery_pub.c",
    "apps/system/bin/battery/battery.c",
    "sdk/ui/ui_statusbar.c",
    "apps/user/settings/settings.c",
)


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def _indexed(path):
    return _git("show", f":{path}")


def _tracked(*suffixes):
    return [p for p in _git("ls-files").split() if p.endswith(suffixes)]


def test_the_quoted_path_appears_only_in_ambient_h():
    hits = [p for p in _tracked(".c", ".h", ".py") if _QUOTED_PATH in _indexed(p)]
    assert hits == [AMBIENT_H]


def test_boardgen_no_longer_emits_the_old_macro(tmp_path):
    board = yaml.safe_load(_indexed("boards/lilygo-t-embed-cc1101/board.yaml"))
    out = tmp_path / "_board.h"
    out.write_text(boardgen.generate(board, "lilygo-t-embed-cc1101", ["battery"]))
    text = out.read_text()
    assert "DUNEOS_BATTERY_DRIVER" in text, "the battery block did not render"
    assert _OLD_MACRO not in text


def test_no_tracked_source_references_the_old_macro():
    code = [p for p in _tracked(".c", ".h", ".py", ".yaml", ".cmake", ".txt")
            if _OLD_MACRO in _indexed(p)]
    assert code == []


@pytest.mark.parametrize("path", CONSUMERS)
def test_each_consumer_uses_the_ambient_macro_and_the_shared_blob(path):
    text = _indexed(path)
    assert "AMBIENT_BATTERY_PATH" in text
    assert "battery_info_t" in text


def test_battery_info_t_is_typedefed_in_exactly_one_header():
    pattern = re.compile(r"\}\s*battery_info_t\s*;|typedef\s+[^;{]*\bbattery_info_t\s*;")
    defs = [p for p in _tracked(".h") if pattern.search(_indexed(p))]
    assert defs == ["kernel/duneos_kernel/include/duneos/battery_ioctl.h"]
