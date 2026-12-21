"""NET-RAM-01 AC5 — every bring-up and tear-down step of the network is recorded by the
kernel file that performs it, and the ledger's own table stays within 512 B of DRAM.

Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

NET = "kernel/duneos_kernel/src/drivers/net"
WIFI = f"{NET}/drv_wifi.c"
AP = f"{NET}/wifi_ap_netif.c"

STEPS = {
    "NETMEM_STEP_DRIVER_INIT": WIFI,
    "NETMEM_STEP_LWIP_START": WIFI,
    "NETMEM_STEP_STA_ATTACH": WIFI,
    "NETMEM_STEP_STA_ASSOCIATED": WIFI,
    "NETMEM_STEP_AP_LINK_UP": WIFI,
    "NETMEM_STEP_AP_ADDRESSED": AP,
    "NETMEM_STEP_AP_DOWN": WIFI,
    "NETMEM_STEP_STA_DISCONNECTED": WIFI,
    "NETMEM_STEP_DRIVER_DEINIT": WIFI,
    "NETMEM_STEP_STA_DETACH": WIFI,
}


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_each_step_is_recorded_from_the_file_that_performs_it():
    for step, path in STEPS.items():
        assert re.search(rf"netmem_end\(\s*{step}\b", _show(path)), f"{step} is not recorded in {path}"


def test_every_step_of_the_enum_has_a_hook():
    header = _show("kernel/duneos_kernel/include/duneos/netmem.h")
    enum = set(re.findall(r"^\s+(NETMEM_STEP_[A-Z_]+),", header, re.MULTILINE)) - {"NETMEM_STEP_COUNT"}
    assert enum == set(STEPS)


def test_a_step_is_bracketed_by_a_begin_in_the_same_file():
    for path in set(STEPS.values()):
        text = _show(path)
        begins = text.count("netmem_begin()")
        assert begins > 0 and begins >= text.count("netmem_end(") - 1


def test_the_socket_counts_follow_the_fd_table():
    text = _show("kernel/duneos_kernel/src/vfs/vfs_socket.c")
    assert "netmem_socket_event(1)" in text and "netmem_socket_event(-1)" in text


def test_the_ledger_unit_is_built_with_the_wifi_driver():
    cmake = _show("kernel/duneos_kernel/sources.cmake")
    block = cmake.split("if(CONFIG_DUNEOS_DRV_WIFI)")[1].split("endif()")[0]
    assert "src/drivers/net/netmem.c" in block


def test_the_table_is_created_at_boot_before_any_network_step():
    text = _show(f"{NET}/netmem.c")
    assert "DUNEOS_DRIVER_REGISTER" in text and "netmem_create" in text
    assert "O_TRUNC" in text.split("int netmem_create")[1].split("}")[0]
    update = text.split("static void publish")[1].split("}")[0]
    assert "O_TRUNC" not in update and "O_CREAT" not in update


def test_the_record_does_not_depend_on_klog():
    text = _show(f"{NET}/netmem.c")
    publish_and_store = text.split("void netmem_end")[1].split("void netmem_socket_event")[0]
    assert publish_and_store.index("s_rec.entries") < publish_and_store.index("klog_d")


def test_the_static_cost_of_the_unit_is_within_512_bytes():
    budget = yaml.safe_load(_show("boards/m5stack-cardputer/ram_budget.yaml"))
    figure = budget["network"]["static"]["netmem_ledger"]["dram"]
    assert figure["source"] == "map"
    assert 0 < figure["value"] <= 512
