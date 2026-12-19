"""
icons — the SD icon cache (ICONS-02): validate an app's `icon_svg`, and render
every `<theme>/<size>/<name>.dr` image with the renderer the device runs.

The renderer is C (tools/iconproto: icon_svg.c, icon_render.c, icon_raster.c,
unchanged), built once into a small host binary, `iconrender`, so the images dbt
writes are byte for byte the ones the iconcache bin would render on the board.
The theme palettes live in sdk/ui/include/duneos/ui_themes_table.h, which the C
side expands and this module parses: one table, no copy.

An image is `share/icons/<theme>/<size>/<name>.dr`, and each theme's images are also
gathered in `share/icons/<theme>/icons.pack`, which the launcher reads with one open
(sdk/image/include/duneos/icon_pack.h defines it): 8-byte .dr header (format 1,
RGB565 with 4-bit alpha) then size rows, each size RGB565 pixels followed by
(size + 1) / 2 alpha bytes (sdk/image/include/duneos/image.h). Outside the
rounded tile the image is transparent, so the launcher can show a wallpaper
through the corners; an image rendered before that (format 0) still loads, with
the theme background there, until `dbt system deploy` renders the cache again.

The same table also becomes `share/themes.bin` (SDK-SLIM-02), the one file the
device reads a theme's palette from: an 8-byte header (magic, version, count,
record size) then one 104-byte record per row, in the table's order. The layout
is `ui_themes_header_t` and `ui_theme_def_t` of <duneos/ui_themes.h>, whose
UI_THEMES_VERSION this module reads rather than copies.
"""

from __future__ import annotations

import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

from . import board_facts
from .constants import DUNEOS_ROOT
from .manifest import _CATEGORIES

ICON_SVG_MAX_BYTES = 2048
DEFAULT_THEME = "dune"
GENERIC_ICON = "application"

#: appmeta_category_t order (sdk/app/include/duneos/appmeta.h): OTHER is 0, the
#: manifest tokens follow. A theme's `cat` colours are indexed the same way.
CATEGORY_SLUGS = ("other",) + tuple(_CATEGORIES)

THEME_TABLE = Path("sdk") / "ui" / "include" / "duneos" / "ui_themes_table.h"
THEME_HEADER = Path("sdk") / "ui" / "include" / "duneos" / "ui_themes.h"
PACK_HEADER = Path("sdk") / "image" / "include" / "duneos" / "icon_pack.h"
PACK_FILE = "icons.pack"
THEMES_FILE = Path("share") / "themes.bin"
_THEMES_HEADER = struct.Struct("<BBBxHxx")
_THEME_RECORD = struct.Struct("<32s7IIB3xI8I")
_THEME_NAME_MAX = 32
_THEMES_MAX = 255
CATEGORY_ICON_DIR = Path("apps") / "user" / "launcher" / "icons"
GENERIC_ICON_SVG = Path("assets") / "icons" / "application.svg"
_ICONPROTO = Path("tools") / "iconproto"
_RENDER_SOURCES = ("icon_cli.c", "icon_svg.c", "icon_render.c", "icon_raster.c")
_RENDER_ENV = "DUNEOS_ICONRENDER_DIR"


@dataclass(frozen=True)
class Theme:
    name: str
    bg: int
    panel: int
    fg: int
    fg_muted: int
    accent: int
    line: int
    vif: int
    bar: int          #: bar colour over a wallpaper
    bar_pct: int      #: its opacity, percent
    shadow: int       #: behind a text drawn without a box
    cat: tuple[int, ...]


_COLOUR = r"\s*,\s*0x[0-9A-Fa-f]{6}"
_ROW = re.compile(
    r'UI_THEME_ROW\(\s*"([^"]+)"((?:' + _COLOUR + r'){8})\s*,\s*(\d+)\s*,\s*0x([0-9A-Fa-f]{6})'
    r'((?:' + _COLOUR + r'){8})\s*\)')


def load_themes(root: Path = DUNEOS_ROOT) -> list[Theme]:
    """The system themes, in the table's order (the first is the default)."""
    text = (root / THEME_TABLE).read_text(encoding="utf-8")
    themes = []
    for m in _ROW.finditer(text):
        base = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{6})", m.group(2))]
        cat = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{6})", m.group(5))]
        themes.append(Theme(m.group(1), *base[:7], base[7], int(m.group(3)),
                            int(m.group(4), 16), tuple(cat)))
    if not themes:
        sys.exit(f"ERROR: no UI_THEME_ROW in {root / THEME_TABLE}")
    return themes


