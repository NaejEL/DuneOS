"""NET-LWIP-01 P2/P3 and VFS-NATIVE-01 S3 (AC16): lwIP is reached from a short list.

Option A of the lwIP decision (ADR 013 addendum) keeps ESP-IDF's lwIP behind a
seam, so that changing stacks later is local. The seam is this list:

* P2 — only the allow-listed files include a `lwip/` header;
* P3 — nothing under `kernel/` names an ESP-IDF lwIP port identifier
  (`lwip_default_hooks`, `esp_netif`, `CONFIG_LWIP_`, `sockets_ext`, `vfs_lwip`);
* S3 — nothing under `kernel/` names lwIP's esp_vfs registration, and the socket
  bridge is the one file that calls lwIP's socket functions.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import fnmatch
import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

SCAN_ROOTS = ("kernel/", "arch/", "libdune/", "sdk/", "platform/")
SOURCE_SUFFIXES = (".c", ".h", ".cpp", ".hpp")

# P2. A glob names a family that may not exist yet (the Ethernet netif file of
# NET-ETH-01).
LWIP_INCLUDERS = (
    "kernel/duneos_kernel/src/drivers/net/wifi_netif.c",
    "kernel/duneos_kernel/src/drivers/net/*_netif.c",
    "kernel/duneos_kernel/src/drivers/net/netdev.c",
    "kernel/duneos_kernel/src/vfs/vfs_socket.c",
    "kernel/duneos_kernel/include/duneos/vfs_socket.h",
    "kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c",
    "kernel/duneos_kernel/src/symbols.c",
    # lwIP's operating system layer over the OSAL, and what stands between lwIP and its sockets.
    "kernel/duneos_kernel/src/drivers/net/lwip_*.c",
    "arch/*/hal/hal_lwip*.c",
    "arch/*/hal/lwip_start*.c",
)

# `\bdhcps_` and not `dhcps_`: the seam's own names (`hal_lwip_dhcps_start`) are the
# kernel's way to reach the server and carry the substring.
P3_IDENTIFIERS = re.compile(
    r"lwip_default_hooks|esp_netif|CONFIG_LWIP_|sockets_ext|vfs_lwip|\bdhcps_|dhcpserver")
DHCPSERVER_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]dhcpserver/', re.M)
S3_IDENTIFIERS = re.compile(
    r"vfs_lwip|esp_vfs_lwip_sockets_register|esp_vfs_register_fd_range")
LWIP_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]lwip/', re.M)

# The lwIP socket-layer calls that move bytes or state of a socket fd.
SOCKET_CALLS = re.compile(
    r"\blwip_(?:socket|accept|bind|listen|connect|send|recv|sendto|recvfrom|"
    r"setsockopt|getsockopt|shutdown|close|read|write|fcntl|ioctl|poll|select|"
    r"getsockname|getpeername|sendmsg|recvmsg|getaddrinfo|freeaddrinfo)\s*\(")
SOCKET_BRIDGE = "kernel/duneos_kernel/src/vfs/vfs_socket.c"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked() -> list[str]:
    return [p for p in _git("ls-files").splitlines() if p]


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def _strip_cmake(text: str) -> str:
    return re.sub(r"#[^\n]*", "", text)


def _code(path: str, text: str) -> str:
    if path.endswith(SOURCE_SUFFIXES):
        return _strip_c(text)
    return _strip_cmake(text)


def _matches(path: str, patterns) -> bool:
    return any(fnmatch.fnmatchcase(path, p) for p in patterns)


def lwip_include_violations(files: dict[str, str]) -> list[str]:
    bad = []
    for path, text in files.items():
        if not path.startswith(SCAN_ROOTS) or not path.endswith(SOURCE_SUFFIXES):
            continue
        if _matches(path, LWIP_INCLUDERS):
            continue
        if LWIP_INCLUDE.search(_strip_c(text)):
            bad.append(path)
    return bad


def identifier_violations(files: dict[str, str], pattern: re.Pattern,
                          exempt=()) -> list[str]:
    bad = []
    for path, text in files.items():
        if not path.startswith("kernel/") or path in exempt:
            continue
        if not (path.endswith(SOURCE_SUFFIXES) or path.endswith("CMakeLists.txt")
                or path.endswith(".cmake")):
            continue
        if pattern.search(_code(path, text)):
            bad.append(path)
    return bad


def socket_call_violations(files: dict[str, str]) -> list[str]:
    return [path for path, text in files.items()
            if path.startswith("kernel/") and path.endswith(SOURCE_SUFFIXES)
            and path != SOCKET_BRIDGE and SOCKET_CALLS.search(_strip_c(text))]


@pytest.fixture(scope="module")
def tree() -> dict[str, str]:
    files = {}
    for path in _tracked():
        if path.startswith(SCAN_ROOTS) and path.endswith(
                SOURCE_SUFFIXES + (".cmake", "CMakeLists.txt")):
            files[path] = _git("show", f":{path}")
    return files


def test_the_scan_is_not_vacuous(tree):
    """LEG-38: a scan that matched nothing would be green on any tree."""
    assert any(p.endswith("wifi_netif.c") for p in tree)
    assert any(LWIP_INCLUDE.search(_strip_c(t)) for t in tree.values())
    assert SOCKET_BRIDGE in tree
    assert SOCKET_CALLS.search(_strip_c(tree[SOCKET_BRIDGE]))


def test_only_the_allow_list_includes_lwip(tree):
    assert lwip_include_violations(tree) == []


def test_no_idf_lwip_port_identifier_in_the_kernel(tree):
    assert identifier_violations(tree, P3_IDENTIFIERS) == []


def test_lwips_esp_vfs_registration_is_named_nowhere_in_the_kernel(tree):
    """AC16: the file that called it is not in the image."""
    assert identifier_violations(tree, S3_IDENTIFIERS) == []


def test_the_socket_bridge_is_the_one_caller_of_the_lwip_socket_calls(tree):
    assert socket_call_violations(tree) == []


def test_lwip_runs_on_the_osal_and_not_on_the_sdks_port():
    """ESP-IDF's sys_arch.c calls FreeRTOS, and its sys_init() registers the sockets with esp_vfs:
    it leaves the library, and what replaces it knows no RTOS."""
    cmake = _strip_cmake(_git("show", ":platform/esp_idf/duneos_entry/CMakeLists.txt"))
    assert re.search(r"list\(FILTER \w+ EXCLUDE REGEX \"port/freertos/sys_arch", cmake)
    assert re.search(r"target_include_directories\(\$\{duneos_lwip_lib\} BEFORE PUBLIC\s+"
                     r'"[^"]+/include/duneos/backend/lwip"', cmake)
    for path in ("kernel/duneos_kernel/src/drivers/net/lwip_sys_arch.c",
                 "kernel/duneos_kernel/include/duneos/backend/lwip/arch/sys_arch.h"):
        code = _strip_c(_git("show", f":{path}"))
        includes = set(re.findall(r'#\s*include\s*[<"]([^>"]+)', code))
        assert includes <= {"lwip/opt.h", "lwip/err.h", "lwip/sys.h", "lwip/priv/api_msg.h", "duneos/osal.h",
                            "stdbool.h", "string.h"}
        assert not S3_IDENTIFIERS.search(code)


# ---- the scans themselves fail on a crafted tree --------------------------------

def test_a_stray_lwip_include_is_caught():
    files = {"kernel/duneos_kernel/src/foo.c": '#include "lwip/sockets.h"\n',
             "arch/xtensa_esp32s3/hal/hal_x.c": "#include <lwip/netif.h>\n",
             "sdk/net/x.c": "#  include \"lwip/inet.h\"\n"}
    assert sorted(lwip_include_violations(files)) == sorted(files)


def test_the_registers_userspace_face_is_not_an_includer():
    """NET-CORE-01: netdev.c owns lwIP's netif; netdev_ioctl.c is registry code with no lwIP in it."""
    files = {"kernel/duneos_kernel/src/drivers/net/netdev.c": '#include "lwip/netif.h"\n',
             "kernel/duneos_kernel/src/drivers/net/netdev_ioctl.c": '#include "lwip/netif.h"\n'}
    assert lwip_include_violations(files) == ["kernel/duneos_kernel/src/drivers/net/netdev_ioctl.c"]


