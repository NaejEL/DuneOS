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


def _measured_idle() -> dict:
    """The tracked itemisation with every pending row replaced by a measurement that closes."""
    idle = copy.deepcopy(_board(M5)["idle_itemized"])
    idle["status"] = "measured"
    gap = idle["stock_boot_free"]["value"] - idle["duneos_idle_free"]["value"]
    for row in list(idle["consumers"].values()) + [idle["unattributed"]]:
        if row["source"] == "pending":
            row.update(value=0, source="measured", commit="d92e1d50",
                       basis="not applicable in this fixture")
            row.pop("hook", None)
    known = sum(r["value"] for r in idle["consumers"].values())
    idle["consumers"]["heap_overhead"]["value"] += gap - known - 1000
    idle["unattributed"]["value"] = 1000
    return idle


# ---- AC1 -------------------------------------------------------------------

def test_the_tracked_itemisation_is_well_formed_and_names_every_consumer():
    raw = _board(M5)
    assert netledger.idle_errors(raw["idle_itemized"]) == []
    assert set(raw["idle_itemized"]["consumers"]) == set(netledger.IDLE_CONSUMERS)
    idle = raw["idle_itemized"]
    assert idle["stock_boot_free"]["value"] - idle["duneos_idle_free"]["value"] == 217244
    assert idle["stock_boot_free"]["source"] == "measured"


def test_a_pending_itemisation_names_its_hook_and_carries_no_estimate():
    idle = _board(M5)["idle_itemized"]
    assert idle["status"] == "pending_board_run"
    for name, row in idle["consumers"].items():
        assert row["source"] != "estimate", name
        if row["source"] == "pending":
            assert "AC15" in row["hook"], name
    assert "AC15" in idle["unattributed"]["hook"]


def test_a_measured_itemisation_closes_to_the_byte_and_unattributed_stays_small():
    idle = _measured_idle()
    assert netledger.idle_errors(idle) == []
    idle["unattributed"]["value"] += 1
    assert any("consumers + unattributed" in e for e in netledger.idle_errors(idle))

    idle = _measured_idle()
    idle["consumers"]["heap_overhead"]["value"] -= netledger.UNATTRIBUTED_MAX
    idle["unattributed"]["value"] += netledger.UNATTRIBUTED_MAX
    assert any("is above 4096" in e for e in netledger.idle_errors(idle))


def test_a_measured_itemisation_refuses_an_estimate_a_pending_row_and_a_bare_zero():
    idle = _measured_idle()
    idle["consumers"]["app_arena"].update(source="estimate", basis="guess")
    assert any("not one of map, measured, computed" in e for e in netledger.idle_errors(idle))

    idle = _measured_idle()
    idle["consumers"]["tmp_files"] = {"value": None, "source": "pending", "date": "2026-12-20",
                                      "hook": "AC15"}
    assert any("no pending row" in e for e in netledger.idle_errors(idle))

    idle = _measured_idle()
    idle["consumers"]["bt_controller"] = {"value": 0, "source": "computed", "date": "2026-12-20"}
    assert any("names its basis" in e for e in netledger.idle_errors(idle))

    idle = _measured_idle()
    del idle["consumers"]["heap_overhead"]
    assert any("no row for heap_overhead" in e for e in netledger.idle_errors(idle))


def test_the_ledger_document_carries_the_itemisation_and_the_levers():
    doc = _show("project/net-ram-ledger.md")
    assert "Idle itemisation, m5stack-core" in doc
    assert "Reclaim levers, m5stack-core" in doc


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
    rows = d["measured"].values()
    derived = max(r["driver_init_first"] + r["lwip_start"] for r in rows) + d["margin"]
    assert d["free_internal"] == derived == 44144
    assert d["margin"] == 8192


def test_the_kernel_constants_are_the_ones_the_ledger_derives():
    text = _show(DRV_WIFI)
    d = _derivation()
    assert rambudget.drv_wifi_constant("WIFI_INIT_MIN_FREE_INTERNAL", text) == d["free_internal"]
    assert rambudget.drv_wifi_constant("WIFI_INIT_MIN_LARGEST_BLOCK", text) == d["largest_block"]
    assert rambudget.WIFI_MIN_FREE_INTERNAL == d["free_internal"]


def test_the_cardputer_rows_of_the_derivation_are_its_measured_netmem_record():
    row = _derivation()["measured"]["m5stack-cardputer"]
    assert row["lwip_start"] == _board(CARDPUTER)["network"]["permanent"]["lwip_tcpip_thread"]["value"]
    note = _board(CARDPUTER)["network"]["permanent"]["nvs_and_event_loop"]["note"]
    assert str(row["driver_init_first"]) in note


def test_the_host_test_of_the_pre_flight_uses_the_same_thresholds():
    host = _show("tests/host/test_drv_wifi.c")
    free = int(re.search(r"#define\s+MIN_FREE_INTERNAL\s+(\d+)u", host).group(1))
    assert free == _derivation()["free_internal"]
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


def test_the_netram_shortfall_stays_only_with_the_figure_the_board_run_will_measure():
    for entry in _board(M5)["known_shortfalls"]:
        assert entry["profile"] == "m5stack-core-netram"
        assert "AC17" in entry["measured"] or "AC18" in entry["measured"]


# ---- AC10 ------------------------------------------------------------------

def test_the_cardputer_per_cycle_loss_names_its_component_and_its_measurement():
    row = _board(CARDPUTER)["network"]["per_cycle"]["stop_start_cycle"]
    assert row["source"] == "measured" and row["component"].strip()
    losses = [111364 - 111244, 111244 - 111148, 111148 - 111048]
    assert min(losses) <= row["value"] <= max(losses)
    assert netledger.validate_network(_board(CARDPUTER)["network"]) == []


def test_a_per_cycle_row_without_a_component_is_refused():
    network = {"per_cycle": {"x": {"value": 1, "source": "measured", "date": "2026-12-20",
                                   "commit": "5937e080"}}}
    assert any("names its component" in e for e in netledger.validate_network(network))


def test_the_measured_residue_leaves_a_gap_the_board_run_has_to_attribute():
    """The 12672 B a full stop leaves, minus the measured permanent part, is 3364 B: it is not
    recorded as a row, the AC19 run names it (the status quo this delivery starts from)."""
    network = _board(CARDPUTER)["network"]
    residue = 132244 - 119572
    gap = residue - netledger.permanent_total(network)
    assert (residue, gap) == (12672, 3364)
    assert all("unattributed" not in k for k in network["permanent"])


# ---- AC2 -------------------------------------------------------------------

def test_the_heap_dump_exists_only_in_the_probe_build():
    sources = _show("kernel/duneos_kernel/sources.cmake")
    block = sources[sources.index("heap_regions_fmt.c") - 400:sources.index("heap_regions_fmt.c") + 100]
    assert 'NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL ""' in block
    arch = _show("arch/xtensa_esp32s3/arch.cmake")
    guard = arch[arch.index("hal_heap.c") - 300:arch.index("hal_heap.c")]
    assert "DUNEOS_NET_RAM_PROBE" in guard
    overlay = _show("sdkconfig.net-ram-probe")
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
