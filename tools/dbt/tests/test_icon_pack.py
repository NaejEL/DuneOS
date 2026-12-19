"""ICONS-PACK-01 — the Python writer of icons.pack.

Everything is built under tmp_path; the only repo files read are tracked ones (the
header that defines the format, the icon SVG sources, the theme table). Entry is
through the dbt modules with tools/ on sys.path.
"""

import struct
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import flashimg, icons, sdtarget  # noqa: E402
from dbt.tests.icon_tree import link_icon_sources, write_board  # noqa: E402

HEADER = Path("sdk/image/include/duneos/icon_pack.h")
THEMES = ["dune", "nord-light"]


def _root_with_header(tmp_path: Path, **edits) -> Path:
    """A repo root holding a copy of the format header with some #defines changed."""
    text = (REPO_ROOT / HEADER).read_text(encoding="utf-8")
    for name, value in edits.items():
        text = text.replace(f"#define {name} ", f"#define {name} {value} //", 1)
    dest = tmp_path / "root" / HEADER
    dest.parent.mkdir(parents=True)
    dest.write_text(text, encoding="utf-8")
    return tmp_path / "root"


def _entries(pack: bytes):
    """(name, size, offset) of every table entry, read with the layout the header
    documents."""
    _magic, _version, entry_size, count, _res, total = struct.unpack_from("<IHHHHI", pack)
    assert total == len(pack)
    out = []
    for i in range(count):
        raw, size, _r, off = struct.unpack_from("<32sHHI", pack, 20 + i * entry_size)
        out.append((raw.split(b"\0")[0].decode(), size, off))
    return out


def test_the_writer_takes_magic_version_and_entry_size_from_the_header(tmp_path):
    image = {("a", 4): b"\0" * icons.dr_length(4)}
    base = icons.build_pack(image, REPO_ROOT)
    magic, version, entry_size = struct.unpack_from("<IHH", base)
    assert (version, entry_size) == (1, 40) and magic == 0x4B504944

    root = _root_with_header(tmp_path, ICON_PACK_VERSION="7")
    assert struct.unpack_from("<H", icons.build_pack(image, root), 4)[0] == 7
    root = _root_with_header(tmp_path / "b", ICON_PACK_MAGIC="0x11223344u")
    assert struct.unpack_from("<I", icons.build_pack(image, root), 0)[0] == 0x11223344


def test_a_pack_holds_every_image_of_the_theme_sorted_at_its_bytes(tmp_path):
    root = tmp_path / "root"
    write_board(root, "tb", 135)
    link_icon_sources(root)
    app = root / "apps" / "snake"
    app.mkdir(parents=True)
    svg = icons.read_svg(REPO_ROOT / "apps" / "user" / "snake" / "icon.svg")
    pairs = [(app, {"name": "snake", "icon": "snake", "category": "games", "icon_svg": svg})]
    sd = tmp_path / "sd"
    sizes = icons.board_icon_sizes("tb", root)
    assert len(sizes) == 3
    icons.render_cache(sd, "tb", pairs, root=root, themes=THEMES)
    packs = icons.render_packs(sd, "tb", root, themes=THEMES)

    assert sorted(p.relative_to(sd).as_posix() for p in packs) == \
        [f"share/icons/{t}/icons.pack" for t in sorted(THEMES)]
    assert sorted(p.relative_to(sd).as_posix() for p in sd.rglob("icons.pack")) == \
        sorted(p.relative_to(sd).as_posix() for p in packs)
    names = {i.name for i in icons.builtin_icons(root)} | {"snake"}
    for theme in THEMES:
        pack = (sd / "share" / "icons" / theme / "icons.pack").read_bytes()
        entries = _entries(pack)
        assert entries == sorted(entries, key=lambda e: (e[0].encode(), e[1]))
        assert {(n, s) for n, s, _ in entries} == {(n, s) for n in names for s in sizes}
        for name, size, off in entries:
            per_file = (sd / "share" / "icons" / theme / str(size) / f"{name}.dr").read_bytes()
            assert pack[off:off + len(per_file)] == per_file
            assert off % 512 == 0


def test_a_board_with_no_display_gets_no_pack(tmp_path):
    root = tmp_path / "root"
    write_board(root, "headless", None)
    link_icon_sources(root)
    assert icons.render_packs(tmp_path / "sd", "headless", root) == []
    assert not list((tmp_path / "sd").rglob("icons.pack"))


def test_staging_the_sd_tree_writes_one_pack_per_theme_beside_the_images(tmp_path, monkeypatch):
    root = tmp_path / "root"
    write_board(root, "tb", 135)
    link_icon_sources(root)
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(flashimg, "_manifests_by_name", lambda: {})
    sd = tmp_path / "sd"
    flashimg.stage_sd_assets(sd, "tb", {"name": "p", "board": "tb", "apps_flash": [],
                                         "apps_sd": [], "init_flash": [], "init_sd": []})
    packs = sorted(p.relative_to(sd).as_posix() for p in sd.rglob("icons.pack"))
    assert packs == sorted(f"share/icons/{t.name}/icons.pack" for t in icons.load_themes(root))
    assert list(sd.rglob("application.dr"))   # the per-file fallback stays
    assert len(icons.PACK_FILE) <= sdtarget.MTP_NAME_MAX
