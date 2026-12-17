"""VFS-NATIVE-01 S5 (AC26): esp_vfs is reached from a short list, and nothing registers with it.

After S5 the file systems, /dev, /tmp and sockets are native backends of
`duneos_vfs`. What is left of ESP-IDF's VFS is its console devices, which
`vfs/vfs_esp.c` reaches through `--wrap`ped libc names (never an `esp_vfs*.h`
include), and the one registration lwIP makes that `arch/` wraps to nothing.
This fails when a new `esp_vfs_register*` call, an `esp_vfs*.h` / `esp_littlefs.h`
include, or an `esp_vfs_fat_*` / `esp_vfs_littlefs_*` call appears in kernel, arch,
main, libdune or sdk code: the slot count in `sdkconfig.defaults` was derived from
that list, and a registration the table cannot hold aborts the boot.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

SCAN_ROOTS = ("kernel/", "arch/", "main/", "libdune/", "sdk/", "apps/", "lib/")
SOURCE_SUFFIXES = (".c", ".h", ".cpp", ".hpp")

# The only file allowed to name an esp_vfs entry point: it defines the link-time
# replacement of lwIP's registration (see hal_lwip_glue.c and test_lwip_confinement).
ALLOWED = {"arch/xtensa_esp32s3/hal/hal_lwip_glue.c"}

ESP_VFS_NAME = re.compile(r"\besp_vfs_\w+|\besp_vfs\w*\.h|\besp_littlefs\w*\.h|"
                          r"\bvfs_register\w*|\besp_littlefs_\w+")
VFS_POSIX = "kernel/duneos_kernel/src/vfs/vfs_posix.c"
SDKCONFIG_DEFAULTS = "sdkconfig.defaults"

# What ESP-IDF registers by itself: nullfs and /dev/console, plus one console
# device on every bench board (3, read from their ELFs), plus one more on a board whose
# console is usb_jtag or cdc and still has a secondary (4).
MEASURED_FLOOR = 3
CEILING = 4


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def _strip_strings(text: str) -> str:
    return re.sub(r'"(?:\\.|[^"\\\n])*"', '""', text)


def violations(files: dict[str, str]) -> list[str]:
    bad = []
    for path, text in files.items():
        if path in ALLOWED:
            continue
        if ESP_VFS_NAME.search(_strip_strings(_strip_c(text))):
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
    for allowed in ALLOWED:
        assert ESP_VFS_NAME.search(_strip_c(tree[allowed])), \
            f"{allowed} no longer names an esp_vfs entry point: drop it from ALLOWED"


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


def test_vfs_max_count_is_the_measured_residual_need():
    defaults = _git("show", f":{SDKCONFIG_DEFAULTS}")
    m = re.search(r"^CONFIG_VFS_MAX_COUNT=(\d+)$", defaults, re.M)
    assert m, "sdkconfig.defaults sets no CONFIG_VFS_MAX_COUNT"
    count = int(m.group(1))
    assert MEASURED_FLOOR <= count <= CEILING, (
        f"CONFIG_VFS_MAX_COUNT={count}: below {MEASURED_FLOOR} a bench board aborts at "
        f"boot, above {CEILING} it holds slots nothing registers. Re-measure, then "
        "update this test and the comment in sdkconfig.defaults together.")
