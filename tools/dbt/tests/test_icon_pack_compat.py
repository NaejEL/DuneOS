"""ICONS-PACK-01 — a pack the Python writer makes is read by the device's C reader.

The reader is compiled from the shipped sdk/image/libicon_pack.c into a small host
program (the way icons.renderer_binary builds iconrender) under tmp_path.
"""

import shutil
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import icons  # noqa: E402

PROGRAM = r"""
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include "duneos/icon_pack.h"
int main(int argc, char **argv)
{
    icon_pack_hdr_t h;
    char name[64];
    int size;
    uint32_t off;
    int fd = argc > 1 ? open(argv[1], O_RDONLY) : -1;
    if (fd < 0 || icon_pack_check(fd, true, &h) != 0) { puts("invalid"); return 1; }
    puts("valid");
    while (scanf("%63s %d", name, &size) == 2)
        printf("%s %d %ld\n", name, size,
               icon_pack_find(fd, &h, name, size, &off) == 0 ? (long)off : -1L);
    return 0;
}
"""


@pytest.fixture()
def reader(tmp_path):
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc:
        pytest.skip("no host C compiler")
    src = tmp_path / "reader.c"
    src.write_text(PROGRAM)
    exe = tmp_path / "reader"
    done = subprocess.run(
        [cc, "-std=c17", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
         f"-I{REPO_ROOT / 'sdk/image/include'}", str(src),
         str(REPO_ROOT / "sdk/image/libicon_pack.c"), "-o", str(exe)],
        capture_output=True, text=True)
    assert done.returncode == 0, done.stderr
    return exe


def _images():
    out = {}
    for name in ("application", "cat_radio", "snake_icon", "z"):
        for size in (32, 40, 64):
            out[(name, size)] = bytes((ord(name[0]) + size + i) & 0xFF
                                      for i in range(icons.dr_length(size)))
    return out


def _run(exe, pack: Path, queries: str):
    done = subprocess.run([str(exe), str(pack)], input=queries, capture_output=True, text=True)
    return done.stdout.split("\n")


def test_the_c_reader_finds_every_entry_where_python_wrote_it(reader, tmp_path):
    images = _images()
    pack = icons.build_pack(images, REPO_ROOT)
    path = tmp_path / "icons.pack"
    path.write_bytes(pack)
    queries = "".join(f"{n} {s}\n" for n, s in images) + "nothing 32\napplication 48\n"
    lines = _run(reader, path, queries)
    assert lines[0] == "valid"
    for (name, size), body in images.items():
        got = next(ln for ln in lines[1:] if ln.startswith(f"{name} {size} "))
        off = int(got.split()[2])
        assert off > 0 and pack[off:off + len(body)] == body
    assert "nothing 32 -1" in lines and "application 48 -1" in lines


def test_the_c_reader_refuses_a_damaged_pack(reader, tmp_path):
    pack = icons.build_pack(_images(), REPO_ROOT)
    path = tmp_path / "icons.pack"
    for damaged in (pack[:-1], pack + b"\0", pack[:30] + bytes([pack[30] ^ 1]) + pack[31:]):
        path.write_bytes(damaged)
        assert _run(reader, path, "")[0] == "invalid"
