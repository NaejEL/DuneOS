"""iconcache's heap pool holds the working set of the largest icon a board shows.

The pool is fixed in the manifest. A 480x800 panel shows 128 px icons, whose pixel
and alpha planes alone are 40 KiB: a pool sized for 64 px made the render fail with
"out of memory" on that board. Reads tracked files only (LEG-38).
"""

import subprocess
from pathlib import Path

import pytest
import yaml

from dbt import board_facts

REPO_ROOT = Path(__file__).resolve().parents[3]
ARENA = 8 * 1024          # ICON_ARENA_BYTES
SVG = 2048 + 1            # ICON_SVG_MAX_BYTES + 1
MANIFEST_READ = 4097      # appmeta manifest buffer


def tracked(path: str) -> str:
    out = subprocess.run(["git", "cat-file", "blob", f":{path}"], cwd=REPO_ROOT,
                         capture_output=True, text=True, check=True)
    return out.stdout


def working_set(size: int) -> int:
    return ARENA + size * size * 2 + ((size + 1) // 2) * size + SVG + MANIFEST_READ


def boards() -> list[str]:
    out = subprocess.run(["git", "ls-files", "boards/*/board.yaml"], cwd=REPO_ROOT,
                         capture_output=True, text=True, check=True).stdout.split()
    names = [Path(p).parent.name for p in out]
    return [n for n in names if board_facts.icon_sizes(board_dict(n))]


def board_dict(name: str) -> dict:
    cfg = yaml.safe_load(tracked(f"boards/{name}/board.yaml")) or {}
    return cfg.get("board") if isinstance(cfg.get("board"), dict) else cfg


MANIFEST = yaml.safe_load(tracked("apps/system/iconcache/duneos.yaml"))


@pytest.mark.parametrize("name", boards())
def test_pool_holds_the_largest_icon_of_the_board(name):
    board = board_dict(name)
    sizes = board_facts.icon_sizes(board)
    pool = MANIFEST["heap_size"]
    if board_facts.has_psram(board):
        pool = MANIFEST.get("heap_size_psram", pool)
    assert pool >= working_set(max(sizes)), (name, max(sizes), pool)


def test_the_plain_pool_keeps_its_figure():
    """The no-PSRAM boards take heap_size: raising it costs resident RAM there."""
    assert MANIFEST["heap_size"] == 28672
