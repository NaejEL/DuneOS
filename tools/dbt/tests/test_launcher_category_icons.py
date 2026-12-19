"""ICONS-02 — manifest `icon_svg` validation, and the rendered SD icon cache.

The category and generic icons are tracked SVG sources; dbt renders every
`<theme>/<size>/<name>.dr` with the C renderer the device runs. Everything is
rendered under tmp_path; the only repo files read are tracked ones. Entry is
through the dbt modules with tools/ on sys.path (never tools/dbt.py: CLAUDE.md).
"""

import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, icons, manifest  # noqa: E402
from dbt.tests.icon_tree import link_icon_sources, write_board  # noqa: E402

CAT_SLUGS = ("radio", "nfc", "wifi", "tools", "games", "utilities", "system")
THEMES = [t.name for t in icons.load_themes(REPO_ROOT)]
ELEVEN = ("dune", "tokyo-night-dark", "tokyo-night-light", "dracula-dark",
          "dracula-light", "nord-dark", "nord-light", "rose-pine-dark",
          "rose-pine-light", "catppuccin-dark", "catppuccin-light")
APP_ICONS = sorted((REPO_ROOT / "apps").rglob("icon.svg"))
GOOD_SVG = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<path fill="cat" d="M3,3H21V21H3Z"/></svg>')


def _manifest(**extra) -> dict:
    base = {"name": "x", "version": "0.1.0", "required_abi_version": 1,
            "icon": "x_icon", "icon_svg": GOOD_SVG}
    base.update(extra)
    return base


# --- the eleven themes --------------------------------------------------------

def test_the_eleven_themes_are_in_the_table_and_dune_is_the_default():
    assert tuple(THEMES) == ELEVEN
    assert icons.DEFAULT_THEME == "dune" == THEMES[0]
    assert len({tuple(t.cat) for t in icons.load_themes(REPO_ROOT)}) == len(ELEVEN)


# --- manifest validation ------------------------------------------------------

def test_category_and_generic_sources_exist():
    for slug in CAT_SLUGS:
        assert (REPO_ROOT / icons.CATEGORY_ICON_DIR / f"cat_{slug}.svg").is_file()
    assert (REPO_ROOT / icons.GENERIC_ICON_SVG).is_file()
    assert [i.name for i in icons.builtin_icons(REPO_ROOT)] == (
        [f"cat_{s}" for s in CAT_SLUGS] + ["application"])


def test_every_material_source_is_accepted():
    assert len(APP_ICONS) >= 20
    sources = APP_ICONS + sorted((REPO_ROOT / icons.CATEGORY_ICON_DIR).glob("*.svg"))
    sources.append(REPO_ROOT / icons.GENERIC_ICON_SVG)
    for path in sources:
        icons.validate_icon_svg(icons.read_svg(path), REPO_ROOT)


def test_a_manifest_with_a_good_icon_svg_validates():
    manifest.validate_manifest(_manifest())


def test_an_icon_svg_file_next_to_the_manifest_is_embedded(tmp_path):
    (tmp_path / "duneos.yaml").write_text("name: x\nversion: '1'\nrequired_abi_version: 1\n")
    (tmp_path / "icon.svg").write_text(GOOD_SVG + "\n")
    assert manifest.load_manifest(tmp_path)["icon_svg"] == GOOD_SVG


def test_both_the_field_and_the_file_is_refused(tmp_path):
    (tmp_path / "duneos.yaml").write_text(
        "name: x\nversion: '1'\nrequired_abi_version: 1\nicon_svg: '<svg/>'\n")
    (tmp_path / "icon.svg").write_text(GOOD_SVG)
    with pytest.raises(SystemExit, match="keep one"):
        manifest.load_manifest(tmp_path)


@pytest.mark.parametrize("svg, message", [
    (GOOD_SVG.replace('fill="cat"', 'fill="#ff0000"'), "RGB fill"),
    (GOOD_SVG.replace("<path", "<g><path").replace("/></svg>", "/></g></svg>"),
     "element not allowed"),
    (GOOD_SVG.replace("<path", "<text").replace("/></svg>", "/></svg>"),
     "element not allowed"),
    (GOOD_SVG.replace('fill="cat"', 'fill="sparkle"'), "unknown fill role"),
    (GOOD_SVG.replace(' viewBox="0 0 24 24"', ""), "viewBox"),
    (GOOD_SVG.replace("<path", "<path onclick=\"x\""), "attribute not allowed"),
    (GOOD_SVG.replace("</svg>", '<path fill="cat" d="M0,0H1V1Z"/>' * 8 + "</svg>"),
     "more than 8 shapes"),
    (GOOD_SVG.replace("</svg>", "<!--" + "x" * 2100 + "-->" + "</svg>"), "over the 2048 byte"),
    (GOOD_SVG.replace("</svg>", "é</svg>"), "ASCII"),
    ("not an svg", "not a valid icon"),
])
def test_the_bad_cases_are_refused_naming_the_cause(svg, message, capsys):
    with pytest.raises(SystemExit) as exc:
        manifest.validate_manifest(_manifest(icon_svg=svg))
    assert message in str(exc.value.code)


