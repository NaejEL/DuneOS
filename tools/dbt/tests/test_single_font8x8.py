"""LEG-20, SDK-SLIM-02 — one font8x8 table, stored once, in a `.c` file of the SDK.

apps/user/g_shell/font8x8.h was a byte-identical copy nobody included. The SDK
header then defined the table `static`, so each translation unit of an app that
included it carried its own 768 B copy (the T-Embed launcher links both gfx.c and
gfx_alpha.c). The one definition now has external linkage in gfx.c.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
FONT_SOURCE = "sdk/display/gfx.c"
DISPLAY_DIR = "sdk/display/"
DEFINITION = re.compile(r"\bfont8x8_basic\s*\[\s*\w+\s*\]\s*\[\s*\w+\s*\]\s*=")
STATIC_DEFINITION = re.compile(r"\bstatic\b[^;{]*\bfont8x8_basic\s*\[\s*\w+\s*\]\s*\[\s*\w+\s*\]\s*=")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def _defining(pattern, suffix):
    files = _git("ls-files", f"*{suffix}").split()
    return [p for p in files if pattern.search(_git("show", f":{p}"))]


def test_exactly_one_tracked_c_file_under_sdk_display_defines_font8x8_basic():
    assert _defining(DEFINITION, ".c") == [FONT_SOURCE]
    assert FONT_SOURCE.startswith(DISPLAY_DIR)


def test_no_tracked_header_defines_font8x8_basic():
    assert _defining(DEFINITION, ".h") == []


def test_no_definition_of_font8x8_basic_is_static():
    assert _defining(STATIC_DEFINITION, ".c") == []
    assert _defining(STATIC_DEFINITION, ".h") == []


def test_the_g_shell_copy_is_gone():
    assert "apps/user/g_shell/font8x8.h" not in _git("ls-files").split()
