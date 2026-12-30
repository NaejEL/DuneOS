"""NET-RAM-03: the M5 Core's idle itemisation, its reclaim decisions, the pre-flight derivation and
the probe-only heap dump.

The itemisation is `pending_board_run` until the AC15 runs fill it; the arithmetic that closes it
(consumers + unattributed = stock - DuneOS, unattributed <= 4096 B, no estimate) is enforced by
`netledger.idle_errors` the moment the status reads `measured`, and these tests drive that path
with built data. Reads the git index, never the working tree (LEG-38).
"""

import copy
import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import netledger, rambudget  # noqa: E402

M5 = "boards/m5stack-core/ram_budget.yaml"
CARDPUTER = "boards/m5stack-cardputer/ram_budget.yaml"
DRV_WIFI = "kernel/duneos_kernel/src/drivers/net/drv_wifi.c"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _show(path: str) -> str:
    return _git("show", f":{path}")


def _board(path: str) -> dict:
    return yaml.safe_load(_show(path)) or {}


# ---- AC3 -------------------------------------------------------------------

def test_every_lever_is_decided_with_its_figure_cost_and_reason():
    raw = _board(M5)
    assert netledger.reclaim_errors(raw["reclaim"], raw["idle_itemized"]) == []
    assert set(raw["reclaim"]) == set(netledger.LEVERS)
    for name, lever in raw["reclaim"].items():
        assert lever["decision"] in ("adopted", "rejected", "pending_board_run"), name


def test_a_lever_waiting_for_the_board_is_allowed_only_while_the_itemisation_is_pending():
    raw = _board(M5)
    assert netledger.reclaim_errors(raw["reclaim"], {"status": "measured"})
    pending = [k for k, v in raw["reclaim"].items() if v["decision"] == "pending_board_run"]
    assert pending


def test_the_iram_lever_names_the_ram02_constraint():
    raw = _board(M5)
    cost = raw["reclaim"]["iram_to_flash"]["cost"]
    assert "no IRAM ISR" in cost and "flash cache" in cost
    bad = copy.deepcopy(raw["reclaim"])
    bad["iram_to_flash"]["cost"] = "a smaller image"
    assert any("RAM-02" in e for e in netledger.reclaim_errors(bad, raw["idle_itemized"]))


def test_a_lever_with_an_estimated_figure_or_no_reason_is_refused():
    raw = _board(M5)
    bad = copy.deepcopy(raw["reclaim"])
    bad["captured_pool"]["bytes_source"] = "estimate"
    bad["exec_pool"]["reason"] = ""
    errors = "\n".join(netledger.reclaim_errors(bad, raw["idle_itemized"]))
    assert "never an estimate" in errors
    assert "reclaim.exec_pool: no reason" in errors


def test_the_adopted_klog_lever_is_what_the_kconfig_does():
    kconfig = _show("kernel/duneos_kernel/Kconfig")
    block = kconfig[kconfig.index("config DUNEOS_KLOG_RING_RTC"):]
    block = block[:block.index("help")]
    assert "IDF_TARGET_ESP32S3" in block and "IDF_TARGET_ESP32\n" in block.replace("|| ", "\n")
    assert _board(M5)["reclaim"]["rtc_memory"]["decision"] == "adopted"


def test_rtc_slow_has_the_same_users_on_every_plain_esp32_board():
    users = _git("grep", "--cached", "-n", "-E", "RTC_(NOINIT|DATA|SLOW|FAST)_ATTR|DUNEOS_NOINIT", "--",
                 "kernel/duneos_kernel/src", "arch", "platform").splitlines()
    files = sorted({line.split(":")[0] for line in users})
    # The markers of drv_usb.c and hal_usb.c are P4-only: they sit under DUNEOS_USB_OTG_PHY and
    # CONFIG_DUNEOS_USB_COMMISSION, so no plain ESP32 build carries them.
    # The S3's hal_usb.c is under CONFIG_IDF_TARGET_ESP32S3.
    assert files == ["arch/riscv32/hal/hal_usb.c", "arch/xtensa_esp32s3/hal/hal_usb.c",
                     "kernel/duneos_kernel/src/drivers/usb/drv_usb.c",
                     "kernel/duneos_kernel/src/klog.c", "kernel/duneos_kernel/src/liveness_guard.c",
                     "kernel/duneos_kernel/src/osal_esp_idf.c",
                     # ESP32-S3 only: the scheduler variant's record of failed starts, and of a fault.
                     "platform/esp_idf/sched/freertos/boot_guard_s3.c",
                     "platform/esp_idf/sched/freertos/fault_record.c"]
    usb = _show("arch/riscv32/hal/hal_usb.c")
    guard = usb[:usb.index("RTC_NOINIT_ATTR")]
    assert "#ifdef DUNEOS_USB_OTG_PHY" in guard and "#endif /* DUNEOS_USB_OTG_PHY */" not in guard
    assert guard.rindex("#ifdef CONFIG_DUNEOS_USB_COMMISSION") > guard.rfind("#endif")
    drv = _show("kernel/duneos_kernel/src/drivers/usb/drv_usb.c")
    guard = drv[:drv.index("RTC_NOINIT_ATTR")]
    assert guard.rindex("#if defined(CONFIG_DUNEOS_USB_COMMISSION) && defined(DUNEOS_USB_OTG_PHY)") > guard.rfind("#endif")
    s3 = _show("arch/xtensa_esp32s3/hal/hal_usb.c")
    guard = s3[:s3.index("DUNEOS_NOINIT")]
    assert "#if CONFIG_IDF_TARGET_ESP32S3" in guard and "#endif" not in guard
    kincony = _show("boards/kincony-A16/board.yaml")
    assert not re.search(r"ulp|deep_sleep|bluetooth|\bble", kincony, re.IGNORECASE)
    assert "kincony-A16" in _board(M5)["reclaim"]["rtc_memory"]["reason"]


