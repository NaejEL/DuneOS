"""DUP-07 — one shell-glob matcher, in sdk/re/glob.c.

sh_globmatch (shell_cmds.c) and globmatch (find.c) were identical copies.
Tracked files are read from the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

SDK_UNIT = "$SDK/re/glob.c"
MANIFESTS = (
    "apps/system/bin/find/duneos.yaml",
    "apps/system/usb_shell/duneos.yaml",
    "apps/system/uart_shell/duneos.yaml",
    "apps/system/jtag_shell/duneos.yaml",
    "apps/system/telnet_shell/duneos.yaml",
    "apps/user/g_shell/duneos.yaml",
)
DEFINITION = re.compile(r"^[A-Za-z_][\w \t\*]*\b\w*globmatch\s*\([^;{]*\)\s*\{",
                        re.MULTILINE)


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def _indexed(path):
    return _git("show", f":{path}")


def test_no_app_source_defines_a_glob_matcher():
    sources = [p for p in _git("ls-files", "apps").split() if p.endswith(".c")]
    assert sources, "no tracked app source"
    assert [p for p in sources if DEFINITION.search(_indexed(p))] == []


def test_exactly_one_tracked_c_file_defines_the_matcher():
    sources = [p for p in _git("ls-files").split() if p.endswith(".c")]
    assert [p for p in sources if DEFINITION.search(_indexed(p))] == ["sdk/re/glob.c"]


@pytest.mark.parametrize("manifest", MANIFESTS)
def test_the_manifest_links_the_sdk_glob_unit(manifest):
    data = yaml.safe_load(_indexed(manifest))
    assert SDK_UNIT in data.get("sources", [])
