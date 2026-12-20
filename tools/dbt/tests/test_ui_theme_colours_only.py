"""The gauge widgets and the bala app paint in the theme's colours, never their own.

A raw colour in a widget ignores the theme the user picked: a white bar on a
light theme, a blue one on a dark one. Reads the sources from the git index
(LEG-38) and, with comments and string literals removed, forbids:

- the colour macros `GFX_RGB(`, `GFX_WHITE`, `GFX_BLACK`;
- any `0x` literal on a line that draws or names a colour (a line mentioning
  `ui_`, `gfx_`, `colour`, `color`, `rgb565`). Masks and addresses are fine on
  the other lines.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

GAUGE_FILES = ("sdk/ui/ui_gauge.c", "sdk/ui/include/duneos/ui_gauge.h")
APP_GLOB = re.compile(r"^apps/user/bala/[^/]+\.[ch]$")

_TOKENS = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|/\*.*?\*/|//[^\n]*', re.S)
_MACROS = re.compile(r"\bGFX_(?:RGB\s*\(|WHITE\b|BLACK\b)")
_HEX = re.compile(r"\b0[xX][0-9A-Fa-f]+\b")
_DRAWS = re.compile(r"ui_|gfx_|colou?r|rgb565", re.I)


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode(errors="replace")


def tracked_sources():
    files = [f for f in GAUGE_FILES if _git("ls-files", "--", f).strip()]
    files += [f for f in _git("ls-files", "--", "apps/user/bala").splitlines()
              if APP_GLOB.match(f)]
    return files


def blob(path):
    sha = _git("ls-files", "-s", "--", path).split()[1]
    return _git("cat-file", "blob", sha)


def strip(text):
    return _TOKENS.sub(lambda m: "\n" * m.group(0).count("\n"), text)


def violations(text):
    found = []
    for n, line in enumerate(strip(text).splitlines(), 1):
        if _MACROS.search(line):
            found.append((n, "colour macro", line.strip()))
        elif _HEX.search(line) and _DRAWS.search(line):
            found.append((n, "hex literal beside a draw call", line.strip()))
    return found


def test_the_gauge_sources_are_tracked():
    assert set(GAUGE_FILES) <= set(tracked_sources())


def test_widgets_and_app_use_theme_colours_only():
    bad = []
    for path in tracked_sources():
        for n, why, line in violations(blob(path)):
            bad.append(f"{path}:{n}: {why}: {line}")
    assert not bad, "\n".join(bad)


@pytest.mark.parametrize("snippet", [
    "gfx_rect(g, 0, 0, 4, 4, GFX_RGB(1, 2, 3));",
    "ui_label(ui, 0, 0, 9, s, UI_ALIGN_LEFT, GFX_WHITE, bg);",
    "uint16_t c = GFX_BLACK;",
    "gfx_pixel(g, x, y, 0xF800);",
    "uint16_t colour = 0x07E0;",
])
def test_the_detector_flags_a_raw_colour(snippet):
    assert violations(snippet)


@pytest.mark.parametrize("snippet", [
    "gfx_rect(g, 0, 0, 4, 4, t->accent);",
    "reg &= 0xF0;",
    '/* GFX_RGB( in a comment */ x = 1;',
    'klog("0x%02x ui_", v);',
])
def test_the_detector_passes_theme_colours_and_masks(snippet):
    assert not violations(snippet)