def test_an_icon_svg_needs_a_cache_file_name():
    for bad in (None, "", "a b", "../x", "x" * 40):
        m = _manifest()
        if bad is None:
            del m["icon"]
        else:
            m["icon"] = bad
        with pytest.raises(SystemExit, match="'icon' name"):
            manifest.validate_manifest(m)


def test_a_non_string_icon_svg_is_refused():
    with pytest.raises(SystemExit, match="must be a string"):
        manifest.validate_manifest(_manifest(icon_svg=12))


# --- sizes --------------------------------------------------------------------

@pytest.mark.parametrize("board", ["m5stack-cardputer", "lilygo-t-embed-cc1101"])
def test_a_boards_sizes_come_from_its_panel(board):
    sizes = icons.board_icon_sizes(board, REPO_ROOT)
    assert len(sizes) == 3 and sizes == sorted(sizes, reverse=True)
    assert all(16 <= s <= 64 and s % 4 == 0 for s in sizes)
    expected = {"lilygo-t-embed-cc1101": [64, 40, 32], "m5stack-cardputer": [56, 36, 28]}
    assert sizes == expected[board]


def test_the_python_size_rule_is_the_c_rule(tmp_path):
    cc = shutil.which(os.environ.get("CC") or "gcc")
    if not cc:
        pytest.skip("no host C compiler")
    src = tmp_path / "sizes.c"
    src.write_text(
        '#include <stdio.h>\n#include "duneos/ui_themes.h"\n#include "duneos/ui_text_scale.h"\n'
        "int duneos_pref_get(const char *k, char *o, size_t n) { (void)k; (void)o; (void)n; return -1; }\n"
        "int duneos_pref_set(const char *k, const char *v) { (void)k; (void)v; return -1; }\n"
        "int main(void) {\n"
        "  for (int h = 40; h <= 960; h += 8) {\n"
        "    for (int w = 40; w <= 960; w += 40) {\n"
        "    int s[UI_ICON_SIZES];\n"
        f"    ui_icon_sizes_scaled(ui_icon_area(w, h, {board_facts.ICON_THEME_PAD}), ui_text_scale(ui_short_side(w, h)), s);\n"
        '    printf("%d %d %d %d %d\\n", w, h, s[0], s[1], s[2]);\n'
        "    }\n"
        "  }\n  return 0;\n}\n")
    exe = tmp_path / "sizes"
    subprocess.run([cc, "-std=c17", f"-I{REPO_ROOT / 'sdk/ui/include'}",
                    f"-I{REPO_ROOT / 'kernel/duneos_kernel/include'}", str(src),
                    str(REPO_ROOT / "sdk/ui/ui_themes.c"), "-o", str(exe)],
                   check=True, capture_output=True, text=True)
    rows = subprocess.run([str(exe)], check=True, capture_output=True,
                          text=True).stdout.splitlines()
    assert len(rows) == len(range(40, 961, 8)) * len(range(40, 961, 40))
    for row in rows:
        w, h, *c_sizes = (int(v) for v in row.split())
        assert board_facts.icon_sizes_for_screen(w, h) == c_sizes, f"panel {w}x{h}"


def test_a_missing_host_compiler_names_the_prerequisite(tmp_path, monkeypatch):
    monkeypatch.setenv("CC", "no-such-compiler-for-dbt")
    monkeypatch.setenv("DUNEOS_ICONRENDER_DIR", str(tmp_path / "none"))
    with pytest.raises(SystemExit) as exc:
        icons.renderer_binary(REPO_ROOT)
    msg = str(exc.value.code)
    assert "host C compiler" in msg and "set CC" in msg and "Windows" in msg


# --- the on-device built-ins are the SVGs dbt renders -------------------------

def _d_of(svg_text: str) -> str:
    return re.search(r' d="([^"]+)"', svg_text).group(1)


