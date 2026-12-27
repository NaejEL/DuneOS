"""NET-CORE-02a: one lwIP start, the network layer on any link, eth0 on the registry.

Everything is read from the git index (LEG-38): the sources, Kconfig, the CMake lists, the
docs. The behaviour is the host suites' (tests/host/test_netdev_stack_start.c, test_eth_netif.c,
test_net_ethonly.c, test_drv_eth.c, test_vfs_socket.c); this file pins what a C test cannot see:
which condition builds which file, and the Linux-faithful spelling of the records.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capability_map, symcheck  # noqa: E402

KERNEL = "kernel/duneos_kernel"
NET_SOURCES = ("netdev.c", "netdev_ioctl.c", "netdev_perm.c", "netmem.c")
WIFI_SOURCES = ("drv_wifi.c", "wifi_netif.c", "wifi_ap_netif.c")
SOCKET_ROWS = ("bind", "listen", "accept", "connect", "send", "recv", "sendto", "recvfrom",
               "setsockopt", "getsockopt", "shutdown", "getaddrinfo", "freeaddrinfo",
               "getsockname", "getpeername", "sendmsg", "recvmsg", "inet_addr", "inet_ntoa_r",
               "inet_ntop", "inet_pton")


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def indexed(path):
    return git("show", f":{path}")


def cmake_blocks(text):
    """(condition, body) for each top-level `if(...) ... else() ... endif()` of sources.cmake."""
    out = []
    for m in re.finditer(r"^if\((?P<cond>[^\n]*)\)\n(?P<body>.*?)^endif\(\)", text, re.M | re.S):
        out.append((m.group("cond").strip(), m.group("body")))
    return out


def block_of(text, cond):
    for c, body in cmake_blocks(text):
        if c == cond:
            return body
    raise AssertionError(f"no if({cond}) block")


# ---- AC2: the IDF start looks before it starts ----------------------------------------------

def test_hal_lwip_start_returns_before_tcpip_init_when_a_thread_runs():
    src = indexed("arch/xtensa_esp32s3/hal/lwip_start_idf.c")
    body = src[src.index("int hal_lwip_start(void)"):]
    check = body.index("sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED)")
    assert "return 0" in body[check:check + 120]
    assert check < body.index("tcpip_init(")


def test_the_registry_serialises_its_stack_start():
    src = indexed(f"{KERNEL}/src/drivers/net/netdev.c")
    start = src[src.index("static int netdev_stack_start_impl(void)"):src.index("int netdev_loopback_register")]
    assert "s_starting" in start
    assert start.count("hal_lwip_start()") == 1


def test_the_lwip_start_hal_is_built_under_the_symbol_that_builds_netdev():
    for arch, prefix in (("arch/xtensa_esp32s3/arch.cmake", "${CMAKE_CURRENT_LIST_DIR}/hal"),
                         ("arch/riscv32/arch.cmake", "${_DUNEOS_PORTABLE_HAL}")):
        text = indexed(arch)
        net = block_of(text, "CONFIG_DUNEOS_NET")
        for name in ("lwip_start_idf.c", "hal_lwip_dhcps.c"):
            assert f"{prefix}/{name}" in net, (arch, name)
        wifi = block_of(text, "CONFIG_DUNEOS_DRV_WIFI")
        for name in ("lwip_start_idf.c", "hal_lwip_dhcps.c"):
            assert name not in wifi, (arch, name)


# ---- AC4: the any-link condition -------------------------------------------------------------

def test_kconfig_defines_one_symbol_that_is_wifi_or_ethernet():
    kconfig = indexed(f"{KERNEL}/Kconfig")
    m = re.search(r"^config DUNEOS_NET\n(?P<body>(?:[ \t]+[^\n]*\n|\n)*)", kconfig, re.M)
    assert m, "no config DUNEOS_NET"
    body = m.group("body")
    assert re.search(r"^\s*bool\s*$", body, re.M), "the symbol has no prompt: never set by hand"
    assert "default y if DUNEOS_DRV_WIFI || DUNEOS_DRV_ETH" in body
    assert len(re.findall(r"default y if DUNEOS_DRV_WIFI \|\| DUNEOS_DRV_ETH", kconfig)) == 1


def test_sources_follow_the_symbol_not_wifi():
    cmake = indexed(f"{KERNEL}/sources.cmake")
    net = block_of(cmake, "CONFIG_DUNEOS_NET")
    for name in NET_SOURCES + ("vfs_socket.c", "socket_abi_freeze.c"):
        assert f"/{name}" in net, name
    for name in WIFI_SOURCES:
        assert name not in net, name
    wifi = block_of(cmake, "CONFIG_DUNEOS_DRV_WIFI")
    for name in WIFI_SOURCES:
        assert f"/{name}" in wifi, name
    for name in NET_SOURCES + ("vfs_socket.c", "socket_abi_freeze.c"):
        assert f"/{name}" not in wifi, name
    # netdev_nosocket.c: only in the else of the any-link block, nowhere else.
    assert cmake.count("netdev_nosocket.c") == 1
    assert re.search(r"if\(CONFIG_DUNEOS_NET\).*?else\(\)\s*list\(APPEND DUNEOS_KERNEL_SRCS "
                     r'"src/drivers/net/netdev_nosocket\.c"\)', cmake, re.S)


def test_symbols_c_socket_layer_follows_the_symbol():
    text = indexed(f"{KERNEL}/src/symbols.c")
    includes = text[:text.index("#include \"duneos/net.h\"")]
    net_inc = includes[includes.index("#ifdef CONFIG_DUNEOS_NET"):]
    for header in ("lwip/sockets.h", "lwip/netdb.h", "lwip/inet.h", "duneos/vfs_socket.h"):
        assert header in net_inc.split("#endif")[0], header
    wifi_inc = includes[includes.index("#ifdef CONFIG_DUNEOS_DRV_WIFI"):].split("#endif")[0]
    assert "duneos/wifi.h" in wifi_inc and "lwip" not in wifi_inc

    with_net = symcheck.exported_names(text, {"CONFIG_DUNEOS_NET"})
    with_wifi_only = symcheck.exported_names(text, {"CONFIG_DUNEOS_DRV_WIFI"})
    nothing = symcheck.exported_names(text, set())
    for row in SOCKET_ROWS + ("duneos_netif_wait_ip",):
        assert row in with_net, row
        assert row not in with_wifi_only, row
        assert row not in nothing, row
    for row in ("duneos_wifi_init", "duneos_wifi_sta_connect", "duneos_wifi_scan",
                "duneos_wifi_ap_start", "duneos_wifi_ap_clients"):
        assert row in with_wifi_only, row
        assert row not in with_net, row
    # The socket wrappers are compiled with the layer, the nosocket answer without it.
    wrapper = text[text.index("static int duneos_socket(int domain"):]
    assert text.index("#ifdef CONFIG_DUNEOS_NET\n/* Socket creators") < text.index("static int duneos_socket(")
    assert "duneos_sock_socket" in wrapper[:200]


def test_symcheck_exports_the_network_on_an_ethernet_only_board():
    text = indexed(symcheck.SYMBOLS_C)
    wired = symcheck.board_configs({"network": [{"interface": "rmii"}], "wifi": False})
    assert "CONFIG_DUNEOS_NET" in wired and "CONFIG_DUNEOS_DRV_WIFI" not in wired
    names = symcheck.exported_names(text, wired)
    for row in ("bind", "connect", "getaddrinfo", "duneos_netif_wait_ip", "getifaddrs"):
        assert row in names, row
    assert "duneos_wifi_init" not in names

    bare = symcheck.exported_names(text, symcheck.board_configs({}))
    for row in ("bind", "connect", "getaddrinfo", "duneos_netif_wait_ip"):
        assert row not in bare, row
    assert "getifaddrs" in bare


def test_capability_map_ties_net_and_net_admin_to_the_symbol():
    for name in ("NET", "NET_ADMIN"):
        bit = next(b for b, n in capability_map.PERM_NAMES.items() if n == f"DUNEOS_PERM_{name}")
        assert capability_map.PERM_TO_CONFIG[bit] == ["CONFIG_DUNEOS_NET"], name


def test_a_net_app_passes_the_check_on_a_board_with_ethernet_alone():
    net = next(b for b, n in capability_map.PERM_NAMES.items() if n == "DUNEOS_PERM_NET")
    eth_only = ["CONFIG_DUNEOS_DRV_ETH=y"]
    assert capability_map.check_app("tcp_client", net, eth_only) == []
    assert capability_map.check_app("tcp_client", net, ["CONFIG_DUNEOS_DRV_WIFI=y"]) == []
    assert capability_map.check_app("tcp_client", net, ["CONFIG_DUNEOS_DRV_GPIO=y"]) != []


# ---- AC5: the Ethernet-only configuration ---------------------------------------------------

def test_an_ethernet_only_board_generates_eth_and_no_wifi(tmp_path):
    cfg = yaml.safe_load((REPO_ROOT / "boards/kincony-A16/board.yaml").read_text(encoding="utf-8"))
    assert cfg["board"]["wifi"] is True
    cfg["board"]["wifi"] = False
    src = tmp_path / "kincony-eth-only" / "board.yaml"
    src.parent.mkdir()
    src.write_text(yaml.safe_dump(cfg, sort_keys=False), encoding="utf-8")
    out = tmp_path / "out"
    out.mkdir()
    proc = subprocess.run([sys.executable, str(REPO_ROOT / "tools/duneos-bspgen.py"), str(src),
                           "--out", str(out / "board_config.h")], capture_output=True)
    assert proc.returncode == 0, proc.stderr.decode(errors="replace")
    fragment = (out / "sdkconfig.board").read_text(encoding="utf-8")
    assert "CONFIG_DUNEOS_DRV_ETH=y" in fragment.splitlines()
    assert "CONFIG_DUNEOS_DRV_WIFI=y" not in fragment.splitlines()
    assert git("status", "--porcelain", "--", "boards/").strip() == ""


# ---- AC10: the deprecated node is used nowhere -----------------------------------------------

def test_no_command_reaches_the_deprecated_node():
    for path in git("ls-files", "--", "apps/", "sdk/", "libdune/").split():
        if path.endswith((".c", ".h")):
            assert not re.search(r"/dev/eth0|ETH_GET_\w+|duneos_eth_get_info", indexed(path)), path


# ---- AC11: the deprecation is written --------------------------------------------------------

def test_the_deprecation_is_written_where_a_reader_looks():
    ioctl_h = indexed(f"{KERNEL}/include/duneos/eth_ioctl.h")
    header = ioctl_h[:ioctl_h.index("#include")]
    assert "Deprecated" in header
    for name in ("SIOCGIFHWADDR", "IFF_RUNNING", "SIOCETHTOOL", "ETHTOOL_GLINK"):
        assert name in header, name
    assert "no Linux equivalent" in header and "Removal" in header and "ABI" in header

    kconfig = indexed(f"{KERNEL}/Kconfig")
    eth = kconfig[kconfig.index("config DUNEOS_DRV_ETH"):kconfig.index("config DUNEOS_NET")]
    assert "Deprecated" in eth and "ETHTOOL_GLINK" in eth

    net_h = indexed(f"{KERNEL}/include/duneos/net.h")
    assert "Deprecated" in net_h[:net_h.index("int duneos_eth_get_info")]

    doc = indexed("docs/dev/networking.md")
    assert "deprecated" in doc and "/dev/eth0" in doc and "ETHTOOL_GLINK" in doc

    changelog = indexed("CHANGELOG.md")
    unreleased = changelog[:changelog.index("\n## [0.16.0]")]
    assert "### Deprecated" in unreleased and "/dev/eth0" in unreleased
    assert "/dev/eth0" in indexed("ROADMAP.md")


# ---- AC12: the seam names no SDK type --------------------------------------------------------

def test_the_ethernet_seam_header_names_no_sdk_type():
    header = indexed(f"{KERNEL}/include/duneos/hal_eth.h")
    assert not re.search(r"\besp_|\bESP_|esp_eth_handle_t", header)
    for name in ("duneos_hal_eth_set_rx_callback", "duneos_hal_eth_tx",
                 "duneos_hal_eth_set_link_callback", "duneos_hal_eth_get_mac"):
        assert name in header, name


def test_eth0_goes_through_the_registry_and_nothing_of_duneos_uses_esp_netif():
    eth = block_of(indexed(f"{KERNEL}/sources.cmake"), "CONFIG_DUNEOS_DRV_ETH")
    assert "drv_eth.c" in eth and "eth_netif.c" in eth
    for path in git("ls-files", "--", "arch/", "kernel/", "platform/").split():
        if path.endswith((".c", ".h")):
            code = re.sub(r"/\*.*?\*/|//[^\n]*", " ", indexed(path), flags=re.S)
            assert not re.search(r"\besp_netif", code), path


def test_the_wired_driver_stands_on_the_osal_and_the_registers():
    net = f"{KERNEL}/src/drivers/net/"
    # What another chip reuses names no SDK and no chip.
    for path in (net + "eth_phy.c", net + "eth_phy_lan8720.c", net + "eth_netif.c", net + "drv_eth.c",
                 f"{KERNEL}/include/duneos/eth_phy.h", "arch/xtensa_esp32/hal/ll_emac_ring.h"):
        headers = re.findall(r'#\s*include\s*[<"]([^>"]+)[>"]', indexed(path))
        assert all(h.startswith("duneos/") or h in ("eth_netif.h", "errno.h", "string.h", "stdio.h", "stdint.h",
                                                     "stdbool.h", "stddef.h") for h in headers), (path, headers)
    hal = re.sub(r"/\*.*?\*/|//[^\n]*", " ", indexed("arch/xtensa_esp32/hal/hal_eth.c"), flags=re.S)
    assert not re.search(r"\besp_eth|\besp_event|\besp_netif|freertos/|driver/|\b[xv]Task|\bportM|IRAM_ATTR", hal)
    assert "ESP_INTR_FLAG_IRAM" not in hal


# ---- AC13: ABI and records -------------------------------------------------------------------

def test_the_abi_bump_and_the_records_agree():
    abi = indexed(f"{KERNEL}/include/duneos/abi.h")
    version = int(re.search(r"#define DUNEOS_ABI_VERSION\s+(\d+)", abi).group(1))
    assert version >= 17
    history = abi[abi.index(" * v17:"):abi.index("DUNEOS_VERSION_STRING is the only")]
    assert "SIOCETHTOOL" in history and "ifr_data" in history
    assert f'"0.{version}.0"' in abi

    adr = indexed("docs/adr/079-network-interfaces-netdev-layer.md")
    addendum = adr[adr.index("## Addendum (2026-12-22)"):]
    for needle in ("netdev_stack_start", "CONFIG_DUNEOS_NET", "SIOCETHTOOL", "non-transient",
                   "pending route"):
        assert needle.lower() in addendum.lower(), needle

    roadmap = indexed("ROADMAP.md")
    assert "NET-CORE-02a" in roadmap and "NET-CORE-02b" in roadmap


def test_the_board_script_has_a_gateway_placeholder_and_no_credential():
    text = indexed("tests/board/net-core-02a.yaml")
    steps = yaml.safe_load(text)["steps"]
    commands = [s.get("command", "") for s in steps]
    assert "ping -c 3 GATEWAY" in commands
    assert any(s.get("kind") == "klog" and s.get("alerts") == "none" for s in steps)
    assert not re.search(r"(?im)^\s*(?!#).*(psk|passphrase|password|ssid\s*[:=])", text)
