"""ESP-IDF's virtual file system stays out of the kernel (ADR 062), with FatFs and the log.

Files, devices, sockets and the console are backends of `duneos_vfs`. Nothing of DuneOS calls
`esp_vfs`, and `CONFIG_VFS_SUPPORT_IO=n` keeps ESP-IDF's own console files out. lwIP's one
registration is wrapped to nothing in `arch/`: the word boundary of the pattern does not match
inside `__wrap_esp_vfs_lwip_sockets_register`. A component that brought one of them back would
bring FreeRTOS calls with it.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

SCAN_ROOTS = ("kernel/", "arch/", "platform/", "libdune/", "sdk/", "apps/", "lib/")
SOURCE_SUFFIXES = (".c", ".h", ".cpp", ".hpp")

ESP_VFS_NAME = re.compile(r"\besp_vfs_\w+|\besp_vfs\w*\.h|\besp_littlefs\w*\.h|"
                          r"\bvfs_register\w*|\besp_littlefs_\w+")
VFS_POSIX = "kernel/duneos_kernel/src/vfs/vfs_posix.c"
CONSOLE = "platform/esp_idf/duneos_entry/console_dev.c"
SDKCONFIG_DEFAULTS = "sdkconfig.defaults"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def violations(files: dict[str, str]) -> list[str]:
    bad = []
    for path, text in files.items():
        if ESP_VFS_NAME.search(_strip_c(text)):
            bad.append(path)
    return sorted(bad)


@pytest.fixture(scope="module")
def tree() -> dict[str, str]:
    files = {}
    for path in _git("ls-files").splitlines():
        if path.startswith(SCAN_ROOTS) and path.endswith(SOURCE_SUFFIXES):
            files[path] = _git("show", f":{path}")
    return files


def test_the_scan_is_not_vacuous(tree):
    """LEG-38: a scan that matched nothing would be green on any tree."""
    assert VFS_POSIX in tree
    assert any(p.startswith("arch/") for p in tree)
    assert CONSOLE in tree
    glue = "arch/xtensa_esp32s3/hal/hal_lwip_glue.c"
    assert "__wrap_esp_vfs_lwip_sockets_register" in tree[glue], \
        "the wrap that replaces lwIP's registration moved: re-read this test's pattern"


def test_the_pattern_catches_what_it_is_for():
    for sample in ["esp_vfs_register_fs(a, b, 0, 0);", "#include <esp_vfs.h>",
                   '#include "esp_vfs_fat.h"', "#include <esp_littlefs.h>",
                   "esp_vfs_fat_sdspi_mount(0);", "esp_vfs_littlefs_register(&c);",
                   "esp_vfs_register_fd_range(1, 2, 3);"]:
        assert violations({"kernel/x.c": sample}) == ["kernel/x.c"], sample
    for sample in ['/* esp_vfs_register_fs */', '// esp_vfs.h',
                   'const char *n = "esp_vfs console";']:
        assert violations({"kernel/x.c": sample}) == [], sample


def test_nothing_registers_with_esp_vfs_outside_the_allow_list(tree):
    assert violations(tree) == []


def test_esp_idfs_own_files_are_off():
    defaults = _git("show", f":{SDKCONFIG_DEFAULTS}")
    assert re.search(r"^CONFIG_VFS_SUPPORT_IO=n$", defaults, re.M)
    assert not re.search(r"^CONFIG_(?:VFS_(?!SUPPORT_IO=n)|FATFS_)", defaults, re.M)


def test_the_kernel_requires_neither_vfs_nor_fatfs():
    cmake = re.sub(r"#[^\n]*", "", _git("show", ":kernel/duneos_kernel/CMakeLists.txt"))
    requires = " ".join(re.findall(r"DUNEOS_KERNEL_REQUIRES\s([^)]*)\)", cmake)).split()
    assert "lwip" in requires
    assert not {"vfs", "fatfs", "log", "esp_driver_uart"} & set(requires)


def test_the_log_component_is_ours():
    cmake = _git("show", ":platform/esp_idf/log/CMakeLists.txt")
    assert '"idf_log.c" "log_line.c"' in cmake
    code = _strip_c(_git("show", ":platform/esp_idf/log/idf_log.c") + _git("show", ":platform/esp_idf/log/log_line.c"))
    assert not re.search(r"freertos/|xSemaphore|xTask|malloc", code)