def test_iconcache_builtins_match_the_svg_sources():
    data = (REPO_ROOT / "tools" / "iconproto" / "icon_data.h").read_text(encoding="utf-8")
    paths = dict(re.findall(r'#define ICON_PATH_(\w+) \\\s*\n\s*"([^"]+)"', data))
    by_name = {name: paths[macro] for name, macro in re.findall(
        r'\{\s*"(\w+)",\s*ICON_SVG_OPEN ICON_PATH_(\w+)\s+ICON_SVG_CLOSE', data)}
    for slug in CAT_SLUGS:
        src = (REPO_ROOT / icons.CATEGORY_ICON_DIR / f"cat_{slug}.svg").read_text(
            encoding="utf-8")
        assert by_name[slug] == _d_of(src), f"cat_{slug}"

    cache = (REPO_ROOT / "apps" / "system" / "iconcache" / "iconcache.c").read_text(
        encoding="utf-8")
    app = re.search(r'#define ICON_PATH_APPLICATION \\\s*\n\s*"([^"]+)"', cache).group(1)
    generic = (REPO_ROOT / icons.GENERIC_ICON_SVG).read_text(encoding="utf-8")
    assert app == _d_of(generic)


def test_a_board_with_no_display_renders_nothing(tmp_path):
    write_board(tmp_path, "headless", None)
    link_icon_sources(tmp_path)
    assert icons.board_icon_sizes("headless", tmp_path) == []
    assert icons.render_cache(tmp_path / "sd", "headless", [], root=tmp_path) == []
    assert board_facts.icon_sizes({}) == []


# --- the rendered set ----------------------------------------------------------

REFERENCE_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "icon_render.h"

static uint8_t arena_mem[ICON_ARENA_BYTES];
static uint16_t px[ICON_MAX_SIZE * ICON_MAX_SIZE];
static uint8_t alpha[ICON_ALPHA_STRIDE(ICON_MAX_SIZE) * ICON_MAX_SIZE];
static char svg[ICON_SVG_MAX_BYTES + 2];

