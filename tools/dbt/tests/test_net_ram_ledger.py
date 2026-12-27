"""NET-RAM-01 AC1 — the ledger: every figure well formed, every component recorded, and the
table of project/net-ram-ledger.md the one `dbt ram-ledger table` generates.

Reads the git index, never the working tree (LEG-38).
"""

import copy
import functools
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import netledger  # noqa: E402

LEDGER_DOC = "project/net-ram-ledger.md"
COMPONENTS = "tools/dbt/net_ram_components.yaml"
FULL_BOARDS = ("m5stack-cardputer", "m5stack-core")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _show(path: str) -> str:
    return _git("show", f":{path}")


def _budgets() -> dict[str, dict]:
    paths = [p for p in _git("ls-files", "boards").splitlines() if p.endswith("/ram_budget.yaml")]
    return {p.split("/")[1]: yaml.safe_load(_show(p)) or {} for p in paths}


def _components() -> list[dict]:
    return yaml.safe_load(_show(COMPONENTS))["components"]


def test_the_scan_sees_the_boards_and_the_components():
    """Guard against a vacuous suite (LEG-38)."""
    budgets = _budgets()
    assert {"m5stack-cardputer", "m5stack-core", "lilygo-t-embed-cc1101"} <= set(budgets)
    assert len(_components()) >= 16
    assert all("network" in budgets[b] for b in FULL_BOARDS)


def test_every_network_figure_has_value_source_date_and_commit_or_basis():
    problems = []
    figures = 0
    for board, raw in _budgets().items():
        network = raw.get("network") or {}
        figures += sum(1 for _ in netledger._walk(network))
        problems += netledger.validate_network(network, f"{board}: network")
    assert figures > 40
    assert not problems, "\n".join(problems)


def test_the_closed_set_of_sources_is_the_spec_s():
    assert netledger.FIGURE_SOURCES == ("map", "measured", "computed", "estimate")


@pytest.mark.parametrize("board", FULL_BOARDS)
def test_every_component_is_recorded_for_the_no_psram_boards(board):
    network = _budgets()[board]["network"]
    assert netledger.missing_components(network, _components()) == []
    assert netledger.missing_components({}, _components()) == [c["id"] for c in _components()]


def test_the_table_of_the_ledger_is_the_one_the_command_generates():
    doc = _show(LEDGER_DOC)
    embedded = netledger.embedded_table(doc)
    assert embedded is not None, f"{LEDGER_DOC} has no {netledger.TABLE_BEGIN} block"
    generated = netledger.render_table(_budgets(), _components())
    assert embedded == generated, (
        f"{LEDGER_DOC} drifts from `dbt ram-ledger table`: regenerate the block between the markers")


def test_an_edited_cell_of_the_embedded_table_is_detected():
    """The negative case: one changed cell breaks the equality the test above asserts."""
    generated = netledger.render_table(_budgets(), _components())
    cell = next(line for line in generated.splitlines() if line.startswith("| m5stack-cardputer | lwip |"))
    edited_line = cell.replace("2084", "2085")
    assert edited_line != cell
    doc = "intro\n" + generated.replace(cell, edited_line) + "outro\n"
    assert netledger.embedded_table(doc) != generated


def test_a_malformed_figure_is_named_with_its_path():
    bad = {"modes": {"sta": {"internal_bytes": {"value": 10, "source": "guess", "date": "2026-12-20"}}},
           "per_unit": {"tcp_connection": {"value": -1, "source": "measured", "date": "2026-12-20",
                                           "commit": "abc"}},
           "static": {"lwip": {"dram": {"value": 5, "source": "estimate", "date": "2026-12-20"}}},
           "psram": {"lwip": {"value": "maybe", "source": "measured", "date": "2026-12-20", "commit": "a"}},
           "floor": {"internal_free": {"source": "measured", "date": "2026-12-20", "commit": "a"}}}
    errors = "\n".join(netledger.validate_network(bad))
    assert "network.modes.sta.internal_bytes: source 'guess'" in errors
    assert "network.modes.sta.internal_bytes: no commit" in errors
    assert "network.per_unit.tcp_connection: value -1" in errors
    assert "network.static.lwip.dram: an estimate names its basis" in errors
    assert "network.psram.lwip: value 'maybe'" in errors
    assert "network.floor.internal_free: no value" in errors


def test_a_commit_that_is_not_a_hash_is_refused():
    def figure(commit):
        return {"value": 1, "source": "measured", "date": "2026-12-20", "commit": commit}

    for text in ("RAM-02+main", "unrecorded", "abc12", "HEAD", "8131a5c5 extra"):
        errors = netledger.figure_errors(figure(text), "f")
        assert any("is not a git commit hash" in e for e in errors), text
    assert netledger.figure_errors(figure("8131a5c5"), "f") == []
    assert netledger.figure_errors(figure("8131a5c5" + "0" * 32), "f") == []


