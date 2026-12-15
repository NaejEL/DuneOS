"""SETTINGS-05: the SD card administration must never take the SPI bus away.

On the T-Embed the SD mount owns SPI2's init and the display and the CC1101 only
attach to it; freeing the bus on an eject would black the screen out. Reads
`vfs.c`, the Settings manifest, `abi.h` and `symbols.c` from the git index
(LEG-38), strips comments, and asks that:

- the eject, remount and format paths contain no `spi_bus_free`;
- the file still holds exactly its two calls, each under `#if !DUNEOS_SD_BUS_SHARED`;
- Settings declares FS_WRITE, which `/dev/sdctl` asks for at call time;
- the ABI did not move, and no export row was added for the node.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
VFS_C = "kernel/duneos_kernel/src/vfs.c"
ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"
SYMBOLS_C = "kernel/duneos_kernel/src/symbols.c"
SETTINGS_YAML = "apps/user/settings/duneos.yaml"

FS_WRITE = 64
ADMIN_FUNCTIONS = (
    "duneos_vfs_sd_eject",
    "duneos_vfs_sd_remount",
    "duneos_vfs_sd_format",
    "sd_unmount_locked",
    "sd_forget_card",
    "sd_mount_card",
)


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text,
                  flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def function_body(src, name):
    m = re.search(r"^[A-Za-z_][\w \*]*\b" + re.escape(name) + r"\([^)]*\)\n\{\n(.*?)\n\}\n",
                  src, flags=re.S | re.M)
    assert m, f"{name}() not found in {VFS_C}"
    return m.group(1)


def test_admin_paths_do_not_free_the_bus():
    src = strip_comments(blob(VFS_C))
    for name in ADMIN_FUNCTIONS:
        assert "spi_bus_free" not in function_body(src, name), name


def test_gate_is_red_on_a_freeing_path():
    src = strip_comments(blob(VFS_C)).replace(
        "int duneos_vfs_sd_eject(void)\n{\n",
        "int duneos_vfs_sd_eject(void)\n{\n    spi_bus_free(DUNEOS_SD_SPI_HOST);\n", 1)
    assert "spi_bus_free" in function_body(src, "duneos_vfs_sd_eject")


def test_vfs_keeps_exactly_its_two_bus_frees():
    src = strip_comments(blob(VFS_C))
    lines = src.split("\n")
    calls = [i for i, line in enumerate(lines) if "spi_bus_free(" in line]
    assert len(calls) == 2, calls
    for i in calls:
        guard = next(line.strip() for line in reversed(lines[:i])
                     if line.lstrip().startswith(("#if", "#else", "#endif")))
        assert guard == "#if !DUNEOS_SD_BUS_SHARED", (i, guard)


def test_remount_does_not_redo_the_sibling_chip_selects():
    src = strip_comments(blob(VFS_C))
    body = function_body(src, "sd_mount_sequence")
    start = body.index("DUNEOS_SD_SIBLING_CS_PINS")
    assert "if (boot)" in body[:start]


def test_settings_manifest_declares_fs_write():
    text = blob(SETTINGS_YAML)
    m = re.search(r"^permissions:\s*(\d+)", text, flags=re.M)
    assert m, "no permissions: in the Settings manifest"
    assert int(m.group(1)) & FS_WRITE


def test_the_abi_did_not_move():
    abi = blob(ABI_H)
    assert re.search(r"#define\s+DUNEOS_ABI_VERSION\s+5\b", abi)
    assert re.search(r'DUNEOS_VERSION_STRING\s+"0\.5\.0"', abi)


def test_the_node_adds_no_export():
    symbols = blob(SYMBOLS_C)
    assert not re.search(r'SYM(_P)?\(\s*"[^"]*sd(ctl|_admin|_eject)', symbols)
    assert "sdctl" not in symbols
