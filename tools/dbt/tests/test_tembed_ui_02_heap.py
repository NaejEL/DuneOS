"""TEMBED-UI-02 — the launcher's heap pool per board, and that it fits its uses.

On a board with PSRAM the launcher keeps a decoded wallpaper and a pixel cache of
its icons, so its pool is `heap_size_psram` (a dbt-only field that builder embeds as
`heap_size`); the CardPuter keeps the 6,144 B pool and streams.

Reads tracked files from the git index (LEG-38).
"""

import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.builder import embedded_manifest  # noqa: E402

LAUNCHER_YAML = "apps/user/launcher/duneos.yaml"
LAUNCHER_MODEL_H = "apps/user/launcher_core/include/launcher_core.h"
THEMES_H = "sdk/ui/include/duneos/ui_themes.h"
THEMES_C = "sdk/ui/ui_themes.c"
UI_C = "sdk/ui/ui.c"
TEMBED = "boards/lilygo-t-embed-cc1101/board.yaml"
CARDPUTER = "boards/m5stack-cardputer/board.yaml"

BYTES_PER_PIXEL = 2
BASELINE_HEAP = 6144          # MEM-01: the scan's worst allocation path
SLACK_MIN = 16384    # headers, the cache table, the scan and the contexts beside the buffers
SLACK_MAX = 32768


def _tracked_text(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _board(path: str) -> dict:
    return yaml.safe_load(_tracked_text(path))["board"]


def _define(text: str, name: str) -> int:
    m = re.search(rf"#define\s+{name}\s+(\d+)", text)
    assert m, f"{name} not found"
    return int(m.group(1))


def _launcher() -> dict:
    return yaml.safe_load(_tracked_text(LAUNCHER_YAML))


def _category_count() -> int:
    """APPMETA_CAT_COUNT: the members of the enum before it (the last one counts itself)."""
    text = _tracked_text("sdk/app/include/duneos/appmeta.h")
    body = re.search(r"typedef enum \{([^}]*APPMETA_CAT_COUNT[^}]*)\} appmeta_category_t", text)
    assert body, "appmeta_category_t not found"
    names = re.findall(r"APPMETA_CAT_\w+", re.sub(r"/\*.*?\*/", "", body.group(1), flags=re.S))
    assert names[-1] == "APPMETA_CAT_COUNT"
    return len(names) - 1


def _icon_sizes(area_h: int) -> list[int]:
    """sdk/ui/ui_themes.c ui_icon_sizes(), asserted against its source below."""
    size_max = _define(_tracked_text(THEMES_H), "UI_ICON_SIZE_MAX")
    big = max(40, min(size_max, area_h * 52 // 100))
    big = (big + 4) & ~7
    return [big, (big * 5 // 8 + 2) & ~3, (big // 2 + 2) & ~3]


def _icon_cache_bytes(board: dict) -> int:
    themes_h = _tracked_text(THEMES_H)
    assert _define(themes_h, "UI_ICON_SIZES") == 3
    assert "big * 5 / 8 + 2) & ~3" in _tracked_text(THEMES_C)
    pad_match = re.search(r"\.pad\s*=\s*(\d+)", _tracked_text(UI_C))
    assert pad_match, "the default theme's pad is not in ui.c"
    pad = int(pad_match.group(1))
    bar_h = 8 + 2 * pad
    sizes = _icon_sizes(board["display"]["height"] - 2 * bar_h)
    items = (_define(_tracked_text(LAUNCHER_MODEL_H), "LM_MAX_APPS")
             + _category_count())
    # each slot keeps its pixels and its 4-bit alpha plane (UI-ALPHA-01):
    # (size + 1) / 2 bytes a row, as GFX_ALPHA_STRIDE
    return items * sum(s * s * BYTES_PER_PIXEL + s * ((s + 1) // 2) for s in sizes)


def test_a_psram_board_embeds_the_psram_heap_and_the_cardputer_keeps_6144():
    manifest = _launcher()
    tembed, cardputer = {"board": _board(TEMBED)}, {"board": _board(CARDPUTER)}
    assert tembed["board"]["psram_size_mb"] > 0
    assert cardputer["board"]["psram_size_mb"] == 0

    on_tembed = embedded_manifest(manifest, "xtensa", tembed)
    on_cardputer = embedded_manifest(manifest, "xtensa", cardputer)
    assert on_tembed["heap_size"] == manifest["heap_size_psram"]
    assert on_cardputer["heap_size"] == BASELINE_HEAP
    assert "heap_size_psram" not in on_tembed
    assert "heap_size_psram" not in on_cardputer
    assert "heap_size_psram" not in embedded_manifest(manifest, "xtensa")


def test_an_app_without_the_field_keeps_its_heap_on_every_board():
    plain = {"name": "x", "heap_size": 4096}
    for psram in (0, 8):
        assert embedded_manifest(plain, "xtensa",
                                 {"board": {"psram_size_mb": psram}})["heap_size"] == 4096


def test_the_tembed_heap_is_the_sum_of_its_uses_within_four_kib():
    board = _board(TEMBED)
    wallpaper = board["display"]["width"] * board["display"]["height"] * BYTES_PER_PIXEL
    icons = _icon_cache_bytes(board)
    back_buffer = wallpaper          # the frame is composed in a screen-sized buffer
    needed = wallpaper + back_buffer + icons + BASELINE_HEAP
    heap = _launcher()["heap_size_psram"]
    # Board run: 3,840 B spare was not enough, the wallpaper buffer found no block and the
    # launcher streamed it again, which is the lag this pool exists to remove.
    assert needed + SLACK_MIN <= heap < needed + SLACK_MAX, (
        f"heap_size_psram {heap} B must hold wallpaper {wallpaper} + back-buffer "
        f"{back_buffer} + icons {icons} + baseline {BASELINE_HEAP} = {needed} B, "
        f"with {SLACK_MIN} to {SLACK_MAX} B spare")


def test_the_psram_pool_lands_in_psram():
    from dbt import rambudget
    assert _launcher()["heap_size_psram"] > rambudget.pool_external_min()
    assert _launcher()["heap_size"] <= rambudget.pool_external_min()


def test_a_wrong_heap_size_psram_is_refused():
    import pytest
    from dbt.manifest import validate_manifest
    base = {"name": "x", "version": "1", "required_abi_version": 1}
    validate_manifest({**base, "heap_size_psram": 4096})
    for bad in (0, -1, "big", True):
        with pytest.raises(SystemExit):
            validate_manifest({**base, "heap_size_psram": bad})


def test_the_launcher_asks_for_the_wallpaper_buffer_first_and_says_when_it_streams():
    """A fixed block the frame cannot do without goes before the LRU icon cache, which
    shrinks to what is left; a wallpaper that falls back to streaming is a warning."""
    body = _tracked_text("apps/user/launcher/launcher.c")
    start = body.index("void caches_init(")
    fn = body[start:body.index("static uint32_t files_opened", start)]
    assert fn.index("ui_wallpaper_cache(") < fn.index("ui_icon_cache_new("), \
        "the icon cache is allocated before the wallpaper buffer"
    assert "slots /= 2" in fn, "the icon cache no longer shrinks to what the pool holds"
    assert re.search(r"DLOGW_SD\(\"wallpaper not cached", fn), \
        "a wallpaper that streams on a board with caches must log a warning"
