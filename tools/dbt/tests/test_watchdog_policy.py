"""BRICK-01 — the watchdog policy is project-wide and no board can undo it.

The declared config is built the way CMake builds it: the tracked
sdkconfig.defaults, then the sdkconfig.board bspgen regenerates into tmp_path
(regenerated_root). No gitignored file is read.
"""

import importlib.util
import sys
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import sdkconfig_check  # noqa: E402

TRACKED_DEFAULTS = REPO_ROOT / "sdkconfig.defaults"

REQUIRED = {
    "CONFIG_ESP_TASK_WDT_EN": "y",
    "CONFIG_ESP_TASK_WDT_PANIC": "y",
    "CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT": "y",
    "CONFIG_ESP_INT_WDT": "y",
}
IDLE_CHECKS = ("CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0",
               "CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1")


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

BASE_BOARD = {
    "name": "testboard",
    "cpu": "esp32s3",
    "flash_size_mb": 8,
    "uart": [{"id": 0, "tx_pin": 43, "rx_pin": 44, "default_baud": 115200}],
}


STAYS_ENABLED = IDLE_CHECKS + ("CONFIG_ESP_TASK_WDT_INIT",
                               "CONFIG_ESP_INT_WDT_CHECK_CPU1")


def policy_violations(declared: dict) -> list:
    """What a merged declared config does to the watchdog policy.

    Kconfig resolves a legacy spelling through sdkconfig.rename, so the later
    entry of a renamed pair wins exactly as it would in the build.
    """
    declared = {BSPGEN.canonical_kconfig_symbol(sym): val
                for sym, val in declared.items()}
    bad = [f"{sym}={want} missing or overridden"
           for sym, want in REQUIRED.items() if declared.get(sym) != want]
    bad += [f"{sym} disabled" for sym in STAYS_ENABLED
            if declared.get(sym) == sdkconfig_check.NOT_SET]
    bad += [f"{sym} set" for sym, val in declared.items()
            if val != sdkconfig_check.NOT_SET
            and (sym == "CONFIG_ESP_SYSTEM_PANIC_PRINT_HALT"
                 or sym.startswith("CONFIG_ESP_SYSTEM_PANIC_GDBSTUB"))]
    return bad


def _boards() -> list:
    return sorted(p.parent.name for p in (REPO_ROOT / "boards").glob("*/board.yaml"))


def test_defaults_carry_the_watchdog_policy():
    declared = sdkconfig_check.parse_sdkconfig(
        TRACKED_DEFAULTS.read_text(encoding="utf-8"))
    assert policy_violations(declared) == []


@pytest.mark.parametrize("board", _boards())
def test_every_board_keeps_the_watchdog_policy(board, regenerated_root):
    declared = sdkconfig_check.declared_config([
        regenerated_root / "sdkconfig.defaults",
        regenerated_root / "boards" / board / "sdkconfig.board",
    ])
    assert policy_violations(declared) == []


def test_the_predicate_catches_each_way_to_break_the_policy():
    good = sdkconfig_check.parse_sdkconfig(
        TRACKED_DEFAULTS.read_text(encoding="utf-8"))
    for text in ("CONFIG_ESP_TASK_WDT_PANIC=n",
                 "# CONFIG_ESP_INT_WDT is not set",
                 "CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1=n",
                 "CONFIG_ESP_SYSTEM_PANIC_PRINT_HALT=y",
                 "CONFIG_ESP_SYSTEM_PANIC_GDBSTUB=y",
                 "CONFIG_ESP_TASK_WDT_INIT=n",
                 "CONFIG_TASK_WDT_PANIC=n",
                 "CONFIG_INT_WDT=n",
                 "CONFIG_ESP_INT_WDT_CHECK_CPU1=n",
                 "CONFIG_ESP32S3_PANIC_PRINT_HALT=y"):
        merged = {**good, **sdkconfig_check.parse_sdkconfig(text)}
        assert policy_violations(merged), text


@pytest.mark.parametrize("entry", [
    "CONFIG_ESP_TASK_WDT_PANIC=n",
    " CONFIG_ESP_TASK_WDT_EN = n",
    "# CONFIG_ESP_INT_WDT is not set",
    "CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0=n",
    "CONFIG_ESP_TASK_WDT_TIMEOUT_S=60",
    "CONFIG_ESP_SYSTEM_PANIC_PRINT_HALT=y",
    "CONFIG_ESP_TASK_WDT_INIT=n",
    "CONFIG_TASK_WDT_PANIC=n",
    "CONFIG_TASK_WDT=n",
    "CONFIG_ESP_TASK_WDT=n",
    "CONFIG_INT_WDT=n",
    "CONFIG_ESP_INT_WDT_CHECK_CPU1=n",
    "CONFIG_INT_WDT_CHECK_CPU1=n",
    "CONFIG_TASK_WDT_CHECK_IDLE_TASK_CPU1=n",
    "CONFIG_ESP32S3_PANIC_PRINT_HALT=y",
    "CONFIG_ESP32_PANIC_GDBSTUB=y",
])
def test_bspgen_refuses_a_raw_kconfig_override_of_the_policy(entry, capsys):
    board = dict(BASE_BOARD)
    board["kconfig"] = [entry]
    with pytest.raises(SystemExit):
        BSPGEN.generate_sdkconfig_board(board)
    assert "watchdog policy" in capsys.readouterr().err


def test_bspgen_still_accepts_an_unrelated_raw_entry():
    board = dict(BASE_BOARD)
    board["kconfig"] = ["CONFIG_ESP_INT_WDT_TIMEOUT_MS=3000"]
    assert "CONFIG_ESP_INT_WDT_TIMEOUT_MS=3000" in BSPGEN.generate_sdkconfig_board(board)


def test_app_wdt_timeouts_stay_below_the_task_watchdog():
    declared = sdkconfig_check.parse_sdkconfig(
        TRACKED_DEFAULTS.read_text(encoding="utf-8"))
    limit_ms = int(declared["CONFIG_ESP_TASK_WDT_TIMEOUT_S"]) * 1000
    seen = 0
    for path in sorted((REPO_ROOT / "apps").glob("*/*/duneos.yaml")):
        manifest = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
        timeout = int(manifest.get("wdt_timeout_ms", 0) or 0)
        if timeout > 0:
            seen += 1
            assert timeout < limit_ms, f"{path.parent.name}: {timeout} ms >= {limit_ms} ms"
    assert seen >= 1


def test_test_hang_has_no_supervisor_watchdog_and_no_release_profile():
    manifest = yaml.safe_load(
        (REPO_ROOT / "apps" / "user" / "test_hang" / "duneos.yaml")
        .read_text(encoding="utf-8"))
    assert "wdt_timeout_ms" not in manifest and "heap_size" not in manifest
    for profile in (REPO_ROOT / "profiles").glob("*-release/profile.yaml"):
        listed = expand_doc(yaml.safe_load(profile.read_text(encoding="utf-8")))
        assert "test_hang" not in (listed.get("apps_flash", []) + listed.get("apps_sd", []))