def _header_constant(root: Path, name: str, header: Path = THEME_HEADER) -> str:
    m = re.search(rf"#define\s+{name}\s+(\S+)", (root / header).read_text(encoding="utf-8"))
    if not m:
        sys.exit(f"ERROR: {name} not defined in {root / header}")
    return m.group(1)


def build_themes_file(root: Path = DUNEOS_ROOT) -> bytes:
    """The bytes of /share/themes.bin: header, then one record per table row."""
    themes = load_themes(root)
    if len(themes) > _THEMES_MAX:
        sys.exit(f"ERROR: {len(themes)} themes do not fit the {_THEMES_MAX} the header counts")
    magic = int(_header_constant(root, "UI_THEMES_MAGIC").rstrip("uU"), 0)
    version = int(_header_constant(root, "UI_THEMES_VERSION"))
    out = bytearray(_THEMES_HEADER.pack(magic, version, len(themes), _THEME_RECORD.size))
    for t in themes:
        name = t.name.encode("ascii")
        if len(name) >= _THEME_NAME_MAX:
            sys.exit(f"ERROR: theme name '{t.name}' does not fit {_THEME_NAME_MAX - 1} bytes")
        out += _THEME_RECORD.pack(name, t.bg, t.panel, t.fg, t.fg_muted, t.accent, t.line,
                                  t.vif, t.bar, t.bar_pct, t.shadow, *t.cat)
    return bytes(out)


def render_themes_file(staging: Path, board_name: str, root: Path = DUNEOS_ROOT) -> list[Path]:
    """/share/themes.bin for a board that declares a display; nothing for one without."""
    if not board_icon_sizes(board_name, root):
        return []
    dest = staging / THEMES_FILE
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(build_themes_file(root))
    return [dest]


def _pack_constant(root: Path, name: str) -> int:
    return int(_header_constant(root, name, PACK_HEADER).rstrip("uU"), 0)


