"""PORT-P4-03 — no stack buffer is sized by the widest screen, and no width limit
below the fb0 width silently drops a draw.

Row buffers on the drawing path are `GFX_ROW_PIECE_PX` pixels (a fixed piece, not a
screen) and a wider row is drawn in pieces. The scanner reads every C file under sdk/
and apps/ that draws (includes <duneos/gfx.h> or <duneos/ui*.h>), except
sdk/display/libst7789.c, whose 320 is the ST7789's own limit.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
EXCLUDED = {"sdk/display/libst7789.c"}
DRAWS = re.compile(r'#\s*include\s*[<"]duneos/(gfx|ui\w*)\.h[>"]')

# An automatic array sized by a name that stands for a screen's width, or by the
# literal width of a shipped panel.
SCREEN_NAME = (r"GFX_MAX_ROW_PX|\w*SCREEN_W\w*|\w*PANEL_W\w*|DUNEOS_DISPLAY_WIDTH|"
               r"\w*MAX_WIDTH\w*|\w*ROW_PX_MAX\w*|\w*MAX_ROW_W\w*")
ARRAY_BY_NAME = re.compile(rf"\b(?:uint16_t|uint8_t|uint32_t|int|char|unsigned)\s+\w+\s*"
                           rf"\[\s*(?:{SCREEN_NAME})\b[^\]]*\]")
ARRAY_BY_PANEL_LITERAL = re.compile(
    r"^\s+(?:static\s+)?(?:uint16_t|uint32_t)\s+(?:row|line|rowbuf|scan|pix|px)\w*\s*"
    r"\[\s*(?:240|320|480|640|800)\s*\]", re.M)

# A width compared with a literal in the screen range and the draw abandoned.
LIMIT = re.compile(r"\bif\s*\(\s*\(?\s*(?:w|width|sw|bw|rw|cw)\s*>=?\s*"
                   r"(?:2[4-9]\d|[3-7]\d\d|800)\s*\)?\s*\)\s*(?:return|continue|break)\b")


def scan(text):
    hits = []
    for rx in (ARRAY_BY_NAME, ARRAY_BY_PANEL_LITERAL, LIMIT):
        hits += [m.group(0).strip() for m in rx.finditer(text)]
    return hits


def tracked_c_files():
    out = subprocess.run(["git", "ls-files", "-z", "--", "sdk", "apps"], cwd=REPO_ROOT,
                         capture_output=True, text=True, check=True).stdout
    return [p for p in out.split("\0") if p.endswith(".c") and p not in EXCLUDED]


def test_the_scanner_flags_what_it_is_for():
    assert scan("    uint16_t row[GFX_MAX_ROW_PX];")
    assert scan("uint16_t line[DUNEOS_DISPLAY_WIDTH];")
    assert scan("  uint16_t rowbuf[320];")
    assert scan("if (w > 320) return;")
    assert scan("if (width >= 480) continue;")
    assert not scan("uint16_t row[GFX_ROW_PIECE_PX];")
    assert not scan("char path[320];")
    assert not scan("if (w > 0) return;")
    assert not scan("if (w > 8000) return;")


def test_no_drawing_source_sizes_a_stack_buffer_by_a_screen_or_drops_a_wide_row():
    found = {}
    for rel in tracked_c_files():
        text = (REPO_ROOT / rel).read_text(encoding="utf-8", errors="replace")
        if not DRAWS.search(text) and not rel.startswith(("sdk/display/", "sdk/ui/")):
            continue
        hits = scan(text)
        if hits:
            found[rel] = hits
    assert found == {}


def test_libgfx_declares_one_row_piece_and_no_widest_screen():
    header = (REPO_ROOT / "sdk" / "display" / "include" / "duneos" / "gfx.h"
              ).read_text(encoding="utf-8")
    assert re.search(r"#define\s+GFX_ROW_PIECE_PX\s+320\b", header)
    assert "GFX_MAX_ROW_PX" not in header
    assert "widest row any board supports" not in header
