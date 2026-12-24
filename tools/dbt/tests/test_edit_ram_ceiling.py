"""EDIT-01 — `edit` keeps a fixed, bounded footprint on every board.

The text lives in one gap buffer allocated once, so the whole cost of the app is
a number the manifest and one header agree on. A no-PSRAM board holds the app's
data pool, heap pool and stack in the same 64 KiB arena as everything else, and
a screen-sized buffer (64800 B on the CardPuter) would not fit at all.

Reads tracked content from the git index only (LEG-38).
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
EDIT = "apps/system/bin/edit"

HEAP_CEILING = 20480
POOL_SLACK = 4096

_BLOCK = re.compile(r"/\*.*?\*/", re.S)
_LINE = re.compile(r"//[^\n]*")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked(path: str) -> str:
    return _git("show", f":{path}")


def _manifest() -> dict:
    return yaml.safe_load(_tracked(f"{EDIT}/duneos.yaml"))


def _constant(name: str) -> int:
    m = re.search(rf"^#define\s+{name}\s+(\d+)", _tracked(f"{EDIT}/edit_buf.h"), re.M)
    assert m, f"{name} is not defined in edit_buf.h"
    return int(m.group(1))


def _edit_sources() -> dict[str, str]:
    names = [p for p in _git("ls-files", "--", EDIT).splitlines() if p.endswith((".c", ".h"))]
    return {p: _LINE.sub("", _BLOCK.sub("", _tracked(p))) for p in names}


def test_the_pool_is_the_buffer_plus_slack():
    heap = int(_manifest()["heap_size"])
    assert heap >= _constant("EDIT_BUF_CAP") + POOL_SLACK


def test_the_pool_stays_under_the_ceiling():
    assert int(_manifest()["heap_size"]) <= HEAP_CEILING


def test_no_board_gets_a_bigger_pool():
    assert "heap_size_psram" not in _manifest()


def test_there_is_no_screen_sized_buffer():
    assert _edit_sources()
    for path, text in _edit_sources().items():
        assert not re.search(r"\bgfx_open\s*\(", text), path
        assert "GFX_MODE_BUFFERED" not in text, path
        assert "gfx_canvas_new" not in text, path


def test_the_buffer_leaves_room_to_type_past_the_largest_file():
    assert _constant("EDIT_BUF_CAP") - _constant("EDIT_FILE_MAX") >= 4096


def test_the_manifest_names_the_app_and_its_authority():
    m = _manifest()
    assert m["name"] == "edit"
    assert m["permissions"] == 869
    assert m["launchable"] is False
    assert "display" in m["capabilities"]
    assert "requires" not in m


def test_every_source_is_an_sdk_file_or_inside_the_app():
    for src in _manifest()["sources"]:
        assert src.startswith("$SDK/") or src.startswith(f"{EDIT}/"), src


def test_the_ceiling_check_would_catch_a_buffered_open():
    assert re.search(r"\bgfx_open\s*\(", "g = gfx_open();")
    assert not re.search(r"\bgfx_open\s*\(", "g = gfx_open_mode(GFX_MODE_STREAM);")
