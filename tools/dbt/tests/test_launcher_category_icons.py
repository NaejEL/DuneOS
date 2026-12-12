"""SPEC-launcher-02 — the 7 category PNGs convert to valid 48x48 .dr icons and
are staged into /share/icons by the existing default-icon installer.

Entry is through the dbt modules with tools/ on sys.path (never a shell to
tools/dbt.py, which bootstraps a venv — CLAUDE.md). The only repo source read is
the tracked assets/icons/ tree; every output is built under tmp_path, and the
non-breaking case runs the installer against a tmp root (read guard: LEG-38).
"""

import struct
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import flashimg, img  # noqa: E402
from dbt.builder import ICON_SIZE  # noqa: E402

CAT_SLUGS = ("radio", "nfc", "wifi", "tools", "games", "utilities", "system")

_MAGIC = 0xD12E
_FMT_RGB565 = 0
_HEADER_FMT = "<HHHH"
_DR_SIZE = 8 + 48 * 48 * 2   # 8-byte header + 48x48 RGB565 == 4616


def _cat_png(slug: str) -> Path:
    return REPO_ROOT / "assets" / "icons" / f"cat_{slug}.png"


def test_category_pngs_present():
    for slug in CAT_SLUGS:
        assert _cat_png(slug).is_file(), f"missing tracked source cat_{slug}.png"


# ------------------------------------------------------------------- AC2

def test_category_pngs_convert_to_valid_dr(tmp_path):
    assert ICON_SIZE == (48, 48)
    for slug in CAT_SLUGS:
        out = tmp_path / f"cat_{slug}.dr"
        img.convert(_cat_png(slug), out, resize=ICON_SIZE)

        data = out.read_bytes()
        assert len(data) == _DR_SIZE, f"cat_{slug}.dr size {len(data)} != {_DR_SIZE}"
        magic, w, h, fmt = struct.unpack_from(_HEADER_FMT, data, 0)
        assert magic == _MAGIC
        assert (w, h) == (48, 48)
        assert fmt == _FMT_RGB565


# ------------------------------------------------------------------- AC3

def test_default_icons_stage_all_categories(tmp_path):
    staging = tmp_path / "staging"
    flashimg._install_default_icons(staging)

    icons_dir = staging / "share" / "icons"
    for slug in CAT_SLUGS:
        dst = icons_dir / f"cat_{slug}.dr"
        assert dst.is_file(), f"cat_{slug}.dr not staged"
        assert dst.stat().st_size == _DR_SIZE


# ------------------------------------------------------------------- AC6

def _install_from_root(monkeypatch, tmp_path, make_source) -> Path:
    """Run _install_default_icons against a throw-away repo root whose
    assets/icons/ is shaped by make_source(dir)."""
    fake_root = tmp_path / "root"
    icons_src = fake_root / "assets" / "icons"
    icons_src.mkdir(parents=True)
    make_source(icons_src)
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", fake_root)

    staging = tmp_path / "staging"
    flashimg._install_default_icons(staging)
    return staging / "share" / "icons"


def _assert_no_cat_dr(icons_dir: Path):
    staged = list(icons_dir.glob("cat_*.dr")) if icons_dir.is_dir() else []
    assert staged == [], f"unexpected category icons staged: {staged}"


def test_no_category_icons_when_sources_filtered(monkeypatch, tmp_path):
    # A source with only unrelated icons: no cat_*.png, so no cat_*.dr, no error.
    def make(src: Path):
        tracked = REPO_ROOT / "assets" / "icons" / "application.png"
        (src / "application.png").write_bytes(tracked.read_bytes())

    icons_dir = _install_from_root(monkeypatch, tmp_path, make)
    assert (icons_dir / "application.dr").is_file()
    _assert_no_cat_dr(icons_dir)


def test_no_category_icons_when_source_empty(monkeypatch, tmp_path):
    icons_dir = _install_from_root(monkeypatch, tmp_path, lambda src: None)
    _assert_no_cat_dr(icons_dir)
