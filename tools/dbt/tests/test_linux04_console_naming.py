"""/dev/klog is /dev/kmsg and the CDC console is /dev/ttyGS0, with no alias left behind
(ADR 019). The PC-side serial device in tests/board/*.yaml is a different thing and stays.

Read from the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

RETIRED = re.compile(r"/dev/klog\b|/dev/ttyUSB0\b")

# Where the old names legitimately survive: the PC's own serial device (the M5Stack
# Core's CP2104, tools and their tests), history (ADRs, changelog, specs, the
# roadmap) and the tests that assert the retirement.
ALLOWED_PREFIXES = (
    "tests/board/", "specs/", "project/", "docs/adr/", "docs/backlog.md", "CHANGELOG.md",
    "ROADMAP.md", "CLAUDE.md", ".knowledge/", "third_party/", "tools/netref/",
)
ALLOWED_FILES = {
    "tests/host/test_fs_perm.c",
    "docs/user/flashing.md",   # the PC's own /dev/ttyUSB0 (CP2104 bridge)
    "tools/dbt/tests/test_linux04_console_naming.py",
    "kernel/duneos_kernel/include/duneos/abi.h",   # the v19 history line
    "docs/dev/abi.md",                             # the v19 history line
    "tools/dbt/cli.py", "tools/dbt/tui.py",
}
PC_SIDE_TESTS = re.compile(r"tools/dbt/tests/test_(serial_ports|board_reset|flash_reset_per_class|"
                           r"net_ram_04_tooling|serialtarget)\.py")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def tracked():
    return git("ls-files").splitlines()


def test_no_in_tree_user_of_the_retired_node_names():
    offenders = []
    for path in tracked():
        if path.startswith(ALLOWED_PREFIXES) or path in ALLOWED_FILES or PC_SIDE_TESTS.fullmatch(path):
            continue
        if not path.endswith((".c", ".h", ".py", ".md", ".yaml", ".yml", ".txt", ".cmake", "Kconfig")):
            continue
        try:
            text = blob(path)
        except IndexError:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if RETIRED.search(line):
                offenders.append(f"{path}:{number}: {line.strip()}")
    assert offenders == []


def test_board_usb_paths_untouched():
    """`--usb /dev/ttyUSB0` / `--port /dev/ttyUSB0` name the PC's serial device."""
    scripts = [p for p in tracked() if p.startswith("tests/board/") and p.endswith(".yaml")]
    host_paths = []
    for path in scripts:
        for line in blob(path).splitlines():
            if re.search(r"--(usb|port)\s+/dev/tty", line):
                host_paths.append((path, line))
                assert "/dev/ttyGS0" not in line, (path, line)
                assert "/dev/ttyUSB0" in line, (path, line)
    assert len(host_paths) >= 11


def test_the_kernel_serves_the_new_names():
    cdc = blob("kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c")
    assert '.name  = "ttyGS0"' in cdc
    klog = blob("kernel/duneos_kernel/src/drivers/drv_klog.c")
    assert '.name  = "kmsg"' in klog
    perm = blob("kernel/duneos_kernel/src/fs_perm.c")
    assert '"ttyGS"' in perm and '"kmsg"' in perm
    assert '"ttyUSB"' not in perm and '"klog"' not in perm
