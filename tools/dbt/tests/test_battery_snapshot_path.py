"""The battery is the power_supply class, with one definition of its path.

The ambient battery snapshot and its path macro are retired: every reader and the gauge daemon go
through BATTERY_SYS_DIR and the battery_sys_* helpers of <duneos/battery_ioctl.h>.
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

BATTERY_H = "kernel/duneos_kernel/include/duneos/battery_ioctl.h"
# Built from pieces so that this file does not match its own scan.
_QUOTED_PATH = '"' + "/tmp" + "/battery" + '"'
_RETIRED_MACRO = "AMBIENT_BATTERY_" + "PATH"
_OLD_MACRO = "DUNEOS_BATTERY_" + "TMPFS_PATH"

CONSUMERS = (
    "apps/system/battery_daemon/battery_daemon.c",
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


def test_the_retired_snapshot_path_appears_nowhere():
    hits = [p for p in _tracked(".c", ".h", ".py")
            if _QUOTED_PATH in _indexed(p) or _RETIRED_MACRO in _indexed(p)]
    assert hits == []


def test_the_sysfs_path_is_defined_once():
    hits = [p for p in _tracked(".c", ".h")
            if '"/sys/class/power_supply/battery/"' in _indexed(p)]
    assert hits == [BATTERY_H]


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
def test_each_consumer_goes_through_the_battery_helpers(path):
    text = _indexed(path)
    assert "battery_sys_" in text
    assert "battery_info_t" in text


def test_battery_info_t_is_typedefed_in_exactly_one_header():
    pattern = re.compile(r"\}\s*battery_info_t\s*;|typedef\s+[^;{]*\bbattery_info_t\s*;")
    defs = [p for p in _tracked(".h") if pattern.search(_indexed(p))]
    assert defs == ["kernel/duneos_kernel/include/duneos/battery_ioctl.h"]
