"""A `.dr` with an alpha plane: `dbt img convert --alpha keep` writes it, the default
still flattens, and every system theme carries the bar roles the launcher blends.
Pillow is a dbt dependency (tools/dbt.py bootstraps it); files live under tmp_path."""

import struct
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from PIL import Image  # noqa: E402

from dbt import icons, img  # noqa: E402


def _png(tmp_path: Path, rgba_rows) -> Path:
    h, w = len(rgba_rows), len(rgba_rows[0])
    im = Image.new("RGBA", (w, h))
    im.putdata([px for row in rgba_rows for px in row])
    out = tmp_path / "in.png"
    im.save(out)
    return out


RED = (255, 0, 0)
ROWS = [
    [RED + (0,), RED + (255,), RED + (128,)],
    [RED + (255,), RED + (0,), RED + (64,)],
]


def _alpha(data: bytes, w: int, y: int):
    stride = (w + 1) // 2
    row = data[8 + y * (w * 2 + stride): 8 + (y + 1) * (w * 2 + stride)]
    return [(row[w * 2 + (x >> 1)] >> ((x & 1) * 4)) & 15 for x in range(w)], row[:w * 2]


def test_keep_writes_format_1_with_a_four_bit_plane(tmp_path):
    out = tmp_path / "a.dr"
    img.convert(_png(tmp_path, ROWS), out, alpha="keep")
    data = out.read_bytes()
    assert data[:8] == struct.pack("<HHHH", 0xD12E, 3, 2, 1)
    assert len(data) == 8 + 2 * (3 * 2 + 2)
    a0, p0 = _alpha(data, 3, 0)
    a1, _p1 = _alpha(data, 3, 1)
    assert a0 == [0, 15, 8]           # 128/255 rounds to 8
    assert a1 == [15, 0, 4]           # 64/255 rounds to 4
    assert struct.unpack("<3H", p0)[1] == 0xF800   # the object's colour, not a mix


def test_the_default_still_flattens_over_the_background(tmp_path):
    out = tmp_path / "f.dr"
    img.convert(_png(tmp_path, ROWS), out)
    data = out.read_bytes()
    assert data[:8] == struct.pack("<HHHH", 0xD12E, 3, 2, 0)
    assert len(data) == 8 + 3 * 2 * 2
    px = struct.unpack("<6H", data[8:])
    assert px[0] == 0x0000 and px[1] == 0xF800   # transparent -> black background

    out2 = tmp_path / "g.dr"
    img.convert(_png(tmp_path, ROWS), out2, background=(0, 255, 0))
    assert struct.unpack("<6H", out2.read_bytes()[8:])[0] == 0x07E0


def test_keep_on_an_opaque_picture_stays_format_0(tmp_path):
    im = Image.new("RGB", (4, 2), (10, 20, 30))
    src = tmp_path / "o.png"
    im.save(src)
    out = tmp_path / "o.dr"
    img.convert(src, out, alpha="keep")
    assert out.read_bytes()[:8] == struct.pack("<HHHH", 0xD12E, 4, 2, 0)


def test_keep_resizes_the_alpha_with_the_colour(tmp_path):
    out = tmp_path / "r.dr"
    img.convert(_png(tmp_path, ROWS), out, resize=(6, 4), alpha="keep")
    data = out.read_bytes()
    assert data[:8] == struct.pack("<HHHH", 0xD12E, 6, 4, 1)
    assert len(data) == 8 + 4 * (6 * 2 + 3)


def test_pack_dr_matches_the_documented_layout():
    rgb = bytes([255, 255, 255] * 3)
    data = img.pack_dr(3, 1, rgb, bytes([0, 255, 255]))
    assert data[:8] == struct.pack("<HHHH", 0xD12E, 3, 1, 1)
    assert data[8:14] == b"\xff\xff" * 3
    assert data[14:16] == bytes([0xF0, 0x0F])     # pixels 0,1 in byte 0 (low nibble first)
    assert len(data) == 16
    assert img.pack_dr(3, 1, rgb)[:8] == struct.pack("<HHHH", 0xD12E, 3, 1, 0)


def test_every_theme_row_has_the_bar_roles():
    themes = icons.load_themes(REPO_ROOT)
    assert len(themes) == 11
    for t in themes:
        assert 0 < t.bar_pct < 100, t.name
        assert t.bar <= 0xFFFFFF and t.shadow <= 0xFFFFFF, t.name
        assert t.bar >> 16 == (t.bar >> 8) & 0xFF == t.bar & 0xFF, f"{t.name}: bar is a grey"
        assert t.shadow != t.bar, t.name


def test_the_blend_is_compiled_out_of_a_board_that_streams(tmp_path):
    """A board with no /dev/fb0 has nothing under the pixel to blend with: its launcher
    must not carry gfx_alpha.c (duneos.yaml `sources:` cannot depend on the board, the
    code can). Built with the include path of such a board, the object is empty."""
    import shutil
    import subprocess

    cc = shutil.which("gcc")
    assert cc, "a host C compiler is a dbt prerequisite (docs/dev/build-and-flash.md)"
    sdk = REPO_ROOT / "sdk"
    host = REPO_ROOT / "tests" / "host"
    flags = ["-std=c17", "-c", f"-I{sdk / 'display' / 'include'}", f"-I{sdk / 'ui' / 'include'}",
             f"-I{REPO_ROOT / 'kernel' / 'duneos_kernel' / 'include'}"]
    src = sdk / "display" / "gfx_alpha.c"

    def symbols(extra):
        obj = tmp_path / ("a%d.o" % len(extra))
        done = subprocess.run([cc, *flags, *extra, str(src), "-o", str(obj)],
                              capture_output=True, text=True)
        assert done.returncode == 0, done.stderr
        nm = subprocess.run(["nm", "--defined-only", str(obj)], capture_output=True, text=True)
        return [line.split()[-1] for line in nm.stdout.splitlines()]

    assert "gfx_blend_ops" in symbols([])
    assert symbols([f"-I{host / 'nofb0'}"]) == []
