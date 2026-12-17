"""TEMBED-UI-01 — an app that opens libgfx must present what it draws.

On a /dev/fb0 board (T-Embed) a STREAM or BUFFERED context draws into the kernel
framebuffer and the panel only changes at a flush; `tone`, `nfc_read`, `ir_read`,
`ir_remote`, `tvbgone` and `subghz_scan` drew for weeks and the launcher image
stayed on screen. CardPuter has no fb0, so nothing there could show it.

Reads tracked sources from the git index only (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

OPENS = re.compile(r"\bgfx_open(?:_mode)?\s*\(")
PRESENTS = re.compile(
    r"\b(?:gfx_flush|ui_flush|gfx_frame|gfx_frame_region|gfx_region)\s*\(")
BLOCK_COMMENTS = re.compile(r"/\*.*?\*/", re.S)
LINE_COMMENTS = re.compile(r"//[^\n]*")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _code(text: str) -> str:
    return LINE_COMMENTS.sub("", BLOCK_COMMENTS.sub("", text))


def never_presents(sources: list[str]) -> bool:
    joined = "\n".join(_code(s) for s in sources)
    return bool(OPENS.search(joined)) and not PRESENTS.search(joined)


def _app_sources() -> dict[str, list[str]]:
    apps: dict[str, list[str]] = {}
    for path in _git("ls-files", "--", "apps/*.c").splitlines():
        app = path.split("/")[2]
        apps.setdefault(app, []).append(_git("show", f":{path}"))
    return apps


def test_every_app_that_opens_gfx_presents_its_frames():
    bad = sorted(a for a, srcs in _app_sources().items() if never_presents(srcs))
    assert not bad, (
        f"{bad} open libgfx and never call gfx_flush/ui_flush/gfx_frame: on a "
        "/dev/fb0 board nothing they draw reaches the panel")


def test_the_check_flags_an_app_that_forgets():
    forgetful = ["void app_main(void){ gfx_ctx_t *g = gfx_open_mode(1); }"]
    assert never_presents(forgetful)
    assert not never_presents(forgetful + ["void f(void){ gfx_flush(g); }"])
    assert not never_presents(["/* gfx_flush(g) */ gfx_open();"]) is False


def test_the_scan_reaches_apps():
    assert "tone" in _app_sources()
