"""The ioctls and nodes LINUX-04 retired have no user left in the tree (ADR 084).

Read from the git index (LEG-38). History (ADRs, changelog, specs, the roadmap) and the
tests that assert the retirement name the old interfaces on purpose.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

RETIRED = re.compile(
    r"\bGPIOCHIP_(SET_DIR|GET_VALUE|SET_VALUE|SET_PULL|SET_IRQ)\b"
    r"|\bgpio_req_t\b"
    r"|\bBATTERY_GET_INFO\b"
    r"|/dev/battery0\b"
    r"|\bBACKLIGHT_(GET|SET)\b"
    r"|/dev/backlight0\b"
    r"|\bDUNEOS_SIOCGDEFROUTE\b"
)

ALLOWED_PREFIXES = (
    "specs/", "project/", "docs/adr/", "docs/backlog.md", "CHANGELOG.md", "ROADMAP.md",
    "CLAUDE.md", ".knowledge/", "third_party/",
)
ALLOWED_FILES = {
    "tests/host/test_fs_perm.c",
    "kernel/duneos_kernel/include/duneos/abi.h",
    "docs/dev/abi.md",
    "tools/dbt/tests/test_linux04_no_old_ioctls.py",
    "tools/dbt/tests/test_battery_snapshot_path.py",
}
SUFFIXES = (".c", ".h", ".py", ".md", ".yaml", ".yml", ".txt", ".cmake", "Kconfig")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def test_no_in_tree_user_of_a_retired_interface():
    offenders = []
    for path in git("ls-files").splitlines():
        if path.startswith(ALLOWED_PREFIXES) or path in ALLOWED_FILES or not path.endswith(SUFFIXES):
            continue
        try:
            text = blob(path)
        except IndexError:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if RETIRED.search(line):
                offenders.append(f"{path}:{number}: {line.strip()}")
    assert offenders == []


def test_the_replacements_exist():
    gpio = blob("kernel/duneos_kernel/include/duneos/gpio_ioctl.h")
    assert "GPIO_V2_GET_LINE_IOCTL" in gpio
    sysfs = blob("kernel/duneos_kernel/src/vfs/vfs_sysfs.c")
    assert "power_supply" in sysfs and "backlight0" in sysfs
    assert "battery_pub" not in "\n".join(git("ls-files", "apps/system").splitlines())
