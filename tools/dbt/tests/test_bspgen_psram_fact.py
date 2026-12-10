"""REQ-01 AC2 — the PSRAM fact /board.info reports comes from board_config.h.

The kernel writes `psram: DUNEOS_PSRAM_SIZE_MB` into /board.info (ADR 045), so
the define is the fact the launcher's requires check rests on. board_config.h is
regenerated under tmp_path (regenerated_root), never read from boards/ (LEG-38).
The heap fact is measured at boot (Q1), so there is nothing static to pin for it.
"""

import re

import pytest

EXPECTED_PSRAM_MB = {
    "m5stack-cardputer": 0,
    "lilygo-t-embed-cc1101": 8,
}


@pytest.mark.parametrize("board,mb", sorted(EXPECTED_PSRAM_MB.items()))
def test_board_config_carries_the_psram_fact(regenerated_root, board, mb):
    text = (regenerated_root / "boards" / board / "board_config.h").read_text(
        encoding="utf-8")
    found = re.findall(r"^#define\s+DUNEOS_PSRAM_SIZE_MB\s+(\d+)\s*$", text, re.M)
    assert found == [str(mb)]


def test_every_board_emits_the_psram_fact(regenerated_root):
    """/board.info is written on every board now, so every board_config.h must
    define the fact it prints — a display-less board included."""
    configs = sorted((regenerated_root / "boards").glob("*/board_config.h"))
    assert configs
    for cfg in configs:
        text = cfg.read_text(encoding="utf-8")
        assert re.search(r"^#define\s+DUNEOS_PSRAM_SIZE_MB\s+\d+\s*$", text, re.M), \
            cfg.parent.name
