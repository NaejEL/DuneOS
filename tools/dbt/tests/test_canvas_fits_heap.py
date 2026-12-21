"""An app whose canvas depends on the panel must have a heap that holds it on
every board that ships it, and a fixed status-bar string must fit the narrowest
panel.

Tetris drew a 14400 B well on the CardPuter (240x135) and its 20480 B pool was
sized to that; on the T-Embed (320x170) the well is 25600 B, gfx_canvas_new
failed and the app exited with code 11. Reads tracked files from the git index
only (LEG-38).
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARDS = ("m5stack-cardputer", "lilygo-t-embed-cc1101")
CONTEXT_SLACK = 1024
GLYPH_W = 8
BAR_PAD = 3


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _board(name: str) -> tuple[int, int, int]:
    cfg = yaml.safe_load(_show(f"boards/{name}/board.yaml"))
    disp = cfg["board"]["display"]
    return int(disp["width"]), int(disp["height"]), int(cfg["board"].get("psram_size_mb", 0) or 0)


def _heap(app: str, psram_mb: int) -> int:
    m = yaml.safe_load(_show(f"apps/user/{app}/duneos.yaml"))
    if psram_mb > 0 and "heap_size_psram" in m:
        return int(m["heap_size_psram"])
    return int(m["heap_size"])


def _define(src: str, name: str) -> int:
    return int(re.search(rf"#define\s+{name}\s+(\d+)", src).group(1))


def tetris_canvas_bytes(src: str, w: int, h: int) -> int:
    cols, rows, bar = (_define(src, n) for n in ("COLS", "ROWS", "BAR"))
    cell = (h - bar) // rows
    if cell * cols > w:
        cell = w // cols
    return cols * cell * rows * cell * 2


def radar_canvas_bytes(src: str, w: int, h: int) -> int:
    table = re.search(r"k_sin1024\[91\]\s*=\s*\{([^}]*)\}", src).group(1)
    sin = [int(v) for v in re.findall(r"-?\d+", table)]
    deg = _define(src, "WEDGE_HALF_DEG")
    pw = max(w * 3 // 8, 80)
    scope_w = w - pw
    half = (scope_w // 2 - 2) * 1024 // sin[deg]
    radius = min(h - 20, half)
    cw = 2 * (radius * sin[deg] // 1024 + 2)
    return cw * (radius + 8) * 2


def test_tetris_heap_holds_its_well_on_every_board():
    src = _show("apps/user/tetris/tetris.c")
    for board in BOARDS:
        w, h, psram = _board(board)
        need = tetris_canvas_bytes(src, w, h) + CONTEXT_SLACK
        assert _heap("tetris", psram) >= need, f"tetris on {board} needs {need} B"


def test_radar_heap_holds_its_wedge_on_every_board():
    src = _show("apps/user/radar/radar.c")
    for board in BOARDS:
        w, h, psram = _board(board)
        band = _define(_show("sdk/display/include/duneos/gfx.h"), "GFX_BAND_BYTES")
        canvas = radar_canvas_bytes(src, w, h) if psram > 0 else 0
        need = canvas + (band if psram == 0 else 0) + CONTEXT_SLACK
        assert _heap("radar", psram) >= need, f"radar on {board} needs {need} B"


def _largest_internal_block(board: str) -> int:
    budget = yaml.safe_load(_show(f"boards/{board}/ram_budget.yaml"))
    return int(budget["network"]["modes"]["sta"]["internal_largest_after"]["value"])


def test_radar_pool_fits_the_largest_block_of_a_board_without_psram():
    """Board run 2026-12-17: radar's 57344 B pool was refused on the CardPuter, whose
    largest internal block is 31744 B with WiFi up (ram_budget.yaml)."""
    for board in BOARDS:
        _, _, psram = _board(board)
        if psram > 0:
            continue
        pool = _heap("radar", psram)
        largest = _largest_internal_block(board)
        assert pool <= largest, f"radar pool {pool} B > largest block {largest} B on {board}"


def test_radar_draws_the_wedge_into_the_band_where_there_is_no_canvas_ram():
    src = _show("apps/user/radar/radar.c")
    assert re.search(r"gfx_effective_mode\(s_gfx\)\s*!=\s*GFX_MODE_BANDED", src)
    assert re.search(r"else\s+render_scope\(g,", src)


def test_the_model_reproduces_the_board_finding():
    src = _show("apps/user/tetris/tetris.c")
    assert tetris_canvas_bytes(src, 240, 135) == 14400
    assert tetris_canvas_bytes(src, 320, 170) == 25600


def test_literal_status_bars_fit_the_narrowest_panel():
    width = min(_board(b)[0] for b in BOARDS)
    cols = (width - 2 * BAR_PAD) // GLYPH_W
    files = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "--", "apps/*.c"],
                           capture_output=True, text=True, check=True).stdout.split()
    long = []
    for path in files:
        for lit in re.findall(r'ui_statusbar\(\s*\w+(?:->\w+)?\s*,\s*"([^"%]*)"\s*\)',
                              _show(path)):
            if len(lit) > cols:
                long.append(f"{path}: {lit!r}")
    assert not long, f"status bar text over {cols} columns: {long}"
