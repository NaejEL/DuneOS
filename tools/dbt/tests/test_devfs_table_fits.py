"""The devfs driver table must hold every node a kernel can register.

`duneos_dev_register()` fails when the table is full, and the manually wired
USB nodes register after the whole self-registering registry, so an overflow
silently removes /dev/ttyUSB0 (and with it usb_shell) on a TinyUSB board: the
T-Embed lost its shell that way when /dev/lirc1 became the 17th of 16. Every
`duneos_dev_register()` call site in the kernel is counted as one node (the
worst case: every driver enabled), plus the nodes a board repeats per instance,
and the total must stay under the table with HEADROOM to spare. Sources are read
from the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
KERNEL = "kernel/duneos_kernel/src/"
HEADER = "kernel/duneos_kernel/include/duneos/dev_driver.h"
CALL = re.compile(r"\bduneos_dev_register\(")
# Nodes a board declares once per instance, not once per source line: gpio
# expanders and spidev chip-selects. Worst case across the tracked boards.
PER_INSTANCE_EXTRA = 6
HEADROOM = 4


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    return git("cat-file", "blob", git("ls-files", "-s", "--", path).split()[1])


def table_size():
    match = re.search(r"#define\s+DUNEOS_DEV_MAX_DRIVERS\s+(\d+)", blob(HEADER))
    assert match, "DUNEOS_DEV_MAX_DRIVERS not found"
    return int(match.group(1))


def call_sites():
    total = 0
    for path in git("ls-files", "--", KERNEL).split():
        if path.endswith(".c") and not path.endswith("/vfs_dev.c"):
            total += len(CALL.findall(blob(path)))
    return total


def fits(sites, size):
    return sites + PER_INSTANCE_EXTRA + HEADROOM <= size


def test_the_table_holds_every_registration_site_with_headroom():
    sites = call_sites()
    assert sites >= 20, f"only {sites} registration sites found: the reader is broken"
    assert fits(sites, table_size()), (
        f"{sites} registration sites (+{PER_INSTANCE_EXTRA} per-instance, "
        f"+{HEADROOM} headroom) against DUNEOS_DEV_MAX_DRIVERS {table_size()}")


def test_the_gate_is_red_when_the_table_is_one_short():
    sites = call_sites()
    need = sites + PER_INSTANCE_EXTRA + HEADROOM
    assert fits(sites, need)
    assert not fits(sites, need - 1)
