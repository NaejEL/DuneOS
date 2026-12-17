"""VFS-NATIVE-01 S4 — the on-disk contract of the native LittleFS backend.

tests/host/test_vfs_lfs.c mounts two committed images without formatting them. One
is the sysbin image `dbt system flash` writes; this test keeps it honest: packing
the same files through flashimg._pack() must give the committed bytes, so a change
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


def test_committed_sysbin_image_is_what_flashimg_packs():
    gen = _generator()
    packed = gen.sparse(gen.pack_image())
    assert (FIXTURES / "sysbin_flashimg.lfsimg").read_bytes() == packed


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
