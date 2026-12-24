"""The exec overflow bounds the loader compiles are the figures the size gate reads."""

import re
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[3]


def _figure(board: str) -> int:
    data = yaml.safe_load((ROOT / "boards" / board / "ram_budget.yaml").read_text(encoding="utf-8"))
    return data["exec_overflow_max"]["value"]


def test_the_cardputer_gate_reads_the_kconfig_default_of_the_s3_overflow():
    kconfig = (ROOT / "kernel/duneos_loader/Kconfig").read_text(encoding="utf-8")
    block = kconfig[kconfig.index("config DUNEOS_EXEC_OVERFLOW_KB"):]
    default = int(re.search(r"default (\d+)", block).group(1))
    assert _figure("m5stack-cardputer") == default * 1024


def test_the_m5_core_gate_reads_the_loaders_overflow_bound():
    loader = (ROOT / "kernel/duneos_loader/src/loader.c").read_text(encoding="utf-8")
    bound = int(re.search(r"#define EXEC_OVERFLOW_MAX\s+(\d+)u", loader).group(1))
    assert _figure("m5stack-core") == bound