def test_the_netmem_ledger_lever_is_decided_and_the_roadmap_row_is_closed_by_it():
    lever = _board(M5)["reclaim"]["netmem_ledger_shipped"]
    assert lever["decision"] == "rejected" and lever["bytes"] == 340
    roadmap = _show("project/roadmap/platform.md")
    row = next(line for line in roadmap.splitlines() if "netmem ledger" in line.lower()
               and "NET-RAM-03" in line)
    assert row.lstrip().startswith(("- [x]", "- [~]")) and "folded into" in row


# ---- AC5 -------------------------------------------------------------------

def _derivation() -> dict:
    return _board(M5)["reclaim"]["wifi_preflight_watermark"]["derivation"]


def test_the_free_threshold_is_the_measured_rows_plus_the_margin():
    d = _derivation()
    assert set(d["measured"]) == {"m5stack-cardputer", "m5stack-core"}
    rows = d["measured"].values()
    derived = max(r["driver_init_first"] + r["lwip_start"] for r in rows) + d["margin"]
    assert d["free_internal"] == derived == 44144
    assert d["margin"] == 8192


def _board_yaml(name: str) -> dict:
    return (yaml.safe_load(_show(f"boards/{name}/board.yaml")) or {})["board"]


def test_the_kernel_constants_are_the_ones_the_ledger_derives():
    text = _show(DRV_WIFI)
    d = _derivation()
    assert rambudget.drv_wifi_constant("WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT", text) == d["free_internal_default"]
    assert rambudget.drv_wifi_constant("WIFI_INIT_MIN_LARGEST_BLOCK", text) == d["largest_block"]
    assert rambudget.WIFI_MIN_FREE_INTERNAL == d["free_internal_default"] == 56320


def test_the_boards_with_a_measured_bring_up_carry_their_own_free_threshold():
    d = _derivation()
    for name, row in d["measured"].items():
        own = row["driver_init_first"] + row["lwip_start"] + d["margin"]
        assert d["free_internal_per_board"][name] == own
        assert _board_yaml(name)["wifi_min_free_internal"] == own
        assert rambudget.wifi_min_free_internal(_board_yaml(name)) == own
    assert d["free_internal_per_board"] == {"m5stack-cardputer": 44144, "m5stack-core": 42496}
    declared = sorted(p.split("/")[1] for p in _git("ls-files", "boards/*/board.yaml").split()
                      if "wifi_min_free_internal" in _show(p))
    assert declared == ["m5stack-cardputer", "m5stack-core"]
    assert rambudget.wifi_min_free_internal(_board_yaml("lilygo-t-embed-cc1101")) == 56320


def test_the_driver_takes_the_board_figure_from_board_config_and_nothing_from_the_sdk():
    text = _show(DRV_WIFI)
    assert re.search(r"#ifdef DUNEOS_WIFI_MIN_FREE_INTERNAL\n#define WIFI_PREFLIGHT_FREE\s+"
                     r"DUNEOS_WIFI_MIN_FREE_INTERNAL\n#else\n#define WIFI_PREFLIGHT_FREE\s+"
                     r"WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT", text)
    assert "CONFIG_IDF_TARGET" not in text and "sdkconfig.h" not in text


def test_the_m5_row_of_the_derivation_is_its_ac17_measurement():
    d = _derivation()
    row = d["measured"]["m5stack-core"]
    assert (row["driver_init_first"], row["lwip_start"]) == (30268, 4036)
    assert "AC17" in row["basis"] and "PROXY" not in row["basis"]
    assert row["commit"] == "6d6dd330"
    assert "AC17 ran" in d["rederive_at"] and "BOTH thresholds" in d["rederive_at"]
    assert "largest single bring-up allocation" in d["rederive_at"] and "4096" in d["rederive_at"]
    assert "not re-derived" in d["largest_block_basis"]


def test_the_ac17_board_script_says_to_rederive_both_thresholds():
    script = _show("tests/board/net_ram_baseline.yaml")
    assert "AC17" in script and "BOTH thresholds" in script
    assert "WIFI_INIT_MIN_FREE_INTERNAL" in script and "WIFI_INIT_MIN_LARGEST_BLOCK" in script


