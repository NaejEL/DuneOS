"""SETTINGS-08 — the launcher never buffers a wallpaper.

A 240x135 panel is 64,800 B and the launcher's heap pool is 8,192 B, so the
wallpaper has to stream: one row at a time through a stack buffer. The launcher
must keep its streaming display mode and neither it nor the wallpaper source may
reach for a whole-image load or a canvas.

The sources are read from the git index, never the working tree (the repo's
test-hygiene rules); the proof that the check can fail builds its own launcher
under tmp_path.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

LAUNCHER = "apps/user/launcher/launcher.c"
WALLPAPER = "sdk/ui/ui_wallpaper.c"

_BUFFERED = re.compile(r"\b(?:duneos_image_load_dr|gfx_canvas_new)\s*\(|\bgfx_open\s*\(")
_OPEN_MODE = re.compile(r"\bgfx_open_mode\s*\(\s*([A-Za-z_0-9]*)")


def _tracked_text(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _buffering_calls(text: str) -> list[str]:
    return _BUFFERED.findall(text)


def _display_modes(text: str) -> list[str]:
    return _OPEN_MODE.findall(text)


def test_the_launcher_opens_the_display_in_stream_mode_only():
    text = _tracked_text(LAUNCHER)
    assert _display_modes(text) == ["GFX_MODE_STREAM"]


def test_neither_the_launcher_nor_the_wallpaper_buffers_an_image():
    for path in (LAUNCHER, WALLPAPER):
        assert _buffering_calls(_tracked_text(path)) == [], path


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
