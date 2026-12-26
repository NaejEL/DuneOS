"""SCHED-02: the Arm port's hard-coded guard size is the core's.

The Cortex-M33 port keeps a task's stack limit (PSPLIM) above the guard words of lib/sched/dsched.c and, until the
core has its own stack-fault entry, writes into the first of them to report an overflow
(dsched_arm_stack_fault). It cannot include a private macro of the core, so the figure is repeated in the port
header; this test fails when the two differ.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _define(text: str, name: str) -> int:
    m = re.search(rf"^#define\s+{name}\s+(0x[0-9A-Fa-f]+|\d+)u?\b", text, re.M)
    assert m, f"{name} is not defined"
    return int(m.group(1), 0)


def test_arm_guard_bytes_are_the_cores_guard_words():
    header = _show("lib/sched/include/duneos/dsched.h")
    port = _show("arch/arm_cortex_m/sched/dsched_armv8m.h")
    if "DSCHED_STACK_GUARD_BYTES" in header:
        # The core publishes its guard: the port takes it, and this holds the two public names together.
        assert "#define DSCHED_ARM_GUARD_BYTES   DSCHED_STACK_GUARD_BYTES" in port
        assert re.search(r"^#define\s+DSCHED_STACK_GUARD_BYTES\s+\(DSCHED_STACK_GUARD_WORDS \* 4u\)", header, re.M)
        assert _define(header, "DSCHED_STACK_GUARD_WORDS") > 0
        return
    core = _show("lib/sched/dsched.c")
    assert _define(port, "DSCHED_ARM_GUARD_BYTES") == _define(core, "GUARD_WORDS") * 4


def test_arm_switch_reserve_holds_the_saved_context():
    port = _show("arch/arm_cortex_m/sched/dsched_armv8m.h")
    guard = _define(port, "DSCHED_ARM_GUARD_BYTES")
    reserve = _define(port, "DSCHED_ARM_SWITCH_RESERVE")
    # PSPLIM, r4-r11, EXC_RETURN and s16-s31: 26 words.
    assert reserve >= 26 * 4
    assert (guard + reserve) % 8 == 0
