"""An app that draws must present what it drew.

On a board with a kernel framebuffer (/dev/fb0, the T-Embed) a STREAM draw is a
write into the kernel's buffer: the panel changes only on FB_FLUSH, which
gfx_flush(), gfx_region(), ui_flush() and gfx_frame() issue. tetris drew every
frame and never flushed, so the T-Embed showed its first frame and then only the
pause overlay (which ui_flush()es) — on a panel driven directly (the CardPuter)
the same app looked right.

Read from the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

OPENS = re.compile(r"\b(game_open|game_open_mode|gfx_open|gfx_open_moded|gfx_open_mode|gfx_open_stream)\s*\(")
PRESENTS = re.compile(r"\b(gfx_flush|gfx_region|ui_flush|gfx_frame)\s*\(")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _app_sources() -> dict[str, str]:
    apps: dict[str, str] = {}
    for path in _git("ls-files", "--", "apps").splitlines():
        if not path.endswith(".c"):
            continue
        app = "/".join(path.split("/")[:3])
        apps[app] = apps.get(app, "") + _git("show", f":{path}")
    return apps


def _drawing_apps() -> dict[str, str]:
    return {a: src for a, src in _app_sources().items() if OPENS.search(src)}


def test_the_scan_finds_drawing_apps():
    apps = _drawing_apps()
    assert "apps/user/tetris" in apps
    assert "apps/user/snake" in apps
    assert len(apps) >= 15


def test_every_drawing_app_presents():
    silent = sorted(a for a, src in _drawing_apps().items() if not PRESENTS.search(src))
    assert silent == [], f"apps that draw but never flush or present a region: {silent}"
