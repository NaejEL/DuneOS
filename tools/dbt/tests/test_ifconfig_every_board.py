"""NET-FIX-01 - `ifconfig` loads on every board.

The loader refuses an image that imports a name the board's table lacks, and
`dbt build` runs the same check. `ifconfig` used to import `socket`, exported
only where the WiFi driver is built, so it could not load on the other boards.
Everything is read from the git index (LEG-38): the board list, each board.yaml,
symbols.c and the app source.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import symcheck  # noqa: E402

# The names of ifconfig.c / ifconfig_fmt.c that reach the kernel; the libc string
# and format functions it calls are in the table on every board too.
KERNEL_IMPORTS = ("socket", "close", "ioctl", "open", "write", "getifaddrs",
                  "freeifaddrs", "duneos_wifi_get_info", "duneos_eth_get_info")
LIBC_IMPORTS = ("memset", "memcpy", "strlen", "strncpy", "strncmp", "strcmp",
                "snprintf", "vsnprintf")
# Imported by the built app through libdune and the app libc, not called in its own source.
LINKED_IMPORTS = ("atoi", "strchr")
SOURCES = ("apps/system/bin/ifconfig/ifconfig.c", "apps/system/bin/ifconfig/ifconfig_fmt.c")


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def indexed(path):
    return git("show", f":{path}")


def boards():
    return sorted(git("ls-files", "boards/*/board.yaml").split())


def configs_of(board_yaml):
    cfg = yaml.safe_load(indexed(board_yaml)) or {}
    return symcheck.board_configs(cfg.get("board", {}))


def test_the_fixed_import_list_covers_the_source():
    text = "".join(indexed(p) for p in SOURCES)
    for name in KERNEL_IMPORTS + LIBC_IMPORTS:
        assert re.search(rf"\b{name}\s*\(", text), f"{name} is not called by ifconfig any more"
    libc_called = set(re.findall(r"\b((?:str|mem|ato)[a-z]*|v?s?n?printf)\s*\(", text))
    assert libc_called <= set(LIBC_IMPORTS + LINKED_IMPORTS), \
        libc_called - set(LIBC_IMPORTS + LINKED_IMPORTS)
    called = set(re.findall(r"\b(socket|getifaddrs|freeifaddrs|duneos_\w+_get_info|ioctl)\s*\(", text))
    assert called <= set(KERNEL_IMPORTS), called - set(KERNEL_IMPORTS)


def test_there_are_boards_to_check():
    assert len(boards()) >= 8


@pytest.mark.parametrize("board_yaml", boards())
def test_every_name_ifconfig_imports_is_exported(board_yaml):
    exported = symcheck.exported_names(indexed(symcheck.SYMBOLS_C), configs_of(board_yaml))
    missing = [n for n in KERNEL_IMPORTS + LIBC_IMPORTS + LINKED_IMPORTS if n not in exported]
    assert not missing, f"{board_yaml}: ifconfig imports {missing}, not in its table"


def test_the_gate_catches_socket_behind_the_wifi_guard():
    guarded = ('#ifdef CONFIG_DUNEOS_DRV_WIFI\n'
               '    SYM_P("socket", duneos_socket, DUNEOS_PERM_NET),\n'
               '#endif\n')
    assert "socket" not in symcheck.exported_names(guarded, set())
    assert "socket" in symcheck.exported_names(guarded, {"CONFIG_DUNEOS_DRV_WIFI"})


def test_a_board_without_wifi_is_among_those_checked():
    bare = [b for b in boards() if "CONFIG_DUNEOS_DRV_WIFI" not in configs_of(b)]
    assert any("esp32c3-devkitc" in b for b in bare), bare
