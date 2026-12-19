"""The app-side `<duneos/board.h>` says whether the board has PSRAM.

The resident shells pick their build from it (apps/system/shell_core/shell_config.h):
a board with PSRAM runs a thin line runner and hands every scripting line to /bin/sh,
a board without keeps the whole interpreter. The fact comes from board.yaml's
`psram_size_mb`, through board_facts, never from a chip name.
"""

import re
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, boardgen   # noqa: E402

BASE = {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8}


def _macro(board: dict) -> int:
    text = boardgen.generate({"board": board}, board["name"], [])
    m = re.search(r"#define DUNEOS_HAS_PSRAM\s+(\d+)", text)
    assert m, "DUNEOS_HAS_PSRAM is always defined"
    return int(m.group(1))


@pytest.mark.parametrize("mb, want", [(0, 0), (2, 1), (8, 1)])
def test_psram_macro_follows_the_declared_size(mb, want):
    assert _macro(dict(BASE, psram_size_mb=mb)) == want
    assert board_facts.has_psram(dict(BASE, psram_size_mb=mb)) == bool(want)


def test_a_board_that_declares_no_psram_has_none():
    assert _macro(dict(BASE)) == 0


def test_shell_config_picks_a_build_from_the_macro_only():
    text = (REPO_ROOT / "apps/system/shell_core/shell_config.h").read_text()
    assert "DUNEOS_HAS_PSRAM" in text
    assert not re.search(r"esp32|s3|p4|CONFIG_IDF", text, re.IGNORECASE)
