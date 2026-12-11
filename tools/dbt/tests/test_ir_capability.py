"""IR-01 — the `ir` marker capability: resolution, `requires` check and the
app-side `_board.h` block.

Board configs are dicts built here, shaped like a board.yaml (sections under
`board:`), so nothing depends on one machine's working tree (LEG-38).
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen, capabilities, requires  # noqa: E402

SDK = REPO_ROOT / "sdk"


def _board(**extra):
    return {"board": {"name": "testboard", "cpu": "esp32s3",
                      "display": {"driver": "st7789"}, **extra}}


IR_BOARD = _board(ir={"rx_pin": 1})
NO_IR_BOARD = _board()


def test_ir_is_a_marker_capability():
    spec = capabilities.CAPABILITY_MAP["ir"]
    assert spec["board_key"] == ["ir"]
    assert spec["sources"] == []


def test_board_with_ir_resolves_to_no_sources():
    assert capabilities.resolve(["ir"], IR_BOARD, SDK) == []
    assert capabilities.unavailable(["display", "ir"], IR_BOARD) is None


def test_board_without_ir_is_capability_missing():
    with pytest.raises(capabilities.CapabilityMissing, match="ir"):
        capabilities.resolve(["display", "ir"], NO_IR_BOARD, SDK)


def test_requires_ir_met_and_unmet():
    manifest = {"requires": {"ir": True}}
    assert requires.unmet(manifest, IR_BOARD) == []
    problems = requires.unmet(manifest, NO_IR_BOARD)
    assert len(problems) == 1 and "ir" in problems[0]


def test_board_header_names_the_node_only_for_the_ir_capability():
    with_ir = boardgen.generate(IR_BOARD, "testboard", ["ir"])
    assert '#define DUNEOS_IR_DEV                "/dev/lirc0"' in with_ir
    display_only = boardgen.generate(IR_BOARD, "testboard", ["display"])
    assert not any(line.startswith("#define DUNEOS_IR_")
                   for line in display_only.splitlines())
