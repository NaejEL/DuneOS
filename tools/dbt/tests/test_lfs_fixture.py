"""VFS-NATIVE-01 S4 — the on-disk contract of the native LittleFS backend.

tests/host/test_vfs_lfs.c mounts two committed images without formatting them. One
is the sysbin image `dbt system flash` writes; this test keeps it honest: packing
the same files through flashimg._pack() must give the same mounted tree, so a change
to flashimg's geometry (or a littlefs-python bump) turns this red instead of
leaving the host test reading a stale image. It also pins the kernel's geometry
to flashimg's: same block size, and read/program sizes that divide flashimg's.
Everything is built under tmp_path; the repo files read are tracked ones.
"""

import importlib.util
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import flashimg  # noqa: E402

FIXTURES = REPO_ROOT / "tests" / "host" / "fixtures"
VFS_LFS_H = REPO_ROOT / "kernel" / "duneos_kernel" / "include" / "duneos" / "vfs_lfs.h"
DISK_VERSION_2_1 = 0x00020001


def _generator():
    spec = importlib.util.spec_from_file_location(
        "make_sysbin_fixture", FIXTURES / "make_sysbin_fixture.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _kernel_constant(name: str) -> int:
    m = re.search(rf"#define\s+{name}\s+(\d+)u?\b", VFS_LFS_H.read_text())
    assert m, f"{name} not in vfs_lfs.h"
    return int(m.group(1))


def _unsparse(blob: bytes) -> bytes:
    import struct
    magic_len = 4
    block, blocks = struct.unpack_from("<II", blob, magic_len)
    image = bytearray(b"\xff" * (block * blocks))
    off = magic_len + 8
    while off < len(blob):
        (idx,) = struct.unpack_from("<I", blob, off)
        off += 4
        image[idx * block:(idx + 1) * block] = blob[off:off + block]
        off += block
    return bytes(image)


def _tree(image: bytes) -> tuple:
    """Mount an image with flashimg's geometry and return (disk version, files)."""
    import littlefs
    lfs = littlefs.LittleFS(block_size=flashimg._LFS_BLOCK_SIZE,
                            block_count=len(image) // flashimg._LFS_BLOCK_SIZE,
                            read_size=flashimg._LFS_READ_SIZE,
                            prog_size=flashimg._LFS_PROG_SIZE, mount=False)
    lfs.context.buffer = bytearray(image)
    lfs.mount()
    files = {}
    for root, dirs, names in lfs.walk("/"):
        for d in dirs:
            files[(root.rstrip("/") + "/" + d)] = None
        for n in names:
            path = root.rstrip("/") + "/" + n
            with lfs.open(path, "rb") as fh:
                files[path] = fh.read()
    return lfs.fs_stat().disk_version, files


def test_committed_sysbin_image_is_what_flashimg_packs():
    # Compared as a mounted tree, not byte for byte: littlefs-python's layout
    # follows the host's directory iteration order, which differs between
    # machines (the CI runner packed different bytes for the same files).
    gen = _generator()
    committed = _tree(_unsparse((FIXTURES / "sysbin_flashimg.lfsimg").read_bytes()))
    packed = _tree(gen.pack_image())
    assert committed[0] == packed[0] == DISK_VERSION_2_1
    assert committed[1] == packed[1]
    assert committed[1], "the fixture image holds no file"


def test_flashimg_writes_disk_version_2_1(tmp_path):
    (tmp_path / "f").write_bytes(b"x")
    lfs = flashimg._pack(tmp_path, 16 * 4096)
    assert lfs.fs_stat().disk_version == DISK_VERSION_2_1
    assert lfs.fs_stat().name_max == 255


def test_kernel_geometry_reads_what_flashimg_writes():
    assert _kernel_constant("DUNEOS_LFS_BLOCK_SIZE") == flashimg._LFS_BLOCK_SIZE
    assert flashimg._LFS_READ_SIZE % _kernel_constant("DUNEOS_LFS_READ_SIZE") == 0
    assert flashimg._LFS_PROG_SIZE % _kernel_constant("DUNEOS_LFS_PROG_SIZE") == 0
    assert _kernel_constant("DUNEOS_LFS_CACHE_SIZE") % _kernel_constant("DUNEOS_LFS_PROG_SIZE") == 0
