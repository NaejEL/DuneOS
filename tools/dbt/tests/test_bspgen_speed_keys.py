"""board.yaml's speed keys: flash_read, flash_mhz, optimize, asserts.

Each selects one ESP-IDF choice, is refused where the chip or the flash cannot take it, and leaves
the generated fragment alone when it is absent.
"""

import importlib.util
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, sdkconfig_check  # noqa: E402

_spec = importlib.util.spec_from_file_location("duneos_bspgen_speed", REPO_ROOT / "tools" / "duneos-bspgen.py")
BSPGEN = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(BSPGEN)

VALUES = [(key, value, sym) for key, values in board_facts.SPEED_CHOICES.items() for value, sym in values.items()]


def _board(cpu="esp32s3", **extra):
    return {"name": "testboard", "cpu": cpu, "flash_size_mb": 8, **extra}


def _declared(**extra):
    return sdkconfig_check.parse_sdkconfig(BSPGEN.generate_sdkconfig_board(_board(**extra)))


def _refused(capsys, **extra):
    with pytest.raises(SystemExit):
        BSPGEN.validate_speed_keys(_board(**extra), Path("board.yaml"))
    return capsys.readouterr().err


@pytest.mark.parametrize("key, value, sym", VALUES)
def test_a_value_selects_its_choice_and_nothing_else(key, value, sym):
    BSPGEN.validate_speed_keys(_board(**{key: value}), Path("board.yaml"))
    plain, keyed = _declared(), _declared(**{key: value})
    assert {s: v for s, v in keyed.items() if plain.get(s) != v} == {sym: "y"}
    assert set(plain) <= set(keyed)


@pytest.mark.parametrize("key, value", [
    ("flash_read", "quad"), ("flash_read", True), ("flash_mhz", 120), ("flash_mhz", "80"), ("flash_mhz", 80.0),
    ("optimize", "fast"), ("optimize", ["size"]), ("asserts", False), ("asserts", None),
])
def test_a_wrong_value_is_refused_by_name(capsys, key, value):
    err = _refused(capsys, **{key: value})
    assert f"{key} must be" in err


@pytest.mark.parametrize("extra, said", [
    ({"flash_read": "qio", "flash_mode": "octal"}, "octal"),
    ({"flash_read": "qio", "kconfig": ["CONFIG_ESPTOOLPY_OCT_FLASH=y"]}, "octal"),
    ({"flash_mhz": 80, "cpu": "esp32h2"}, "esp32h2"),
    ({"flash_mhz": 80, "cpu": "esp32p4", "chip_rev_min": "0.0"}, "chip_rev_min"),
    ({"flash_mhz": 40, "cpu": "esp32", "kconfig": ["CONFIG_SPIRAM_SPEED_80M=y"]}, "PSRAM"),
    *[({key: value, "cpu": "rp2350"}, "rp2350") for key, value, _ in VALUES],
])
def test_a_target_that_cannot_take_it_is_refused(capsys, extra, said):
    err = _refused(capsys, **extra)
    assert said in err and next(k for k in extra if k in board_facts.SPEED_CHOICES) in err


@pytest.mark.parametrize("extra", [
    {"flash_read": "qio", "flash_mode": "quad", "flash_mhz": 80},
    {"flash_mhz": 80, "cpu": "esp32p4", "chip_rev_min": "1.0"},
    {"flash_mhz": 80, "cpu": "esp32", "kconfig": ["CONFIG_SPIRAM_SPEED_80M=y"]},
])
def test_a_target_that_can_is_accepted(extra):
    BSPGEN.validate_speed_keys(_board(**extra), Path("board.yaml"))


@pytest.mark.parametrize("entry, key", [
    *[(f"{sym}=y", key) for key, _, sym in VALUES],
    ("CONFIG_ESPTOOLPY_FLASHMODE_QOUT=y", "flash_read"), ('CONFIG_ESPTOOLPY_FLASHMODE="qio"', "flash_read"),
    ("CONFIG_ESPTOOLPY_FLASHFREQ_120M=y", "flash_mhz"), ("CONFIG_COMPILER_OPTIMIZATION_NONE=y", "optimize"),
    ("# CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_ENABLE is not set", "asserts"),
])
def test_a_raw_entry_is_sent_to_its_key(capsys, entry, key):
    assert f"typed key {key}" in _refused(capsys, kconfig=[entry])


def test_taking_a_key_away_refuses_the_old_build_directory():
    said = "\n".join(f"{sym}=y" for _, _, sym in VALUES)
    chosen = "\n".join(f"# default:\n{sym}=y" for _, _, sym in VALUES)
    assert {c[0] for c in sdkconfig_check.find_left_choices({}, said)} == {sym for _, _, sym in VALUES}
    assert sdkconfig_check.find_left_choices({}, chosen) == []
    assert sdkconfig_check.find_left_choices(dict.fromkeys((sym for _, _, sym in VALUES), "y"), said) == []