def dr_length(size: int) -> int:
    """Bytes of a format 1 image of size x size (icon_pack_dr_len)."""
    return 8 + (size * 2 + (size + 1) // 2) * size


def build_pack(images: dict[tuple[str, int], bytes], root: Path = DUNEOS_ROOT) -> bytes:
    """The bytes of one theme's icons.pack (sdk/image/include/duneos/icon_pack.h): a
    header, the table of (name, size) entries in strcmp order, then every image.
    Magic, version and the layout sizes are read from that header."""
    magic = _pack_constant(root, "ICON_PACK_MAGIC")
    version = _pack_constant(root, "ICON_PACK_VERSION")
    head_size = _pack_constant(root, "ICON_PACK_HEADER_SIZE")
    name_len = _pack_constant(root, "ICON_PACK_NAME_LEN")
    entry_size = _pack_constant(root, "ICON_PACK_ENTRY_SIZE")
    align = _pack_constant(root, "ICON_PACK_ALIGN")
    keys = sorted(images, key=lambda k: (k[0].encode("ascii"), k[1]))
    first = head_size + len(keys) * entry_size
    table = bytearray()
    data = bytearray()
    for name, size in keys:
        raw = name.encode("ascii")
        if len(raw) >= name_len:
            sys.exit(f"ERROR: icon name '{name}' does not fit the {name_len - 1} bytes of "
                     f"an icon pack entry")
        if len(images[(name, size)]) != dr_length(size):
            sys.exit(f"ERROR: icon '{name}' at {size} px is {len(images[(name, size)])} "
                     f"bytes, not the {dr_length(size)} of a format 1 image")
        data += bytes(-(first + len(data)) % align)
        table += struct.pack(f"<{name_len}sHHI", raw, size, 0, first + len(data))
        data += images[(name, size)]
    head = struct.pack("<IHHHHI", magic, version, entry_size, len(keys), 0,
                       first + len(data))
    check = _fnv1a(head + bytes(table))
    return head + struct.pack("<I", check) + bytes(table) + bytes(data)


def _fnv1a(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def category_id(slug: str | None) -> int:
    """appmeta_category_t of a manifest `category` token; unknown or absent is
    OTHER, as the SDK reads it."""
    return CATEGORY_SLUGS.index(slug) if slug in CATEGORY_SLUGS else 0


# ---------------------------------------------------------------------------
# The host renderer
# ---------------------------------------------------------------------------

def _renderer_dir(root: Path) -> Path:
    override = os.environ.get(_RENDER_ENV)
    return Path(override) if override else root / "build" / "iconrender"


def renderer_binary(root: Path = DUNEOS_ROOT) -> Path:
    """The `iconrender` host binary, built from tools/iconproto when it is
    missing or older than its sources."""
    proto = root / _ICONPROTO
    nano = root / "third_party" / "nanosvg"
    sources = [proto / s for s in _RENDER_SOURCES]
    deps = sources + sorted(proto.glob("*.h")) + sorted(nano.glob("*.h"))
    exe = _renderer_dir(root) / "iconrender"
    if exe.exists() and all(d.stat().st_mtime <= exe.stat().st_mtime for d in deps):
        return exe

    cc = os.environ.get("CC") or "gcc"
    if not shutil.which(cc):
        sys.exit(f"ERROR: icons are validated and rendered with a host C compiler "
                 f"(the device's own renderer, built once) and '{cc}' was not found. "
                 f"Install gcc or clang (Linux: build-essential; macOS: xcode-select "
                 f"--install; Windows: MSYS2 or MinGW-w64 gcc on PATH) or set CC to "
                 f"one; see docs/dev/build-and-flash.md (Host C compiler)")
    exe.parent.mkdir(parents=True, exist_ok=True)
    cmd = [cc, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-Wdouble-promotion",
           f"-I{proto}", f"-I{nano}", *map(str, sources), "-o", str(exe)]
    done = subprocess.run(cmd, capture_output=True, text=True)
    if done.returncode != 0:
        sys.exit(f"ERROR: cannot build the icon renderer:\n{done.stderr}")
    return exe


def validate_icon_svg(svg, root: Path = DUNEOS_ROOT) -> None:
    """Exit with a message naming the offending element when `svg` is not an
    icon the renderer accepts: more than 2 KB, not ASCII, or outside the path-only
    subset (at most 8 shapes, fills are theme roles, never RGB)."""
    if not isinstance(svg, str):
        sys.exit("ERROR: manifest 'icon_svg' must be a string")
    if len(svg.encode("utf-8")) > ICON_SVG_MAX_BYTES:
        sys.exit(f"ERROR: manifest 'icon_svg' is {len(svg.encode('utf-8'))} bytes, "
                 f"over the {ICON_SVG_MAX_BYTES} byte limit")
    if not svg.isascii():
        sys.exit("ERROR: manifest 'icon_svg' must be ASCII")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "icon.svg"
        src.write_text(svg, encoding="ascii")
        done = subprocess.run([str(renderer_binary(root)), "validate", str(src)],
                              capture_output=True, text=True)
    if done.returncode != 0:
        sys.exit(f"ERROR: manifest 'icon_svg' is not a valid icon: "
                 f"{done.stderr.strip()}")


def read_svg(path: Path) -> str:
    return path.read_text(encoding="utf-8").strip()


# ---------------------------------------------------------------------------
# Sizes
# ---------------------------------------------------------------------------

def board_icon_sizes(board_name: str, root: Path = DUNEOS_ROOT) -> list[int]:
    """The sizes the board's launcher displays, derived from its panel
    (board.yaml `display.height`); empty for a board with no display."""
    import yaml
    with open(root / "boards" / board_name / "board.yaml", encoding="utf-8") as f:
        cfg = yaml.safe_load(f) or {}
    board = cfg.get("board") if isinstance(cfg.get("board"), dict) else cfg
    return board_facts.icon_sizes(board)


# ---------------------------------------------------------------------------
# Rendering
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class Icon:
    name: str
    category: int
    svg: str


def builtin_icons(root: Path = DUNEOS_ROOT) -> list[Icon]:
    """The icons the OS owns: one per category, then the generic application."""
    icons = []
    for cid, slug in enumerate(CATEGORY_SLUGS):
        if cid == 0:
            continue
        icons.append(Icon(f"cat_{slug}", cid, read_svg(root / CATEGORY_ICON_DIR / f"cat_{slug}.svg")))
    icons.append(Icon(GENERIC_ICON, 0, read_svg(root / GENERIC_ICON_SVG)))
    return icons


def app_icons(apps: Iterable[tuple[Path, dict]]) -> list[Icon]:
    """The icons the given (app_dir, manifest) pairs declare: a manifest `icon`
    name and an `icon_svg`. Two apps sharing a name render once."""
    icons: dict[str, Icon] = {}
    for _app_dir, manifest in apps:
        name, svg = manifest.get("icon"), manifest.get("icon_svg")
        if not name or not svg or name in icons:
            continue
        icons[name] = Icon(name, category_id(manifest.get("category")), svg)
    return list(icons.values())


def image_path(dest: Path, theme: str, size: int, name: str) -> Path:
    return dest / "share" / "icons" / theme / str(size) / f"{name}.dr"


def _job_line(out: Path, size: int, theme: Theme, icon: Icon, svg_file: Path) -> str:
    cat = theme.cat[icon.category]
    cols = (theme.bg, theme.panel, theme.fg, theme.accent, cat, cat)
    return "\t".join([str(out), str(size), *(f"{c:06x}" for c in cols), str(svg_file)])


def render_images(dest: Path, jobs: list[tuple[str, int, Icon]],
                  root: Path = DUNEOS_ROOT) -> list[Path]:
    """Render (theme name, size, icon) jobs into `dest`/share/icons/..., returning
    the files written, in job order."""
    themes = {t.name: t for t in load_themes(root)}
    exe = renderer_binary(root)
    written: list[Path] = []
    with tempfile.TemporaryDirectory() as tmp:
        sources: dict[str, Path] = {}
        lines = []
        for theme_name, size, icon in jobs:
            if theme_name not in themes:
                sys.exit(f"ERROR: unknown icon theme '{theme_name}'")
            key = hashlib.sha1(icon.svg.encode("utf-8")).hexdigest()
            if key not in sources:
                sources[key] = Path(tmp) / f"{key}.svg"
                sources[key].write_text(icon.svg, encoding="utf-8")
            out = image_path(dest, theme_name, size, icon.name)
            out.parent.mkdir(parents=True, exist_ok=True)
            lines.append(_job_line(out, size, themes[theme_name], icon, sources[key]))
            written.append(out)
        job_file = Path(tmp) / "jobs.tsv"
        job_file.write_text("\n".join(lines) + "\n", encoding="utf-8")
        done = subprocess.run([str(exe), "render", str(job_file)],
                              capture_output=True, text=True)
    if done.returncode != 0:
        sys.exit(f"ERROR: icon rendering failed:\n{done.stderr.strip()}")
    return written


def write_packs(dest: Path, theme_names: list[str], sizes: list[int],
                root: Path = DUNEOS_ROOT) -> list[Path]:
    """One icons.pack per theme under `dest`/share/icons/<theme>/, from the per-file
    images already rendered there at `sizes`. The per-file images stay: they are
    what a card falls back to for an image the pack lacks."""
    written = []
    for theme in theme_names:
        images = {}
        for size in sizes:
            folder = dest / "share" / "icons" / theme / str(size)
            for f in sorted(folder.glob("*.dr")):
                images[(f.stem, size)] = f.read_bytes()
        out = dest / "share" / "icons" / theme / PACK_FILE
        out.write_bytes(build_pack(images, root))
        written.append(out)
    return written


def render_packs(dest: Path, board_name: str, root: Path = DUNEOS_ROOT,
                 themes: list[str] | None = None) -> list[Path]:
    """The icons.pack of every theme of a board, over the images render_cache wrote
    under `dest`; none for a board with no display."""
    sizes = board_icon_sizes(board_name, root)
    if not sizes:
        return []
    return write_packs(dest, themes or [t.name for t in load_themes(root)], sizes, root)


def render_cache(dest: Path, board_name: str, apps: Iterable[tuple[Path, dict]],
                 root: Path = DUNEOS_ROOT, themes: list[str] | None = None,
                 sizes: list[int] | None = None) -> list[Path]:
    """The SD icon cache of a board: every theme x displayed size x (category
    icon, generic icon, declared app icon) under `dest`/share/icons/, one image per
    file (render_packs gathers them). A board with no display gets none. Returns the
    files written."""
    sizes = board_icon_sizes(board_name, root) if sizes is None else sizes
    if not sizes:
        return []
    names = themes or [t.name for t in load_themes(root)]
    icons = builtin_icons(root) + app_icons(apps)
    jobs = [(t, s, i) for t in names for s in sizes for i in icons]
    return render_images(dest, jobs, root)


def render_flash_icons(staging: Path, board_name: str, root: Path = DUNEOS_ROOT) -> list[Path]:
    """What flash keeps (ASSETS-01): the generic `application` icon at each size of
    the board, in the default theme only."""
    sizes = board_icon_sizes(board_name, root)
    if not sizes:
        return []
    generic = [i for i in builtin_icons(root) if i.name == GENERIC_ICON]
    return render_images(staging, [(DEFAULT_THEME, s, i) for s in sizes for i in generic], root)