def test_the_cardputer_rows_of_the_derivation_are_its_measured_netmem_record():
    row = _derivation()["measured"]["m5stack-cardputer"]
    assert row["lwip_start"] == _board(CARDPUTER)["network"]["permanent"]["lwip_tcpip_thread"]["value"]
    note = _board(CARDPUTER)["network"]["permanent"]["nvs_and_event_loop"]["note"]
    assert str(row["driver_init_first"]) in note


def test_the_host_test_of_the_pre_flight_runs_both_thresholds():
    host = _show("tests/host/test_drv_wifi.c")
    default = int(re.search(r"#else\s+#define\s+MIN_FREE_INTERNAL\s+(\d+)u", host).group(1))
    assert default == _derivation()["free_internal_default"]
    make = _show("tests/host/Makefile")
    board = re.search(r"^test_drv_wifi_board:.*?-DDUNEOS_WIFI_MIN_FREE_INTERNAL=(\d+)", make,
                      re.MULTILINE | re.DOTALL)
    assert board and int(board.group(1)) == _derivation()["free_internal"]
    assert "set_mem(MIN_FREE_INTERNAL - 1" in host and "set_mem(MIN_FREE_INTERNAL, MIN_LARGEST_BLOCK)" in host
    assert "set_mem(80 * KIB, MIN_LARGEST_BLOCK - 1)" in host


def test_the_pre_flight_still_refuses_with_enomem_and_one_log_line():
    text = _show(DRV_WIFI)
    body = text[text.index("static int wifi_bring_up(void)"):]
    body = body[:body.index("/* NVS, event loop, radio driver")]
    assert "klog_w(TAG, \"wifi init deferred" in body and "errno = ENOMEM" in body
    assert body.count("klog_w(") == 1


# ---- AC6 -------------------------------------------------------------------

def test_the_floor_is_the_target():
    floor = _board(M5)["network"]["floor"]
    assert floor["idle_free_min"]["value"] >= 98304
    assert floor["sta_free_min"]["value"] >= 33792
    assert floor["sta_largest_min"]["value"] >= 16384
    margins = _board(M5)["margins"]["internal"]
    in_flight = _board(M5)["network"]["per_unit"]["in_flight"]["value"]
    assert floor["sta_free_min"]["value"] >= margins + in_flight


def test_every_m5_shortfall_carries_the_board_run_that_measured_it():
    profiles = {"m5stack-core-default", "m5stack-core-led", "m5stack-core-netram"}
    for entry in _board(M5).get("known_shortfalls") or []:
        assert entry["profile"] in profiles
        assert "2026-12-21" in entry["measured"] and "6d6dd330" in entry["measured"]
        assert re.search(r"AC1[678]", entry["measured"])


# ---- AC10 ------------------------------------------------------------------

def test_a_per_cycle_row_without_a_component_is_refused():
    network = {"per_cycle": {"x": {"value": 1, "source": "measured", "date": "2026-12-20",
                                   "commit": "5937e080"}}}
    assert any("names its component" in e for e in netledger.validate_network(network))


# ---- AC2 -------------------------------------------------------------------

def test_the_heap_dump_exists_only_in_the_probe_build():
    sources = _show("kernel/duneos_kernel/sources.cmake")
    block = sources[sources.index("heap_regions_fmt.c") - 400:sources.index("heap_regions_fmt.c") + 100]
    assert 'NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL ""' in block
    arch = _show("arch/xtensa_esp32s3/arch.cmake")
    guard = arch[arch.index("hal_heap.c") - 300:arch.index("hal_heap.c")]
    assert "DUNEOS_NET_RAM_PROBE" in guard
    assert "hal_heap.c" not in _show("arch/riscv32/arch.cmake")
    overlay = _show("kconfig/sdkconfig.net-ram-probe")
    assert "CONFIG_DUNEOS_HEAP_REGION_DUMP=y" in overlay
    assert "CONFIG_DUNEOS_HEAP_REGION_DUMP" not in _show("sdkconfig.defaults")
    kconfig = _show("kernel/duneos_kernel/Kconfig")
    assert "config DUNEOS_HEAP_REGION_DUMP\n    bool" in kconfig
    assert kconfig.split("config DUNEOS_HEAP_REGION_DUMP")[1].split("help")[0].count("default n") == 1
    boot = _show("kernel/duneos_boot/duneos_boot.c")
    assert boot.count("#ifdef CONFIG_DUNEOS_HEAP_REGION_DUMP") == 3
    assert boot.count("duneos_heap_regions_log(") == 2


def test_the_dump_is_logged_at_kernel_ready_and_when_the_boot_set_is_up():
    boot = _show("kernel/duneos_boot/duneos_boot.c")
    assert boot.index("duneos_meminfo_mark(1)") < boot.index('duneos_heap_regions_log("kernel-ready")')
    assert boot.index("publish_boot_stack_mark();\n#ifdef") < boot.index('duneos_heap_regions_log("boot-set")')
