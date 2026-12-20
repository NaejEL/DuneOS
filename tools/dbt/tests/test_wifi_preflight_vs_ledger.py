"""NET-RAM-01 AC12 — the kernel's soft-AP pre-flight constant is tied to the ledger.

`WIFI_AP_MIN_FREE_INTERNAL` of drv_wifi.c must cover what the AP costs on every board
without PSRAM, as that board's measured `network.modes` say. Reads the git index (LEG-38).
"""

import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import netledger, rambudget  # noqa: E402


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _budgets() -> dict[str, dict]:
    paths = [p for p in _git("ls-files", "boards").splitlines() if p.endswith("/ram_budget.yaml")]
    return {p.split("/")[1]: yaml.safe_load(_git("show", f":{p}")) or {} for p in paths}


def _constant() -> int:
    text = _git("show", f":{rambudget.DRV_WIFI_C}")
    return rambudget.drv_wifi_constant("WIFI_AP_MIN_FREE_INTERNAL", text)


def _fig(value, source="measured"):
    return {"value": value, "source": source, "date": "2026-12-20", "commit": "abc"}


def _board(sta, ap, psram=0, ap_source="measured"):
    return {"psram": {"value": psram},
            "network": {"modes": {"sta": {"internal_bytes": _fig(sta)},
                                  "ap": {"internal_bytes": _fig(ap, ap_source)}}}}


def test_the_constant_is_read_from_the_kernel_source():
    assert _constant() == 16 * 1024
    assert re.search(r"#define\s+WIFI_AP_MIN_FREE_INTERNAL\b",
                     _git("show", f":{rambudget.DRV_WIFI_C}"))


def test_the_pre_flight_covers_the_measured_ap_increment_of_every_no_psram_board():
    budgets = _budgets()
    assert any((raw.get("psram") or {}).get("value") == 0 for raw in budgets.values())
    problems = netledger.ap_increment_violations(budgets, _constant())
    assert not problems, "\n".join(problems)


def test_an_ap_increment_above_the_constant_is_reported():
    budgets = {"tight": _board(sta=40000, ap=40000 + 16385)}
    assert netledger.ap_increment_violations(budgets, 16384) == [
        "tight: the AP costs 16385 B over the station, above the pre-flight "
        "WIFI_AP_MIN_FREE_INTERNAL 16384 B"]
    assert netledger.ap_increment_violations({"ok": _board(40000, 40000 + 16384)}, 16384) == []


def test_a_psram_board_and_an_estimate_do_not_count():
    assert netledger.ap_increment_violations({"p": _board(1, 99999, psram=8388608)}, 16384) == []
    assert netledger.ap_increment_violations(
        {"e": _board(1, 99999, ap_source="estimate")}, 16384) == []
    assert netledger.ap_increment_violations({"n": {"psram": {"value": 0}}}, 16384) == []


def test_rambudget_models_the_init_pre_flight_from_the_same_file():
    text = _git("show", f":{rambudget.DRV_WIFI_C}")
    assert rambudget.WIFI_MIN_FREE_INTERNAL == rambudget.drv_wifi_constant(
        "WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT", text)
    assert rambudget.WIFI_MIN_LARGEST_BLOCK == rambudget.drv_wifi_constant(
        "WIFI_INIT_MIN_LARGEST_BLOCK", text)
    source = _git("show", ":tools/dbt/rambudget.py")
    assert not re.search(r"^WIFI_MIN_\w+\s*=\s*\d+", source, re.MULTILINE), \
        "rambudget.py copies a drv_wifi.c constant by hand"
