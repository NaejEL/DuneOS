"""SETTINGS-08 / TEMBED-UI-02 — the launcher's wallpaper is streamed unless the heap
holds a screen of it.

A 240x135 panel is 64,800 B and the CardPuter launcher's heap pool is 6,144 B, so
that board streams the wallpaper one row at a time through a stack buffer. On a
PSRAM board the launcher's pool (`heap_size_psram`) holds a screen of decoded pixels
and the draw copies rows from RAM (ADR 054 addendum, TEMBED-UI-02). What stays true
on both: the launcher keeps its streaming display mode, never reaches for a
whole-image load or a canvas, and `ui_wallpaper.c` keeps the streamed path the
CardPuter runs on.

The sources are read from the git index, never the working tree (the repo's
test-hygiene rules); the proof that the check can fail builds its own launcher
under tmp_path.
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

LAUNCHER = "apps/user/launcher/launcher.c"
LAUNCHER_YAML = "apps/user/launcher/duneos.yaml"
WALLPAPER = "sdk/ui/ui_wallpaper.c"
CARDPUTER = "boards/m5stack-cardputer/board.yaml"
BYTES_PER_PIXEL = 2

_BUFFERED = re.compile(r"\b(?:duneos_image_load_dr|gfx_canvas_new)\s*\(|\bgfx_open\s*\(")
_OPEN_MODE = re.compile(r"\bgfx_open_mode\s*\(\s*([A-Za-z_0-9]*)")
_STREAMED_ROWS = re.compile(r"\blseek\s*\(.*\bgfx_blit\s*\(", re.S)


def _tracked_text(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _buffering_calls(text: str) -> list[str]:
    return _BUFFERED.findall(text)


def _display_modes(text: str) -> list[str]:
    return _OPEN_MODE.findall(text)


def _keeps_a_streamed_path(text: str) -> bool:
    return bool(_STREAMED_ROWS.search(text))


def test_the_launcher_opens_the_display_in_stream_mode_only():
    text = _tracked_text(LAUNCHER)
    assert _display_modes(text) == ["GFX_MODE_STREAM"]


def test_neither_the_launcher_nor_the_wallpaper_loads_an_image_or_a_canvas():
    for path in (LAUNCHER, WALLPAPER):
        assert _buffering_calls(_tracked_text(path)) == [], path


def test_the_wallpaper_source_keeps_the_streamed_path():
    assert _keeps_a_streamed_path(_tracked_text(WALLPAPER))


def test_the_cardputer_pool_is_smaller_than_its_wallpaper_buffer_so_it_streams():
    board = yaml.safe_load(_tracked_text(CARDPUTER))["board"]
    buffer = board["display"]["width"] * board["display"]["height"] * BYTES_PER_PIXEL
    pool = yaml.safe_load(_tracked_text(LAUNCHER_YAML))["heap_size"]
    assert pool < buffer, (
        f"the CardPuter launcher pool ({pool} B) now holds a wallpaper buffer "
        f"({buffer} B): the board would no longer stream")


def test_a_launcher_that_loads_or_buffers_is_caught(tmp_path):
    bad = tmp_path / "launcher.c"
    bad.write_text(
        "void app_main(void) {\n"
        "    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BUFFERED);\n"
        "    duneos_image_t img;\n"
        "    duneos_image_load_dr(\"/sd/share/wallpapers/a.dr\", &img);\n"
        "    gfx_open();\n"
        "}\n")
    text = bad.read_text()
    assert _display_modes(text) == ["GFX_MODE_BUFFERED"]
    assert sorted(_buffering_calls(text)) == ["duneos_image_load_dr(", "gfx_open("]


def test_a_wallpaper_without_a_streamed_path_is_caught(tmp_path):
    bad = tmp_path / "ui_wallpaper.c"
    bad.write_text("int ui_wallpaper_draw(void) { return restore_from_ram(); }\n")
    assert not _keeps_a_streamed_path(bad.read_text())
