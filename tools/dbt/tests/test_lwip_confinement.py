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

SCAN_ROOTS = ("kernel/", "arch/", "libdune/", "sdk/", "main/")
SOURCE_SUFFIXES = (".c", ".h", ".cpp", ".hpp")

# P2. A glob names a family that does not exist yet (the Ethernet netif file of
# NET-ETH-01, an arch file holding the stack start OSAL-04 moves out of drv_wifi.c).
LWIP_INCLUDERS = (
    "kernel/duneos_kernel/src/drivers/net/wifi_netif.c",
    "kernel/duneos_kernel/src/drivers/net/*_netif.c",
    "kernel/duneos_kernel/src/vfs/vfs_socket.c",
    "kernel/duneos_kernel/include/duneos/vfs_socket.h",
    "kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c",
    "kernel/duneos_kernel/src/symbols.c",
    "arch/*/hal/hal_lwip*.c",
)

# Not yet moved: drv_wifi.c still starts the stack itself (`lwip_start`) and holds
# the two ESP-IDF identifiers. SPEC-osal-04 moves it behind arch/; until that
# merges, the file is exempt from P2 and P3, and from nothing else. Delete the
# entry then: the scans below stay green without it.
OSAL_04_PENDING = ("kernel/duneos_kernel/src/drivers/net/drv_wifi.c",)

P3_IDENTIFIERS = re.compile(
    r"lwip_default_hooks|esp_netif|CONFIG_LWIP_|sockets_ext|vfs_lwip")
S3_IDENTIFIERS = re.compile(
    r"vfs_lwip|esp_vfs_lwip_sockets_register|esp_vfs_register_fd_range")
LWIP_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]lwip/', re.M)

# The lwIP socket-layer calls that move bytes or state of a socket fd.
SOCKET_CALLS = re.compile(
    r"\blwip_(?:socket|accept|bind|listen|connect|send|recv|sendto|recvfrom|"
    r"setsockopt|getsockopt|shutdown|close|read|write|fcntl|ioctl|poll|select)\s*\(")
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
        if _matches(path, LWIP_INCLUDERS) or path in OSAL_04_PENDING:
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
    assert identifier_violations(tree, P3_IDENTIFIERS, OSAL_04_PENDING) == []


def test_the_exemption_is_only_for_the_file_that_needs_it(tree):
    """A path in OSAL_04_PENDING that does not exist is a stale entry."""
    for path in OSAL_04_PENDING:
        assert path in tree, f"{path} is gone: drop it from OSAL_04_PENDING"


def test_lwips_esp_vfs_registration_is_named_nowhere_in_the_kernel(tree):
    """AC16: neutralised in arch/, by a link-time wrap the kernel only forwards."""
    assert identifier_violations(tree, S3_IDENTIFIERS) == []


def test_the_socket_bridge_is_the_one_caller_of_the_lwip_socket_calls(tree):
    assert socket_call_violations(tree) == []


def test_the_registration_is_wrapped_in_arch_and_forwarded_by_the_kernel():
    glue = _git("show", ":arch/xtensa_esp32s3/hal/hal_lwip_glue.c")
    assert re.search(r"void\s+__wrap_esp_vfs_lwip_sockets_register\s*\(\s*void\s*\)",
                     _strip_c(glue))
    arch = _strip_cmake(_git("show", ":arch/xtensa_esp32s3/arch.cmake"))
    assert "hal/hal_lwip_glue.c" in arch
    assert re.search(r"DUNEOS_ARCH_LINK_WRAPS\s+esp_vfs_lwip_sockets_register", arch)
    kernel = _strip_cmake(_git("show", ":kernel/duneos_kernel/CMakeLists.txt"))
    assert re.search(r"foreach\(_sym \$\{DUNEOS_ARCH_LINK_WRAPS\}\)\s*"
                     r"target_link_libraries\(\$\{COMPONENT_LIB\} INTERFACE "
                     r'"-Wl,--wrap=\$\{_sym\}"\)', kernel)


# ---- the scans themselves fail on a crafted tree --------------------------------

def test_a_stray_lwip_include_is_caught():
    files = {"kernel/duneos_kernel/src/foo.c": '#include "lwip/sockets.h"\n',
             "arch/xtensa_esp32s3/hal/hal_x.c": "#include <lwip/netif.h>\n",
             "sdk/net/x.c": "#  include \"lwip/inet.h\"\n"}
    assert sorted(lwip_include_violations(files)) == sorted(files)


def test_an_allowed_or_commented_include_is_not_flagged():
    files = {"kernel/duneos_kernel/src/vfs/vfs_socket.c": '#include "lwip/api.h"\n',
             "arch/xtensa_esp32s3/hal/hal_lwip_stack.c": '#include "lwip/tcpip.h"\n',
             "kernel/duneos_kernel/src/foo.c": '/* #include "lwip/sockets.h" */\n'
                                               '// #include "lwip/x.h"\n'}
    assert lwip_include_violations(files) == []


@pytest.mark.parametrize("ident", ["lwip_default_hooks.h", "esp_netif_init", "CONFIG_LWIP_MAX_SOCKETS",
                                   "sockets_ext", "vfs_lwip"])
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
             "kernel/duneos_kernel/src/net.c": "lwip_getaddrinfo(a, b, c, d);\n"}
    assert socket_call_violations(files) == ["kernel/duneos_kernel/src/symbols.c"]
