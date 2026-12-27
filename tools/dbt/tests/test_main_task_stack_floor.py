"""Every board that declares `main_task_stack` keeps the boot-stack floor (STACK-01).

Reads tracked board.yaml files only. The peaks are hardware measurements; a board
that declares a stack with no recorded peak fails rather than passing unmeasured.
"""

from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

TASK_EXTRA_STACK_SIZE = 512  # ESP-IDF adds it to the Kconfig value; picolibc build
FLOOR_FREE_BYTES = 844       # LEG-05 / LEG-41 worst measured free margin

# Worst measured main_task peak (bytes): M from the release-profile run on main of
# 2026-12-18 (4532/4436/4452), T from the EDIT-01 board run of 2026-12-18
# (4520/4600/4536; Phase 28.5 on 2026-12-17 4488/4552/4504; M then
# 4500/4452/4420; before it 4468 and 4456, and 4388 and 4392 on 2026-12-13).
# G from the first Guition run of 2026-12-18, at the ESP-IDF default stack
# (3724/3724/3740 by reboot, 3660/3724/3724 by reset); with the WiFi companion brought up
# (PORT-P4-05 board run of 2026-12-19, esp_hosted's tasks are its own) 3816 and 3752 of 5632.
WORST_PEAK = {
    "m5stack-cardputer": 4532,
    "lilygo-t-embed-cc1101": 4600,
    # With `optimize: size`, three boots of 2026-12-27: 4376 each (3860 without).
    "guition-jc4880p443c": 4376,
    # M5CORE-01 board run of 2026-12-20, three boots (flash, reboot, reboot): 4288/4176/4224 of 5632.
    "m5stack-core": 4288,
    # Board runs of 2026-12-26, two boots: 4292/4308 of 5632. With `optimize: size`, 2026-12-27: 4620/4604.
    "lilygo-t-watch-2020-v1": 4620,
    # The emulator, not hardware: `dbt qemu` shell session of 2026-12-25 (BootStackPeak, one boot).
    "esp32s3-qemu": 4496,
    "esp32s3-qemu-psram": 4556,
}


# The peak is read from /proc/meminfo (BootStackPeak, bytes), the DuneOS key the kernel prints
# from the mark main_task publishes at the end of boot.
BOOT_STACK_SCRIPTS = ("tests/board/m5core-01.yaml", "tests/board/linux-02-commands.yaml")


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


def test_the_peak_is_read_from_proc_meminfo():
    for rel in BOOT_STACK_SCRIPTS:
        script = _git_show(rel)
        assert "command: cat /proc/meminfo" in script, rel
        assert "BootStackPeak" in script, rel
    assert "command: free" not in _git_show("tests/board/m5core-01.yaml")

    procfmt = _git_show("kernel/duneos_kernel/src/vfs/vfs_procfmt.c")
    assert '"BootStackTotal:"' in procfmt and '"BootStackPeak:"' in procfmt


def _git_show(rel):
    import subprocess

    return subprocess.run(["git", "show", f":{rel}"], cwd=REPO_ROOT, check=True,
                          capture_output=True, text=True).stdout
