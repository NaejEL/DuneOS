"""VFS-NATIVE-01 S1 — every file call reaches duneos_vfs through one dispatch.

The libc syscall layer is linked to kernel/duneos_kernel/src/vfs/vfs_posix.c with
`--wrap`, and the exported fd and path symbols name duneos_* functions, never a
libc one: a row that named `lseek` or `readdir` would reach esp_vfs by its own
road and hand an app a handle it cannot use (ADR 062). The ELF itself is checked
with nm/objdump in the PR (it is gitignored: LEG-38), so this reads the sources.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

SYMBOLS_C = "kernel/duneos_kernel/src/symbols.c"
API_C = "kernel/duneos_kernel/src/api.c"
KERNEL_CMAKE = "kernel/duneos_kernel/CMakeLists.txt"
POSIX_C = "kernel/duneos_kernel/src/vfs/vfs_posix.c"
CONSOLE_POINTS_C = "kernel/duneos_kernel/src/vfs/vfs_console.c"
CONSOLE_C = "platform/esp_idf/duneos_entry/vfs_esp.c"
CONSOLE_H = "platform/esp_idf/duneos_entry/vfs_esp.h"

# AC7: the exported rows that used to name a libc function.
FD_AND_PATH_EXPORTS = ["lseek", "fstat", "fcntl", "ioctl", "readdir", "mkdir",
                       "rmdir", "unlink", "rename"]

# AC6: every libc entry point that must land in duneos_vfs.
WRAPPED = ["_open_r", "_close_r", "_read_r", "_write_r", "_lseek_r", "_fstat_r",
           "_fcntl_r", "_stat_r", "_unlink_r", "_rename_r", "mkdir", "rmdir",
           "opendir", "readdir", "closedir", "ioctl", "fsync", "select", "poll"]

SOCKET_EXPORTS = ["bind", "listen", "connect", "send", "recv", "sendto",
                  "recvfrom", "setsockopt", "getsockopt", "shutdown"]


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _text(path: str) -> str:
    return _git("show", f":{path}")


def _symbol_row(source: str, name: str) -> str | None:
    """The function a SYM/SYM_P row exports under `name`, or None."""
    m = re.search(r'SYM(?:_P)?\(\s*"%s"\s*,\s*(\w+)' % re.escape(name), source)
    return m.group(1) if m else None


def _api_member(source: str, member: str) -> str | None:
    """The function a `.member = ...` initializer of the .fs table names."""
    m = re.search(r'\.%s\s*=[^\n]*?(\w+)\s*,\s*\n' % member, source)
    return m.group(1) if m else None


def test_the_scan_finds_the_rows():
    """Guard against a vacuous suite (LEG-38)."""
    symbols = _text(SYMBOLS_C)
    api = _text(API_C)
    for name in FD_AND_PATH_EXPORTS:
        assert _symbol_row(symbols, name), f"no SYM row for {name}"
    for member in ["lseek", "fstat", "fcntl", "ioctl"]:
        assert _api_member(api, member), f"no .fs member {member}"


def test_symbol_rows_name_no_libc_function():
    symbols = _text(SYMBOLS_C)
    offenders = []
    for name in FD_AND_PATH_EXPORTS + SOCKET_EXPORTS:
        fn = _symbol_row(symbols, name)
        if fn is None or not fn.startswith("duneos_"):
            offenders.append(f'SYM("{name}") -> {fn}')
    assert not offenders, offenders


def test_api_fs_members_name_no_libc_function():
    api = _text(API_C)
    offenders = []
    for member in ["lseek", "fstat", "fcntl", "ioctl"]:
        fn = _api_member(api, member)
        if fn is None or not fn.startswith("duneos_"):
            offenders.append(f".{member} -> {fn}")
    assert not offenders, offenders


def test_api_path_wrappers_call_the_dispatch_exports():
    """api_unlink and its siblings are rows' twins: they must not call libc."""
    api = _text(API_C)
    for libc, ours in [("unlink", "duneos_unlink"), ("rename", "duneos_rename"),
                       ("mkdir", "duneos_mkdir"), ("rmdir", "duneos_rmdir"),
                       ("readdir", "duneos_readdir")]:
        assert re.search(r"(?<![\w])%s\s*\(" % ours, api), f"api.c never calls {ours}"
        assert not re.search(r"return\s+(?:\(void \*\))?%s\s*\(" % libc, api), \
            f"api.c still returns a bare {libc}()"


def test_every_libc_entry_point_is_wrapped_and_defined():
    cmake = _text(KERNEL_CMAKE)
    posix = _text(POSIX_C)
    for sym in WRAPPED:
        assert re.search(r"(?<![\w])%s(?![\w])" % re.escape(sym),
                         cmake.split("foreach(_sym", 1)[1].split("endforeach", 1)[0]), \
            f"{sym} is not in the --wrap list"
        assert re.search(r"\b__wrap_%s\s*\(" % re.escape(sym), posix), \
            f"vfs_posix.c defines no __wrap_{sym}"


def test_the_passthrough_reaches_esp_vfs_only_through_real_names():
    esp = _text(CONSOLE_C) + _text(CONSOLE_H)
    assert "esp_vfs.h" not in esp
    for sym in WRAPPED:
        if sym == "poll":
            continue
        assert re.search(r"__real_%s\b" % re.escape(sym), esp), f"no __real_{sym}"


# ---- S2 (AC12): devfs and tmpfs are native backends ---------------------------

NATIVE_BACKENDS = ["kernel/duneos_kernel/src/vfs_dev.c",
                   "kernel/duneos_kernel/src/vfs_tmp.c"]


def _code(path: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", _text(path), flags=re.S)


def test_devfs_and_tmpfs_do_not_touch_esp_vfs():
    for path in NATIVE_BACKENDS:
        code = _code(path)
        assert "esp_vfs" not in code, f"{path} still names esp_vfs"
        assert "esp_err" not in code, f"{path} still returns esp_err_t"
        assert "duneos_vfs_mount_native(" in code, f"{path} mounts nowhere"


def test_the_native_backends_wait_through_poll_not_start_select():
    dev = _code("kernel/duneos_kernel/src/vfs_dev.c")
    assert re.search(r"\.poll\s*=\s*devfs_poll", dev)
    assert not re.search(r"start_select|end_select|ESP_VFS_FLAG", dev)
    tmp = _code("kernel/duneos_kernel/src/vfs_tmp.c")
    assert re.search(r"\.poll\s*=\s*tmpfs_poll", tmp)


def test_the_console_devices_stay_reachable_below_dev():
    """devfs at /dev would swallow ESP-IDF's console paths (longest prefix)."""
    points = _text(CONSOLE_POINTS_C)
    for point in ["/dev/console", "/dev/uart", "/dev/usbserjtag",
                  "/dev/secondary", "/dev/cdcacm"]:
        assert f'"{point}"' in points, f"{point} is not mounted on the passthrough"
    assert "duneos_vfs_mount_console(" in _text(POSIX_C)
    esp = _text(CONSOLE_C)
    assert re.search(r"s_console_backend\s*=\s*\{[^}]*\.whole_path\s*=\s*true",
                     esp, re.S)


def test_the_supervisor_uses_the_native_wake_and_reap():
    sup = _code("kernel/duneos_kernel/src/supervisor.c")
    assert "duneos_vfs_task_reap(" in sup and "duneos_vfs_task_wake(" in sup
    assert "duneos_dev_select_" not in sup
    assert "dev_select.c" not in _text(KERNEL_CMAKE)