def test_unknown_sections_modes_units_and_fields_are_refused():
    errors = "\n".join(netledger.validate_network({
        "extra": {}, "modes": {"wimax": {}}, "per_unit": {"udp": {}}, "floor": {"x": {}}}))
    for word in ("section 'extra'", "mode 'wimax'", "unit 'udp'", "floor 'x'"):
        assert word in errors
    assert netledger.validate_network({"modes": {"sta": {"typo": {}}}})


@pytest.mark.parametrize("board", FULL_BOARDS)
def test_the_permanent_part_of_the_network_is_recorded_with_a_well_formed_figure_each(board):
    """NET-RAM-02 AC6: what teardown cannot return is named apart from what it returns."""
    network = _budgets()[board]["network"]
    permanent = network["permanent"]
    assert "lwip_tcpip_thread" in permanent
    assert set(permanent) <= set(netledger.PERMANENT)
    assert netledger.validate_network({"permanent": permanent}) == []
    assert netledger.permanent_total(network) == sum(f["value"] for f in permanent.values())


def test_a_permanent_part_that_is_unnamed_or_unsourced_is_refused():
    errors = "\n".join(netledger.validate_network({
        "permanent": {"lwip_tcpip_thread": {"value": 10, "source": "measured", "date": "2026-12-20"},
                      "tcp_stack": {"value": 5, "source": "estimate", "date": "2026-12-20", "basis": "x"}}}))
    assert "network.permanent.lwip_tcpip_thread: no commit" in errors
    assert "unknown permanent part 'tcp_stack'" in errors
    assert netledger.permanent_total({}) is None


def test_the_table_carries_the_returned_and_the_permanent_columns():
    table = netledger.render_table(_budgets(), _components())
    assert "Returned on teardown" in table and "Permanent" in table
    sta = next(line for line in table.splitlines() if line.startswith("| m5stack-cardputer | sta |"))
    kept = netledger.permanent_total(_board(CARDPUTER)["network"])
    assert "| 41304 |" in sta and f"| {41304 - kept} | {kept} |" in sta
    assert "Permanent: what stopping WiFi does not return" in table


M5 = "boards/m5stack-core/ram_budget.yaml"
CARDPUTER = "boards/m5stack-cardputer/ram_budget.yaml"
RESIDUE_SCRIPT = "tests/board/net_ram_residue.yaml"
RESIDUE_MEASURED = 132244 - 119572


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
    # The board run of 2026-12-21 (main 6d6dd330, m5stack-core-default): 279136 - 78968.
    assert idle["stock_boot_free"]["value"] - idle["duneos_idle_free"]["value"] == 200168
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


# ---- AC10 ------------------------------------------------------------------

BASELINE_SCRIPT = "tests/board/net_ram_baseline.yaml"
SLOT_BYTES = 608          # sizeof(app_slot_t), measured from a compile of supervisor.c (xtensa-esp32 flags)
TLSF_HEADER = 4           # block_header_overhead = sizeof(size_t), esp-idf heap/tlsf


@functools.cache
def _bins() -> set[str]:
    return {p.split("/")[3] for p in _git("ls-files", "apps/system/bin").splitlines()
            if p.count("/") >= 4}


def _peak_slots(script: dict, stop_after_rms: int) -> tuple[int, int]:
    """(slots live at the fresh boot, peak live slots) over the steps of the baseline script up to
    the `free` that follows its `stop_after_rms`-th `rm -f`. A live slot is a background app, a
    stopped record, or the foreground child a bin command runs in; `cmd &` is a job the shell holds."""
    background, stopped = set(), set()
    first = peak = None
    rms = 0
    for step in script["steps"]:
        if step["kind"] != "run":
            continue
        words = step["command"].split()
        cmd = words[0]
        child = 1 if cmd in _bins() else 0
        if words[-1] == "&":
            background.add(cmd)
        live = len(background) + len(stopped) + child
        if first is None:
            first = live
        peak = max(peak or 0, live)
        if cmd == "kill":
            background.discard(words[1])
        elif cmd == "service" and words[2] == "stop":
            background.discard(words[1])
            stopped.add(words[1])
        if cmd == "rm":
            rms += 1
        if cmd == "free" and rms >= stop_after_rms:
            break
    return first, peak


def test_the_slot_row_is_the_peak_concurrency_of_the_baseline_script_not_a_fitted_constant():
    permanent = _board(CARDPUTER)["network"]["permanent"]
    first, peak = _peak_slots(yaml.safe_load(_show(BASELINE_SCRIPT)), 4)
    assert (first, peak) == (1, 3)
    row = permanent["supervisor_app_slots"]
    assert row["value"] == (peak - first) * (SLOT_BYTES + TLSF_HEADER)
    assert "slot_alloc" in row["note"] and "peak" in row["note"]
    sup = _show("kernel/duneos_kernel/src/supervisor.c")
    assert "if (!s->active && !s->stopped && !s->reaping) return s;" in sup
    assert "s->stopped = false;" in sup