def test_an_allowed_or_commented_include_is_not_flagged():
    files = {"kernel/duneos_kernel/src/vfs/vfs_socket.c": '#include "lwip/api.h"\n',
             "arch/xtensa_esp32s3/hal/hal_lwip_stack.c": '#include "lwip/tcpip.h"\n',
             "kernel/duneos_kernel/src/foo.c": '/* #include "lwip/sockets.h" */\n'
                                               '// #include "lwip/x.h"\n'}
    assert lwip_include_violations(files) == []


def dhcpserver_include_violations(files: dict[str, str]) -> list[str]:
    return [path for path, text in files.items()
            if path.endswith(SOURCE_SUFFIXES)
            and not fnmatch.fnmatchcase(path, "arch/*/hal/*.c")
            and DHCPSERVER_INCLUDE.search(_strip_c(text))]


def test_only_the_arch_hal_includes_the_dhcp_server(tree):
    assert any(DHCPSERVER_INCLUDE.search(_strip_c(t)) for t in tree.values())
    assert dhcpserver_include_violations(tree) == []


def test_a_stray_dhcpserver_include_is_caught():
    files = {"kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.c": '#include "dhcpserver/dhcpserver.h"\n',
             "arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c": '#include "dhcpserver/dhcpserver.h"\n'}
    assert dhcpserver_include_violations(files) == [
        "kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.c"]


