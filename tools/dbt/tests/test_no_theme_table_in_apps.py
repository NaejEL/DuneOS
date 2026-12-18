"""SDK-SLIM-02 — no app carries the theme table.

The palettes live in /share/themes.bin, written by `dbt system build` from
sdk/ui/include/duneos/ui_themes_table.h, and an app reads one record. Only the
tools that turn the table into bytes (tools/dbt, tools/iconproto) and the host
tests, which build their own theme file from it, may include the table.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
INCLUDE = re.compile(r'#\s*include\s*[<"][^>"]*ui_themes_table\.h[>"]')
APP_SIDE = ("sdk/", "apps/")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def test_no_tracked_file_under_sdk_or_apps_includes_the_theme_table():
    offenders = [p for p in _git("ls-files").split()
                 if p.startswith(APP_SIDE) and p.endswith((".c", ".h"))
                 and INCLUDE.search(_git("show", f":{p}"))]
    assert offenders == []


def test_the_tools_that_may_include_it_still_do():
    assert INCLUDE.search(_git("show", ":tools/iconproto/harness.c"))