def test_the_permanent_rows_leave_the_cardputer_residue_remainder_visible_and_derived():
    """AC10, honestly: the rows that have a cited basis sum to less than the measured residue, the
    rest is a derived `open_remainder` that the AC19 board run must attribute."""
    network = _board(CARDPUTER)["network"]
    residue = network["residue"]
    files = re.findall(r"rm -f (\S+)", _show(RESIDUE_SCRIPT))
    assert len(files) == 4 and all(f.startswith("/run/") for f in files)
    baseline = re.findall(r"rm -f (\S+)", _show(BASELINE_SCRIPT))
    assert baseline[:4] == files, "the measured point removes the same four files"
    assert residue["measured_fresh_minus_stop"]["value"] == RESIDUE_MEASURED == 12672
    kept = netledger.permanent_total(network)
    assert kept == 4016 + 5292 + 2 * (SLOT_BYTES + TLSF_HEADER)
    remainder = residue["open_remainder"]
    assert remainder["value"] == RESIDUE_MEASURED - kept
    if "board_measured" in residue:
        assert remainder["value"] <= 1024
    else:
        assert "OPEN" in remainder["note"] and "AC19" in remainder["note"]
    assert all("unattributed" not in key for key in network["permanent"])
    assert netledger.validate_network(network) == []


def test_a_tmp_file_is_one_chunk_and_the_measured_drop_of_the_four_files_agrees():
    store = _show("kernel/duneos_kernel/include/duneos/tmpfs_store.h")
    assert "#define TMPFS_CHUNK_BYTES 2048u" in store
    one_file = 2048  # 2044 B chunk (4 B `next` + 2040 data, 32-bit) + the 4 B TLSF header
    assert abs((119572 - 111364) - 4 * one_file) <= 64


def test_every_permanent_row_names_its_source_in_the_code():
    for key, row in _board(CARDPUTER)["network"]["permanent"].items():
        assert row["source"] in ("map", "measured", "computed"), key
        assert row["note"].strip(), key


def test_the_per_cycle_loss_is_a_hypothesis_naming_the_supplicant_block():
    row = _board(CARDPUTER)["network"]["per_cycle"]["stop_start_cycle"]
    assert row["source"] == "computed" and "esp_supplicant_deinit" in row["component"]
    assert "HYPOTHESIS" in row["note"] and "AC19" in row["note"]
    losses = [111364 - 111244, 111244 - 111148, 111148 - 111048]
    assert min(losses) <= row["value"] <= max(losses)


def test_a_per_cycle_placeholder_component_is_refused():
    fig = {"value": 1, "source": "measured", "date": "2026-12-20", "commit": "5937e080"}
    for component in ("not attributed to a call yet", "unknown", "TBD", "placeholder"):
        network = {"per_cycle": {"x": dict(fig, component=component)}}
        assert any("placeholder" in e for e in netledger.validate_network(network)), component


def test_the_itemised_kernel_rows_are_one_build_basis():
    consumers = _board(M5)["idle_itemized"]["consumers"]
    klog_src = _show("kernel/duneos_kernel/src/klog.c")
    plain_cap = int(re.search(r"#else\s+#define KLOG_RING_CAP\s+(\d+)", klog_src).group(1))
    # duneos_idle_free is read on the shipped build, where the ring is in RTC SLOW: no heap.
    assert consumers["klog_ring"]["value"] == 0
    assert str(plain_cap) in consumers["klog_ring"]["basis"] and "RTC SLOW" in consumers["klog_ring"]["basis"]
    archive = int(re.search(r"\((\d+) B\) minus", consumers["kernel_static"]["basis"]).group(1))
    assert consumers["kernel_static"]["value"] + consumers["netmem_ledger"]["value"] == archive
    assert "NET-RAM-03 branch map" in consumers["kernel_static"]["basis"]
    assert "5937e080" not in consumers["kernel_static"]["basis"]


def test_the_remotes_driving_cost_stays_under_its_budget():
    """BALA-02 AC17: the remote's peak increment is bounded by the budget row, per board."""
    seen = 0
    for board, raw in _budgets().items():
        services = ((raw.get("network") or {}).get("services") or {})
        for svc, fig in services.items():
            assert fig["driving"]["value"] <= fig["budget"]["value"], f"{board} {svc}"
            assert fig["idle"]["value"] <= fig["one_client"]["value"] <= fig["driving"]["value"]
            seen += 1
    assert seen >= 1
