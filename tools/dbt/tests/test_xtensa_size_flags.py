"""SDK-SLIM-01, FIT-01 - the code-size compile flags of an Xtensa app.

The first three flags were measured on the CardPuter's launcher, settings and files
(ADR 022 addendum). RISC-V apps are not measured and keep the plain flags.
"""

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import constants  # noqa: E402
from dbt.toolchain import esp_idf  # noqa: E402

XTENSA = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3", "name": "fixture"}}
RISCV = {"board": {"arch": "riscv32", "cpu": "esp32c3", "name": "fixture"}}
SIZE_FLAGS = ("-mno-target-align", "-fno-jump-tables", "-fno-tree-sra",
              "-fno-cse-follow-jumps", "-fno-move-loop-invariants", "-fno-tree-tail-merge",
              "-fno-tree-dominator-opts", "-fno-tree-loop-im")


def test_an_xtensa_app_is_compiled_for_size():
    flags = esp_idf.cflags(XTENSA)
    assert set(SIZE_FLAGS) <= set(flags)
    assert len(SIZE_FLAGS) == 8
    assert tuple(constants.CFLAGS_XTENSA_SIZE) == SIZE_FLAGS


def test_a_riscv_app_keeps_the_plain_flags():
    flags = esp_idf.cflags(RISCV)
    assert not set(SIZE_FLAGS) & set(flags)