def test_the_dhcp_seam_names_are_not_the_forbidden_identifiers():
    files = {"kernel/duneos_kernel/include/duneos/hal_lwip.h":
             "int hal_lwip_dhcps_start(void *netif);\n"}
    assert identifier_violations(files, P3_IDENTIFIERS) == []


@pytest.mark.parametrize("ident", ["lwip_default_hooks.h", "esp_netif_init", "CONFIG_LWIP_MAX_SOCKETS",
                                   "sockets_ext", "vfs_lwip", "dhcps_new", "dhcpserver"])
def test_each_p3_identifier_is_caught_outside_comments(ident):
    files = {"kernel/duneos_kernel/src/x.c": f"int a = {ident};\n"}
    assert identifier_violations(files, P3_IDENTIFIERS) == list(files)
    files = {"kernel/duneos_kernel/src/x.c": f"/* {ident} */\n// {ident}\n"}
    assert identifier_violations(files, P3_IDENTIFIERS) == []


@pytest.mark.parametrize("ident", ["esp_vfs_lwip_sockets_register",
                                   "esp_vfs_register_fd_range", "vfs_lwip"])
def test_each_s3_identifier_is_caught_in_c_and_in_cmake(ident):
    files = {"kernel/a.c": f"{ident}();\n",
             "kernel/duneos_kernel/CMakeLists.txt": f'"-Wl,--wrap={ident}"\n'}
    assert sorted(identifier_violations(files, S3_IDENTIFIERS)) == sorted(files)
    files = {"kernel/duneos_kernel/CMakeLists.txt": f"# {ident}\n"}
    assert identifier_violations(files, S3_IDENTIFIERS) == []


def test_a_second_caller_of_a_socket_call_is_caught():
    files = {SOCKET_BRIDGE: "lwip_read(h, b, n);\n",
             "kernel/duneos_kernel/src/symbols.c": "int r = lwip_recv(s, b, n, 0);\n",
             "kernel/duneos_kernel/src/net.c": "lwip_ntohs(a);\n"}
    assert socket_call_violations(files) == ["kernel/duneos_kernel/src/symbols.c"]


@pytest.mark.parametrize("call", ["lwip_getsockname", "lwip_getpeername", "lwip_sendmsg",
                                  "lwip_recvmsg", "lwip_getaddrinfo", "lwip_freeaddrinfo"])
def test_the_posix_06_socket_calls_are_the_bridges_alone(call):
    files = {SOCKET_BRIDGE: f"{call}(h, a, b);\n",
             "kernel/duneos_kernel/src/symbols.c": f"{call}(h, a, b);\n"}
    assert socket_call_violations(files) == ["kernel/duneos_kernel/src/symbols.c"]
