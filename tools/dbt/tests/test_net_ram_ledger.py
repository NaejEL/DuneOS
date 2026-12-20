"""NET-RAM-01 AC1 — the ledger: every figure well formed, every component recorded, and the
table of project/net-ram-ledger.md the one `dbt ram-ledger table` generates.

Reads the git index, never the working tree (LEG-38).
"""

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
    assert "| 41304 |" in sta and f"| {41304 - 9308} | 9308 |" in sta
    assert "Permanent: what stopping WiFi does not return" in table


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
