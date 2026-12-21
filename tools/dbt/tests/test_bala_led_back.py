"""LED-02 — the M5Bala's backward colour is a table, and the table is the OKLCh half turn.

The app carries one row per system theme accent (apps/user/bala/bala_led.c) rather than OKLab
code; this recomputes every row from the theme table. Tracked content is read from the git index.
"""

import math
import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.tests import bala_led_back  # noqa: E402

ROW = re.compile(r"\{\s*0x([0-9a-f]{6}),\s*\{\s*(\d+),\s*(\d+),\s*(\d+)\s*\}\s*\}")


def _blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"], capture_output=True,
                          check=True).stdout.decode()


def _app_rows():
    text = _blob("apps/user/bala/bala_led.c")
    start = text.index("k_back[]")
    block = text[start:text.index("};", start)]
    return [(int(a, 16), int(r), int(g), int(b)) for a, r, g, b in ROW.findall(block)]


def _hue(rgb24):
    lab = bala_led_back.oklab_of(rgb24)
    return math.degrees(math.atan2(lab[2], lab[1])) % 360.0


def _lin_to_oklab_hue(rgb16):
    cone = [sum(m * (c / 65535.0) for m, c in zip(row, rgb16)) for row in bala_led_back._M1]
    lab = bala_led_back._mul(bala_led_back._M2, [bala_led_back._cbrt(c) for c in cone])
    return math.degrees(math.atan2(lab[2], lab[1])) % 360.0


def test_the_app_table_is_the_recomputed_oklch_half_turn_of_every_theme_accent():
    assert _app_rows() == bala_led_back.table_rows()


def test_the_table_has_one_row_per_distinct_accent_and_ends_with_the_fallback():
    rows = _app_rows()
    keys = [r[0] for r in rows]
    assert len(keys) == len(set(keys))
    assert keys[-1] == bala_led_back.FALLBACK_ACCENT
    assert re.search(r"BALA_LED_FALLBACK_ACCENT\s*=\s*0x3b82f6", _blob("apps/user/bala/bala_led_board.h"))
    assert set(keys[:-1]) <= set(bala_led_back.accents())


def test_every_row_sits_180_degrees_round_the_hue_circle_from_its_accent():
    for accent, r, g, b in _app_rows():
        d = abs(_hue(accent) - _lin_to_oklab_hue((r, g, b)))
        d = min(d, 360.0 - d)
        assert abs(d - 180.0) <= 2.0, hex(accent)
