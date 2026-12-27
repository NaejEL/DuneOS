"""The stock ESP-IDF reference takes its lwIP and WiFi tuning from DuneOS's own Kconfig."""

import importlib.util
import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _netref():
    spec = importlib.util.spec_from_file_location("netref", REPO_ROOT / "tools/netref/netref.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _index(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_only_the_stack_keys_are_taken_and_the_board_fragment_wins():
    mod = _netref()
    out = mod.derive_kconfig(
        "CONFIG_LWIP_TCP_WND_DEFAULT=2880\nCONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=4\n"
        "CONFIG_FREERTOS_HZ=1000\n# CONFIG_LWIP_IPV6 is not set\nCONFIG_ESP_NETIF_TCPIP_LWIP=y\n",
        "CONFIG_LWIP_TCP_WND_DEFAULT=5760\nCONFIG_DUNEOS_DRV_WIFI=y\n")
    assert out.splitlines() == [
        "CONFIG_ESP_NETIF_TCPIP_LWIP=y",
        "CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=4",
        "CONFIG_LWIP_TCP_WND_DEFAULT=5760",
    ]


def test_duneos_defaults_reach_the_reference_unchanged():
    mod = _netref()
    out = mod.derive_kconfig(_index("sdkconfig.defaults"))
    assert "CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM=8" in out.splitlines()


def test_the_reference_has_the_tuning_of_our_lwip():
    """ESP-IDF's names, DuneOS's values: the kernel's Kconfig and lwipopts.h."""
    ref = dict(line.split("=", 1) for line in mod_keys(_index("tools/netref/sdkconfig.defaults")))
    assert all(key.startswith("CONFIG_LWIP_") for key in ref)
    kconfig = _index("kernel/duneos_kernel/Kconfig")
    ours = {m[1]: int(m[2]) for m in re.finditer(r"^config (\w+)\n\s+int [^\n]+\n\s+default (\d+)$", kconfig, re.M)}
    opts = _index("kernel/duneos_kernel/include/duneos/backend/lwip/lwipopts.h")
    mss = int(re.search(r"#define TCP_MSS\s+(\d+)", opts)[1])
    assert int(ref["CONFIG_LWIP_MAX_SOCKETS"]) == ours["DUNEOS_SOCKETS"]
    assert int(ref["CONFIG_LWIP_TCP_WND_DEFAULT"]) == ours["DUNEOS_TCP_SEGMENTS"] * mss
    assert int(ref["CONFIG_LWIP_TCP_SND_BUF_DEFAULT"]) == ours["DUNEOS_TCP_SEND_SEGMENTS"] * mss
    assert int(ref["CONFIG_LWIP_DHCPS_MAX_STATION_NUM"]) == ours["DUNEOS_AP_STATIONS"]
    for key, name in (("TCPIP_RECVMBOX", "TCPIP_MBOX"), ("TCP_RECVMBOX", "DEFAULT_TCP_RECVMBOX"),
                      ("UDP_RECVMBOX", "DEFAULT_UDP_RECVMBOX")):
        assert ref[f"CONFIG_LWIP_{key}_SIZE"] == re.search(rf"#define {name}_SIZE\s+(\d+)", opts)[1]


def mod_keys(text: str) -> list[str]:
    return _netref().derive_kconfig(text).splitlines()


def test_each_mode_is_a_separate_firmware_and_the_build_is_outside_the_tree():
    mod = _netref()
    build = Path("/scratch/netref-x-sta")
    args = mod.build_args(build, build / "sdkconfig.stack", "sta")
    assert "NETREF_MODE=sta" in args
    assert str(build) in args
    assert args[args.index("-B") + 1] == str(build)
    assert mod.default_build_root().name == "wt"
    assert mod.default_build_root().parent.name == "_tmp"


def test_the_console_follows_the_chip():
    mod = _netref()
    assert mod.console_defaults("esp32s3") == "CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y\n"
    assert mod.console_defaults("esp32") == "CONFIG_ESP_CONSOLE_UART_DEFAULT=y\n"