int main(int argc, char **argv)
{
    unsigned long long c[6];
    NSVGarena arena;
    icon_palette_t pal;
    icon_svg_diag_t diag;
    FILE *f;
    size_t n;
    int size, i;

    if (argc != 10) return 2;
    size = atoi(argv[2]);
    for (i = 0; i < 6; i++) c[i] = strtoull(argv[3 + i], NULL, 16);
    pal.bg = (uint32_t)c[0]; pal.tile = (uint32_t)c[1]; pal.fg = (uint32_t)c[2];
    pal.accent = (uint32_t)c[3]; pal.border = (uint32_t)c[4]; pal.cat = (uint32_t)c[5];
    f = fopen(argv[9], "rb");
    if (!f) return 3;
    n = fread(svg, 1, sizeof svg - 1, f);
    fclose(f);
    svg[n] = 0;
    memset(&diag, 0, sizeof diag);
    nsvgArenaInit(&arena, arena_mem, sizeof arena_mem);
    if (icon_render_alpha(svg, size, &pal, px, alpha, &arena, &diag)) return 4;
    f = fopen(argv[1], "wb");
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            fputc(px[y * size + x] & 0xff, f);
            fputc(px[y * size + x] >> 8, f);
        }
        for (i = 0; i < ICON_ALPHA_STRIDE(size); i++) fputc(alpha[y * ICON_ALPHA_STRIDE(size) + i], f);
    }
    fclose(f);
    return 0;
}
"""


@pytest.fixture(scope="module")
def reference(tmp_path_factory):
    """A second, independent front end over the ICONS-03 renderer library, which
    writes the rows of a format 1 image (pixels, then alpha bytes) with no .dr
    header."""
    work = tmp_path_factory.mktemp("reference")
    src = work / "reference.c"
    src.write_text(REFERENCE_C)
    exe = work / "reference"
    proto = REPO_ROOT / "tools" / "iconproto"
    done = subprocess.run(
        ["gcc", "-std=c17", "-O2", f"-I{proto}", f"-I{REPO_ROOT / 'third_party' / 'nanosvg'}",
         str(src), *(str(proto / s) for s in ("icon_svg.c", "icon_render.c", "icon_raster.c")),
         "-o", str(exe)], capture_output=True, text=True)
    assert done.returncode == 0, done.stderr
    return exe, work


def _expected_pixels(reference, theme, size, icon, tmp_path) -> bytes:
    exe, _work = reference
    svg = tmp_path / "ref.svg"
    svg.write_text(icon.svg)
    out = tmp_path / "ref.raw"
    cat = theme.cat[icon.category]
    cols = [f"{c:06x}" for c in (theme.bg, theme.panel, theme.fg, theme.accent, cat, cat)]
    done = subprocess.run([str(exe), str(out), str(size), *cols, str(svg)],
                          capture_output=True, text=True)
    assert done.returncode == 0, done.stderr
    return out.read_bytes()


def test_the_cache_is_the_full_theme_size_name_set_and_byte_identical(
        reference, tmp_path):
    root = tmp_path / "root"
    write_board(root, "tb", 170)
    link_icon_sources(root)
    app = root / "apps" / "snake"
    app.mkdir(parents=True)
    svg = icons.read_svg(REPO_ROOT / "apps" / "user" / "snake" / "icon.svg")
    pairs = [(app, {"name": "snake", "icon": "snake", "category": "games",
                    "icon_svg": svg})]

    sd = tmp_path / "sd"
    written = icons.render_cache(sd, "tb", pairs, root=root)

    sizes = icons.board_icon_sizes("tb", root)
    assert sizes == [64, 40, 32]
    names = [f"cat_{s}" for s in CAT_SLUGS] + ["application", "snake"]
    expected = sorted(f"share/icons/{t}/{s}/{n}.dr"
                      for t in ELEVEN for s in sizes for n in names)
    on_disk = sorted(p.relative_to(sd).as_posix() for p in sd.rglob("*.dr"))
    assert on_disk == expected
    assert sorted(p.relative_to(sd).as_posix() for p in written) == expected

    themes = {t.name: t for t in icons.load_themes(root)}
    by_name = {i.name: i for i in icons.builtin_icons(root) + icons.app_icons(pairs)}
    for rel in expected:
        _share, _icons, theme, size, fname = rel.split("/")
        size = int(size)
        data = (sd / rel).read_bytes()
        assert data[:8] == struct.pack("<HHHH", 0xD12E, size, size, 1), rel
        pixels = _expected_pixels(reference, themes[theme], size,
                                  by_name[fname[:-3]], tmp_path)
        assert data[8:] == pixels, rel


def test_rendering_is_deterministic(tmp_path):
    root = tmp_path / "root"
    write_board(root, "tb", 135)
    link_icon_sources(root)
    a = icons.render_cache(tmp_path / "a", "tb", [], root=root, themes=["dune"])
    b = icons.render_cache(tmp_path / "b", "tb", [], root=root, themes=["dune"])
    assert [p.read_bytes() for p in a] == [p.read_bytes() for p in b]


def test_flash_keeps_only_the_generic_icon_in_the_default_theme(tmp_path):
    root = tmp_path / "root"
    write_board(root, "tb", 170)
    link_icon_sources(root)
    staged = icons.render_flash_icons(tmp_path / "flash", "tb", root)
    assert sorted(p.relative_to(tmp_path / "flash").as_posix() for p in staged) == [
        f"share/icons/dune/{s}/application.dr" for s in (32, 40, 64)]
    assert not list((tmp_path / "flash").rglob("icons.pack"))   # flash keeps no pack


def test_the_theme_colours_reach_the_pixels(tmp_path):
    root = tmp_path / "root"
    write_board(root, "tb", 170)
    link_icon_sources(root)
    out = icons.render_cache(tmp_path / "sd", "tb", [], root=root,
                             themes=["dune", "nord-light"], sizes=[40])
    by = {(p.parts[-3], p.name): p.read_bytes() for p in out}
    assert by[("dune", "cat_games.dr")] != by[("nord-light", "cat_games.dr")]
    assert by[("dune", "cat_games.dr")] != by[("dune", "cat_radio.dr")]


def _rows(data: bytes, size: int):
    """(pixels, alpha nibbles) of a format 1 body: size rows of size RGB565 pixels
    then (size + 1) // 2 alpha bytes."""
    stride = (size + 1) // 2
    row_bytes = size * 2 + stride
    for y in range(size):
        row = data[8 + y * row_bytes: 8 + (y + 1) * row_bytes]
        alpha = [(row[size * 2 + (x >> 1)] >> ((x & 1) * 4)) & 15 for x in range(size)]
        yield row[:size * 2], alpha


def test_an_icon_is_transparent_outside_its_rounded_tile(tmp_path):
    root = tmp_path / "root"
    write_board(root, "tb", 170)
    link_icon_sources(root)
    out = icons.render_cache(tmp_path / "sd", "tb", [], root=root, themes=["dune"],
                             sizes=[64, 40, 32])
    assert out
    for path in out:
        size = int(path.parts[-2])
        data = path.read_bytes()
        assert len(data) == 8 + size * (size * 2 + (size + 1) // 2), path
        rows = list(_rows(data, size))
        assert rows[0][1][0] == 0 and rows[0][1][size - 1] == 0, path
        assert rows[size - 1][1][0] == 0 and rows[size - 1][1][size - 1] == 0, path
        assert rows[size // 2][1][size // 2] == 15, path
        assert rows[0][1][size // 2] == 15, path
        assert any(0 < a < 15 for _p, alpha in rows for a in alpha), path
