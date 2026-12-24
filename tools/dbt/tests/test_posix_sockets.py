"""POSIX-06 - sockets: standard headers, the exports, the safe-point design.

Read from the git index (LEG-38). The behaviour is the host suites
`test_vfs_socket` and `test_libdune_net` and the board app `test_posix_sock`;
this file holds the repository-level gates.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import constants, posix_inventory as P  # noqa: E402

SYMBOLS_C = "kernel/duneos_kernel/src/symbols.c"
SOCKET_H = "kernel/duneos_kernel/include/duneos/socket.h"
ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"
KERNEL_INCLUDE = "kernel/duneos_kernel/include/"
APP_STD = "sdk/net/include/posix/"
STD_HEADERS = ("sys/socket.h", "netinet/in.h", "netinet/tcp.h", "arpa/inet.h",
               "netdb.h", "sys/uio.h")

# The socket export block as POSIX-03..05 left it: name -> (function, permission).
# POSIX-06 moves getaddrinfo and freeaddrinfo behind the kernel's own wrappers
# (the list is tracked per app) and keeps every other name, function and bit.
UNCHANGED_ROWS = {
    "socket": ("duneos_socket", "DUNEOS_PERM_NET"),
    "bind": ("duneos_sock_bind", "DUNEOS_PERM_NET"),
    "listen": ("duneos_sock_listen", "DUNEOS_PERM_NET"),
    "accept": ("duneos_accept", "DUNEOS_PERM_NET"),
    "connect": ("duneos_sock_connect", "DUNEOS_PERM_NET"),
    "send": ("duneos_sock_send", "DUNEOS_PERM_NET"),
    "recv": ("duneos_sock_recv", "DUNEOS_PERM_NET"),
    "sendto": ("duneos_sock_sendto", "DUNEOS_PERM_NET"),
    "recvfrom": ("duneos_sock_recvfrom", "DUNEOS_PERM_NET"),
    "setsockopt": ("duneos_sock_setsockopt", "DUNEOS_PERM_NET"),
    "getsockopt": ("duneos_sock_getsockopt", "DUNEOS_PERM_NET"),
    "shutdown": ("duneos_sock_shutdown", "DUNEOS_PERM_NET"),
    "inet_addr": ("ipaddr_addr", "DUNEOS_PERM_NET"),
    "inet_ntoa_r": ("ip4addr_ntoa_r", "DUNEOS_PERM_NET"),
    "inet_ntop": ("lwip_inet_ntop", "DUNEOS_PERM_NET"),
    "inet_pton": ("lwip_inet_pton", "DUNEOS_PERM_NET"),
}
NEW_ROWS = {
    "getaddrinfo": ("duneos_sock_getaddrinfo", "DUNEOS_PERM_NET"),
    "freeaddrinfo": ("duneos_sock_freeaddrinfo", "DUNEOS_PERM_NET"),
    "getsockname": ("duneos_sock_getsockname", "DUNEOS_PERM_NET"),
    "getpeername": ("duneos_sock_getpeername", "DUNEOS_PERM_NET"),
    "sendmsg": ("duneos_sock_sendmsg", "DUNEOS_PERM_NET"),
    "recvmsg": ("duneos_sock_recvmsg", "DUNEOS_PERM_NET"),
}


def blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def tracked():
    return subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files"],
                          capture_output=True, check=True, text=True).stdout.split()


def rows(text):
    return {m.group(1): (m.group(2), m.group(3)) for m in re.finditer(
        r'SYM_P\("(\w+)",\s*(\w+),\s*(\w+)\)', text)}


def strip(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


# ---- the exports ----------------------------------------------------------------

def test_the_scan_finds_the_socket_rows():
    """LEG-38: a scan of nothing would pass on any file."""
    found = rows(blob(SYMBOLS_C))
    assert found["socket"] == ("duneos_socket", "DUNEOS_PERM_NET")
    assert len(found) > 30


@pytest.mark.parametrize("name", sorted(UNCHANGED_ROWS))
def test_an_existing_socket_row_keeps_its_name_function_and_bit(name):
    assert rows(blob(SYMBOLS_C)).get(name) == UNCHANGED_ROWS[name]


@pytest.mark.parametrize("name", sorted(NEW_ROWS))
def test_the_new_socket_rows_are_net_exports_of_the_bridge(name):
    assert rows(blob(SYMBOLS_C)).get(name) == NEW_ROWS[name]


def test_the_socket_rows_stay_behind_the_network_guard():
    text = blob(SYMBOLS_C)
    block = re.search(r"#ifdef CONFIG_DUNEOS_NET\n\s*SYM_P\(\"duneos_netif_wait_ip\""
                      r".*?#endif /\* CONFIG_DUNEOS_NET \*/", text, re.S)
    assert block, "the network export block moved"
    for name in list(NEW_ROWS) + ["recv"]:
        assert f'SYM_P("{name}"' in block.group(0)


def test_socket_is_exported_on_every_build():
    text = blob(SYMBOLS_C)
    block = re.search(r"#ifdef CONFIG_DUNEOS_NET\n\s*SYM_P\(\"duneos_netif_wait_ip\""
                      r".*?#endif /\* CONFIG_DUNEOS_NET \*/", text, re.S)
    assert 'SYM_P("socket"' not in block.group(0)
    assert rows(text).get("socket") == ("duneos_socket", "DUNEOS_PERM_NET")
    assert "duneos_socket_absent(domain, type, protocol)" in text
    assert "errno = EAFNOSUPPORT" in blob("kernel/duneos_kernel/src/drivers/net/netdev_nosocket.c")
    sources = blob("kernel/duneos_kernel/sources.cmake")
    assert re.search(r"else\(\)\s*list\(APPEND DUNEOS_KERNEL_SRCS \"src/drivers/net/netdev_nosocket\.c\"\)", sources)


def test_the_two_libdune_functions_need_no_export():
    libdune = blob("libdune/src/libdune_net.c")
    assert re.search(r"\bgai_strerror\s*\(int", libdune)
    assert re.search(r"\binet_ntoa\s*\(struct in_addr", libdune)
    rows_ = rows(blob(SYMBOLS_C))
    assert "gai_strerror" not in rows_ and "inet_ntoa" not in rows_


# ---- headers ---------------------------------------------------------------------

@pytest.mark.parametrize("header", STD_HEADERS)
def test_a_standard_header_name_includes_the_one_copy(header):
    text = blob(APP_STD + header)
    assert re.search(r"#include <duneos/socket.h>", strip(text))
    assert "#pragma once" in text


def test_the_standard_names_are_on_the_app_path_and_not_the_kernels():
    assert constants.APP_STD_INCLUDE == REPO_ROOT / "sdk/net/include/posix"
    builder = blob("tools/dbt/builder.py")
    assert "-I{APP_STD_INCLUDE}" in builder
    assert "-I{APP_STD_INCLUDE}" in blob("tools/dbt/posix_inventory.py")
    files = tracked()
    for header in STD_HEADERS:
        assert KERNEL_INCLUDE + header not in files
        assert APP_STD + header in files
    for path in files:
        if path.endswith(("CMakeLists.txt", ".cmake")):
            assert "net/include/posix" not in blob(path), path


def test_the_app_header_directory_is_not_in_the_libdune_or_kernel_include_lists():
    builder = blob("tools/dbt/builder.py")
    libdune = re.search(r'includes = \[f"-I\{SDK_INCLUDE\}"\]', builder)
    assert libdune, "the libdune include list changed"


# ---- the inventory --------------------------------------------------------------

def page():
    return blob("docs/dev/posix-conformance.md")


def socket_rows():
    out = []
    for line in page().splitlines():
        cells = [c.strip() for c in line.strip("|").split(" | ")]
        if len(cells) >= 9 and cells[2] == "EXT-SOCKETS":
            out.append(cells)
    return out


def test_every_socket_row_is_declared_by_a_standard_header():
    found = socket_rows()
    assert len(found) == 31
    for cells in found:
        assert "duneos/socket.h" not in cells[8], cells[0]
        assert cells[4] in ("provided", "partial"), cells[0]
        if cells[4] == "partial":
            assert cells[8] == "only on a board with CONFIG_DUNEOS_NET", cells[0]


def test_the_socket_summary_has_no_absent_row():
    line = next(l for l in page().splitlines() if l.startswith("| EXT-SOCKETS |"))
    cells = [c.strip() for c in line.strip("|").split("|")]
    assert cells[3] == "0"


@pytest.mark.parametrize("name", ["htonl", "htons", "ntohl", "ntohs", "inet_ntoa",
                                  "gai_strerror"])
def test_the_pure_socket_names_are_provided(name):
    row = next(c for c in socket_rows() if c[0] == f"`{name}`")
    assert row[4] == "provided"


def test_the_probe_records_the_standard_header_for_every_socket_row():
    import json
    probe = json.loads(blob(P.PROBE))["interfaces"]
    catalog = [e for e in P.load_catalog(blob(P.CATALOG)) if e.level == "EXT-SOCKETS"]
    assert len(catalog) == 31
    for e in catalog:
        record = probe[e.name]
        assert record["compiles"], e.name
        assert record["declared_by"] == e.header, e.name


def test_the_profile_lists_the_new_names_and_no_via_for_sockets():
    profile = blob(P.CATALOG)
    for name in ("getsockname", "getpeername", "gai_strerror", "htonl", "htons",
                 "ntohl", "ntohs"):
        assert re.search(rf"\b{name}\b", profile), name
    assert "duneos/socket.h:" not in profile


# ---- the ABI and the record -------------------------------------------------------

def test_the_abi_paragraph_names_the_new_calls_and_the_version_holds():
    abi = blob(ABI_H)
    for name in ("getsockname", "getpeername", "sendmsg", "recvmsg"):
        assert name in abi
    assert re.search(r"#define DUNEOS_ABI_VERSION\s+[12][0-9]\b", abi)
    minor = re.search(r'DUNEOS_VERSION_STRING\s+"0\.(\d+)\.', abi)
    assert minor and int(minor.group(1)) >= 10


def test_the_docs_record_the_exports_and_the_safe_points():
    assert re.search(r"getsockname", blob("docs/dev/abi.md"))
    assert re.search(r"POSIX-06", blob("CHANGELOG.md"))
    adr62 = blob("docs/adr/062-native-vfs.md")
    assert "never makes a call that waits" in adr62 and "DUNEOS_STOP_SLICE_MS" in adr62
    adr13 = blob("docs/adr/013-network-architecture.md")
    assert "sdk/net/include/posix" in adr13
    assert "getaddrinfo" in adr13


def test_blocking_socket_calls_never_wait_inside_lwip():
    """The design (ADR 062 S3 decision 6, amended): the bridge asks lwIP without
    waiting and waits on the native queues, so no lwIP call can hold a deleted task."""
    src = strip(blob("kernel/duneos_kernel/src/vfs/vfs_socket.c"))
    assert "block_step" in src and "DUNEOS_STOP_SLICE_MS" in src
    assert "duneos_supervisor_signal_point" in src
    assert "MSG_DONTWAIT" in src
    src = re.sub(r"#define lwip_\w+\(\.\.\.\)[^\n]*", "", src)
    for call in ("lwip_recv(", "lwip_recvfrom(", "lwip_send(", "lwip_sendto(",
                 "lwip_recvmsg(", "lwip_sendmsg("):
        for m in re.finditer(re.escape(call), src):
            assert "xfer_once" in src[max(0, m.start() - 600):m.start()], call
