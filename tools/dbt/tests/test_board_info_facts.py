"""SETTINGS-03 AC5 — the capability facts /board.info reports come from board.yaml.

The kernel writes `sd_slot`, `battery`, `wifi` and `backlight` from always-defined
0/1 macros in board_config.h. Regenerated under tmp_path (regenerated_root), never
read from boards/ (LEG-38); the derivation rules (Q4) are restated here from the
tracked board.yaml, not borrowed from board_facts.
"""

import re
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

MACROS = {
    "sd_slot": "DUNEOS_HAS_SD",
    "battery": "DUNEOS_HAS_BATTERY",
    "wifi": "DUNEOS_HAS_WIFI",
    "backlight": "DUNEOS_HAS_BACKLIGHT",
}

PINNED = {
    "m5stack-cardputer":     (1, 1, 1, 1),
    "lilygo-t-embed-cc1101": (1, 1, 1, 1),
    "esp32s3-qemu":          (0, 0, 0, 0),
    "esp32s3-qemu-psram":    (0, 0, 0, 0),
    "kincony-A16":           (0, 0, 1, 0),
}

BOARDS = sorted(p.parent.name for p in (REPO_ROOT / "boards").glob("*/board.yaml"))


def _facts(root, board):
    text = (root / "boards" / board / "board_config.h").read_text(encoding="utf-8")
    out = {}
    for key, macro in MACROS.items():
        found = re.findall(rf"^#define\s+{macro}\s+(\S+)\s*$", text, re.M)
        assert len(found) == 1, (board, macro, found)
        assert found[0] in ("0", "1"), (board, macro, found[0])
        out[key] = int(found[0])
    return out


def _from_yaml(board):
    y = yaml.safe_load((REPO_ROOT / "boards" / board / "board.yaml").read_text(
        encoding="utf-8"))["board"]
    disp = y.get("display")
    return {
        "sd_slot": int(bool(y.get("has_sd", True))),
        "battery": int(bool(y.get("battery"))),
        "wifi": int(y.get("wifi") is True or isinstance(y.get("wifi"), dict)),
        "backlight": int(bool(disp) and int(disp.get("bl_pin", -1)) >= 0),
    }


@pytest.mark.parametrize("board", BOARDS)
def test_every_board_defines_the_four_capability_facts(regenerated_root, board):
    assert set(_facts(regenerated_root, board)) == set(MACROS)


@pytest.mark.parametrize("board,expected", sorted(PINNED.items()))
def test_pinned_board_capability_values(regenerated_root, board, expected):
    got = _facts(regenerated_root, board)
    assert tuple(got[k] for k in MACROS) == expected


@pytest.mark.parametrize("board", BOARDS)
def test_capability_values_follow_board_yaml(regenerated_root, board):
    assert _facts(regenerated_root, board) == _from_yaml(board)
