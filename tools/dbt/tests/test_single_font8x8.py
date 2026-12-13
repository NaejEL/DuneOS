"""LEG-20 — one font8x8 table, in the SDK.

apps/user/g_shell/font8x8.h was a byte-identical copy nobody included; g_shell
draws through $SDK/display/gfx.c, which includes the SDK header.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SDK_HEADER = "sdk/display/include/duneos/font8x8.h"
DEFINITION = re.compile(r"\bfont8x8_basic\s*\[\s*\d+\s*\]\s*\[\s*\d+\s*\]\s*=")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def test_exactly_one_tracked_file_defines_font8x8_basic():
    sources = _git("ls-files", "*.h", "*.c").split()
    defs = [p for p in sources if DEFINITION.search(_git("show", f":{p}"))]
    assert defs == [SDK_HEADER]


def test_the_g_shell_copy_is_gone():
    assert "apps/user/g_shell/font8x8.h" not in _git("ls-files").split()
