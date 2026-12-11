"""WIFISCAN-01 — the `wifi` marker capability: resolution, `requires` check
and manifest validation (AC8).

Board configs are dicts built here, shaped like a board.yaml (sections under
`board:`), so nothing depends on one machine's working tree (LEG-38).
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, requires  # noqa: E402

SDK = REPO_ROOT / "sdk"


def _board(**extra):
    return {"board": {"name": "testboard", "cpu": "esp32s3",
                      "display": {"driver": "st7789"}, **extra}}


WIFI_BOARD = _board(wifi=True)
NO_WIFI_BOARD = _board(wifi=False)


def test_wifi_is_a_marker_capability():
    spec = capabilities.CAPABILITY_MAP["wifi"]
    assert spec["board_key"] == ["wifi"]
    assert spec["sources"] == []


def test_board_with_wifi_resolves_it():
    assert capabilities.resolve(["wifi"], WIFI_BOARD, SDK) == []
    assert capabilities.unavailable(["display", "wifi"], WIFI_BOARD) is None


@pytest.mark.parametrize("board", [NO_WIFI_BOARD, _board()])
def test_board_without_wifi_is_capability_missing(board):
    with pytest.raises(capabilities.CapabilityMissing, match="wifi"):
        capabilities.resolve(["display", "wifi"], board, SDK)


def test_requires_wifi_met_and_unmet():
    manifest = {"requires": {"wifi": True}}
    assert requires.unmet(manifest, WIFI_BOARD) == []
    problems = requires.unmet(manifest, NO_WIFI_BOARD)
    assert len(problems) == 1 and "wifi" in problems[0]


def test_validate_requires_knows_wifi(capsys):
    requires.validate_requires({"wifi": True})
    err = capsys.readouterr().err
    assert "unknown key" not in err
    assert "not checked" not in err
