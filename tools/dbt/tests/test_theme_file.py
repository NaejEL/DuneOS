"""SDK-SLIM-02 — /share/themes.bin: its bytes, and which images carry it.

Built under tmp_path from the tracked table and header; nothing generated is read
(LEG-38). Entry is through the dbt modules with tools/ on sys.path.
"""

import re
import struct
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import flashimg, icons  # noqa: E402
from dbt import board_record  # noqa: E402
from dbt.tests.icon_tree import link_icon_sources, write_board  # noqa: E402

HEADER = struct.Struct("<BBBxHxx")
RECORD = struct.Struct("<32s7IIB3xI8I")
THEMES_HEADER = REPO_ROOT / "sdk" / "ui" / "include" / "duneos" / "ui_themes.h"
STAGED_PATH = Path("share") / "themes.bin"
TABLE_THEME_COUNT = 11


def _constant(name: str) -> str:
    m = re.search(rf"#define\s+{name}\s+(\S+)", THEMES_HEADER.read_text(encoding="utf-8"))
    assert m, name
    return m.group(1)


def _generated(tmp_path: Path) -> bytes:
    root = tmp_path / "root"
    link_icon_sources(root)
    return icons.build_themes_file(root)


def test_the_file_has_one_record_per_row_in_table_order(tmp_path):
    data = _generated(tmp_path)
    magic, version, count, size = HEADER.unpack_from(data)
    themes = icons.load_themes(REPO_ROOT)
    assert count == len(themes) == TABLE_THEME_COUNT
    assert size == RECORD.size
    assert len(data) == HEADER.size + count * size
    assert magic == int(_constant("UI_THEMES_MAGIC").rstrip("uU"), 0)
    assert bytes([magic]) == b"T"

    names = []
    for i, theme in enumerate(themes):
        rec = RECORD.unpack_from(data, HEADER.size + i * size)
        names.append(rec[0].rstrip(b"\0").decode())
        assert rec[0].rstrip(b"\0").decode() == theme.name
        assert rec[1:8] == (theme.bg, theme.panel, theme.fg, theme.fg_muted,
                            theme.accent, theme.line, theme.vif)
        assert rec[8] == theme.bar
        assert rec[9] == theme.bar_pct
        assert rec[10] == theme.shadow
        assert rec[11:] == theme.cat
    assert names[0] == "dune"
    assert names == [t.name for t in themes]


def test_the_header_version_is_the_readers(tmp_path):
    data = _generated(tmp_path)
    assert HEADER.unpack_from(data)[1] == int(_constant("UI_THEMES_VERSION"))


def test_the_reader_record_is_the_files(tmp_path):
    assert RECORD.size == 104
    assert HEADER.size == 8
    assert int(_constant("UI_THEME_NAME_MAX")) == 32


def test_a_second_run_is_byte_identical(tmp_path):
    root = tmp_path / "root"
    link_icon_sources(root)
    assert icons.build_themes_file(root) == icons.build_themes_file(root)


def test_a_name_that_does_not_fit_the_record_is_refused(tmp_path):
    root = tmp_path / "root"
    link_icon_sources(root)
    table = root / "sdk" / "ui" / "include" / "duneos" / "ui_themes_table.h"
    table.unlink()
    text = (REPO_ROOT / "sdk" / "ui" / "include" / "duneos" / "ui_themes_table.h").read_text()
    table.write_text(text.replace('"dune"', '"' + "x" * 40 + '"', 1))
    with pytest.raises(SystemExit):
        icons.build_themes_file(root)


# --- which images carry it ---------------------------------------------------

def _stage(tmp_path: Path, monkeypatch, height):
    root = tmp_path / "root"
    write_board(root, "tb", height)
    link_icon_sources(root)
    app = root / "apps" / "snake"
    (app / "build").mkdir(parents=True)
    (app / "build" / "app.elf").write_bytes(b"\x7fELF" + b"\0" * 124)
    board_record.write(app / "build", "tb")
    manifests = {"snake": (app, {"name": "snake", "icon": "snake_icon", "category": "games",
                                 "icon_svg": ""})}
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(flashimg, "_manifests_by_name", lambda: manifests)
    staging = tmp_path / "staging"
    profile = {"name": "p", "board": "tb", "apps_flash": ["snake"], "apps_sd": [],
               "init_flash": [], "init_sd": []}
    flashimg._stage(staging, "tb", profile, no_init=True)
    return root, staging


def test_a_board_with_a_display_stages_the_theme_file(tmp_path, monkeypatch):
    root, staging = _stage(tmp_path, monkeypatch, 135)
    assert (staging / STAGED_PATH).read_bytes() == icons.build_themes_file(root)


def test_a_board_without_a_display_does_not(tmp_path, monkeypatch):
    _root, staging = _stage(tmp_path, monkeypatch, None)
    assert not (staging / STAGED_PATH).exists()
    assert not (staging / "share").exists() or not list((staging / "share").rglob("themes.bin"))
