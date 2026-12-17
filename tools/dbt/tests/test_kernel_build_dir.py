"""DBT-BUILDDIR-01 — one kernel build directory per board.

The layout helper, the gitignore coverage, the raw-idf.py guard in
CMakeLists.txt and the CI directories that must agree with the helper. Tracked
files are read through git's index, never the working tree.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builddir, constants  # noqa: E402


def _tracked(path: str) -> str:
    return subprocess.run(["git", "show", f":{path}"], cwd=REPO_ROOT, check=True,
                          capture_output=True, text=True, encoding="utf-8").stdout


@pytest.fixture
def root(tmp_path, monkeypatch):
    monkeypatch.setattr(constants, "DUNEOS_ROOT", tmp_path)
    return tmp_path


def test_kernel_build_dir_is_one_directory_per_board(root):
    assert builddir.kernel_build_dir("m5stack-cardputer") == root / "build-m5stack-cardputer"


def test_a_variant_never_collides_with_another_boards_directory(root):
    boards = [p.parent.name for p in (REPO_ROOT / "boards").glob("*/board.yaml")]
    assert "esp32s3-qemu" in boards and "esp32s3-qemu-psram" in boards
    base = {b: builddir.kernel_build_dir(b) for b in boards}
    for b in boards:
        variant = builddir.kernel_build_dir(b, "psram-exec")
        assert variant != base[b]
        assert variant not in base.values()
    assert (builddir.kernel_build_dir("esp32s3-qemu", "psram")
            != builddir.kernel_build_dir("esp32s3-qemu-psram"))


def test_kernel_sdkconfig_lives_in_the_build_directory(root):
    for variant in (None, "psram-exec"):
        assert (builddir.kernel_sdkconfig("m5stack-cardputer", variant)
                == builddir.kernel_build_dir("m5stack-cardputer", variant) / "sdkconfig")


@pytest.mark.parametrize("path", [
    "build-m5stack-cardputer/sdkconfig",
    "build-lilygo-t-embed-cc1101/duneos.bin",
    "build-m5stack-cardputer.psram-exec/sdkconfig",
])
def test_gitignore_covers_the_per_board_layout(path):
    res = subprocess.run(["git", "check-ignore", "-q", "--no-index", path],
                         cwd=REPO_ROOT)
    assert res.returncode == 0, f"{path} is not ignored"


def test_cmake_keeps_the_raw_idf_py_board_stamp_guard():
    root = _tracked("CMakeLists.txt")
    assert "duneos_last_board.stamp" in root
    assert "CMAKE_CURRENT_BINARY_DIR" in root
    text = _tracked("platform/esp_idf/setup.cmake")
    fatal = re.search(r"if\(DUNEOS_BOARD_SWITCHED\)\s*message\(FATAL_ERROR(.*?)\)\s*endif", text, re.S)
    assert fatal, "the board-change FATAL_ERROR is gone"
    assert "dbt flash kernel" in fatal.group(1)


def test_ci_directories_follow_the_build_board_pattern(root):
    ci = _tracked(".github/workflows/ci.yml")
    assert "dbt.py flash kernel --build-only" in ci
    dirs = re.findall(r"--build-dir (\S+ \S+ \S+)", ci)
    builds = re.findall(r"BUILD=(\S+ \S+ \S+)", ci)
    assert dirs and builds
    for value in dirs + builds:
        assert value == "build-${{ matrix.board }}"
        assert (builddir.kernel_build_dir("esp32s3-qemu").name
                == value.replace("${{ matrix.board }}", "esp32s3-qemu"))
