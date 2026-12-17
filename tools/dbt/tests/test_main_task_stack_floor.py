"""Every board that declares `main_task_stack` keeps the boot-stack floor (STACK-01).

Reads tracked board.yaml files only. The peaks are hardware measurements; a board
that declares a stack with no recorded peak fails rather than passing unmeasured.
"""

from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

TASK_EXTRA_STACK_SIZE = 512  # ESP-IDF adds it to the Kconfig value; picolibc build
FLOOR_FREE_BYTES = 844       # LEG-05 / LEG-41 worst measured free margin

# Worst measured main_task peak (bytes): the VFS S5 board run of 2026-12-17, taken
# before Phase 28.5 moved the boot into the SDK-neutral core (4388 and 4392 on
# 2026-12-13). The Phase 28.5 board run raises it if it measures higher.
WORST_PEAK = {
    "m5stack-cardputer": 4468,
    "lilygo-t-embed-cc1101": 4456,
}


def _declared():
    out = {}
    for path in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        with open(path, encoding="utf-8") as f:
            board = yaml.safe_load(f)["board"]
        if board.get("main_task_stack") is not None:
            out[path.parent.name] = board["main_task_stack"]
    return out


def test_every_declaring_board_has_a_recorded_peak():
    missing = sorted(set(_declared()) - set(WORST_PEAK))
    assert not missing, f"no measured peak recorded for {missing}"


def test_every_declaring_board_keeps_the_floor():
    declared = _declared()
    assert declared, "no board declares main_task_stack"
    for name, kconfig in declared.items():
        peak = WORST_PEAK.get(name)
        assert peak is not None, f"{name}: no measured peak recorded"
        free = kconfig + TASK_EXTRA_STACK_SIZE - peak
        assert free >= FLOOR_FREE_BYTES, (
            f"{name}: {kconfig} + {TASK_EXTRA_STACK_SIZE} - {peak} = {free} B free,"
            f" below the {FLOOR_FREE_BYTES} B floor")
