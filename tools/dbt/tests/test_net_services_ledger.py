"""BALA-02: the `services` ledger section, the profile's `network.with` key and the
`NET bala remote` scenario of `dbt system size`. Every capacity file and ELF is built under
tmp_path (LEG-38)."""

import re
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).parent))

from dbt import netledger, rambudget  # noqa: E402
from test_rambudget import (CARDPUTER_CAPACITY, _fig, app_elf, profile,  # noqa: E402
                            run, write_board)

FLOOR = 8192


def capacity(driving=None, sta=40000, extra=""):
    lines = ["network:", "  modes:", "    sta:",
             f"      internal_bytes: {_fig(sta)}",
             "  per_unit:",
             f"    tcp_connection: {_fig(0)}",
             f"    tcp_socket: {_fig(0)}",
             f"    in_flight: {_fig(0)}"]
    if driving is not None:
        lines += ["  services:", "    bala_remote:",
                  f"      driving: {_fig(driving)}"]
    return CARDPUTER_CAPACITY + "\n".join(lines) + "\n" + extra


def serving_profile(with_apps=("bala",)):
    prof = profile(["launcher", "a"])
    prof["apps_flash"] = ["wpa_supplicant", "bala"]
    prof["network"] = {"modes": ["sta"], "sockets": 1, "tcp_connections": 2,
                       "with": list(with_apps)}
    return prof


def elfs():
    return {n: app_elf() for n in ("launcher", "a", "wpa_supplicant", "bala")}


def scenario(out):
    return out.split("NET bala remote", 1)[1] if "NET bala remote" in out else ""


def test_the_services_section_is_a_known_ledger_section():
    assert "services" in netledger.SECTIONS


def test_a_service_figure_is_validated_like_any_other():
    good = {"services": {"bala_remote": {"driving": {
        "value": 1, "source": "estimate", "date": "2026-12-20", "basis": "b"}}}}
    assert netledger.validate_network(good) == []
    bad = {"services": {"bala_remote": {"driving": {"value": -1, "source": "map"}}}}
    assert netledger.validate_network(bad)
    assert any("unknown service" in e for e in
               netledger.validate_network({"services": {"nope": {"driving": {}}}}))
    assert any("unknown field" in e for e in
               netledger.validate_network({"services": {"bala_remote": {"x": {}}}}))


def test_the_profile_key_is_validated():
    assert rambudget.network_decl({"name": "p", "network": {"with": ["bala"]}})["with"] == ["bala"]
    assert rambudget.network_decl({"name": "p"})["with"] == []
    with pytest.raises(ValueError, match="network.with"):
        rambudget.network_decl({"name": "p", "network": {"with": "bala"}})


def test_the_scenario_runs_in_the_launchers_place_with_the_service_charged(tmp_path):
    write_board(tmp_path / "root", capacity(driving=1000))
    rc, out = run(tmp_path, serving_profile(), elfs())
    assert "NET bala remote (sta)" in out
    sec = scenario(out)
    # the mode's 40000 B, the service's 1000 B and the 8192 B margin
    assert re.search(r"internal free\s+need\s+49192 B", sec), sec
    assert rc == 0, out


def test_a_profile_that_does_not_name_the_app_has_no_such_scenario(tmp_path):
    write_board(tmp_path / "root", capacity(driving=1000))
    rc, out = run(tmp_path, serving_profile(with_apps=()), elfs())
    assert "NET bala remote" not in out


def test_the_service_without_its_figure_fails_as_cost_unknown(tmp_path):
    write_board(tmp_path / "root", capacity(driving=None))
    rc, out = run(tmp_path, serving_profile(), elfs())
    assert rc >= 1
    assert "cost unknown: service bala_remote" in scenario(out)


def test_a_service_that_pushes_the_floor_under_fails_and_one_byte_less_passes(tmp_path):
    # Two apps are charged (launcher excluded, so a + bala; wpa_supplicant's resident cost is inside
    # the measured mode figure, NET-RAM-04), each data 500 + stack 4096 + slot 2048 of the 105256
    # measured; the mode and the units take the rest.
    left = 105256 - 2 * (500 + 4096 + 2048)
    exact = left - FLOOR - 40000
    write_board(tmp_path / "over" / "root", capacity(driving=exact + 1))
    rc, out = run(tmp_path / "over", serving_profile(), elfs())
    assert rc >= 1 and "short by 1 B" in scenario(out), out
    write_board(tmp_path / "under" / "root", capacity(driving=exact))
    rc, out = run(tmp_path / "under", serving_profile(), elfs())
    assert rc == 0, out


def test_the_tracked_core_ledger_records_the_remote():
    import yaml
    raw = yaml.safe_load((REPO_ROOT / "boards/m5stack-core/ram_budget.yaml").read_text())
    assert netledger.validate_network(raw["network"]) == []
    fig = raw["network"]["services"]["bala_remote"]
    assert {"static_app", "idle", "one_client", "driving", "budget"} <= set(fig)
    prof = yaml.safe_load((REPO_ROOT / "profiles/m5stack-core-default/profile.yaml").read_text())
    assert rambudget.network_decl(prof)["with"] == ["bala"]
