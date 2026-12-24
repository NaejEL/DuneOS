"""The kernel's mount table holds every mount a board makes at once.

A mount past the table is refused with ENOSPC: /proc was the one lost on a board with a card,
the day /run was added, and `ps` and `free` failed. No host suite boots a board with a card.
"""
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def _tracked(pattern: str) -> dict[str, str]:
    names = subprocess.run(["git", "-C", str(ROOT), "ls-files", pattern], capture_output=True,
                           text=True, check=True).stdout.split()
    return {n: subprocess.run(["git", "-C", str(ROOT), "show", f":{n}"], capture_output=True,
                              text=True, check=True).stdout for n in names}


def _mounts(sources: dict[str, str]) -> int:
    """One per call of duneos_vfs_mount_native() (each site mounts one point) and one per console point."""
    calls = sum(len(re.findall(r"[=;{(]\s*duneos_vfs_mount_native\(", s)) for s in sources.values())
    console = re.search(r"s_console_points\[\]\s*=\s*\{(.*?)\};", "".join(sources.values()), re.S)
    return calls + len(re.findall(r'"/', console[1]))


def test_the_mount_table_holds_every_mount_of_a_board_with_a_card():
    sources = _tracked("kernel/duneos_kernel/src/*.c") | _tracked("kernel/duneos_kernel/src/vfs/*.c")
    header = _tracked("kernel/duneos_kernel/include/duneos/vfs_mount.h")
    size = int(re.search(r"#define DUNEOS_VFS_MOUNT_MAX\s+(\d+)", "".join(header.values()))[1])
    mounts = _mounts(sources)
    assert mounts >= 13, "the count no longer finds the mounts"
    assert mounts <= size, f"{mounts} mounts for a table of {size}"


def test_the_count_sees_a_mount_added():
    sources = {"a.c": 'int rc = duneos_vfs_mount_native("/x", &b, NULL);\n if (rc) rc = duneos_vfs_mount_native("/y", &b, 0);\n',
               "c.c": 'static const char *const s_console_points[] = {\n "/dev/a", "/dev/b",\n};'}
    assert _mounts(sources) == 4


def test_df_reads_as_many_mounts_as_the_kernel_holds():
    """`df` calls a full table truncated and fails: eight entries, eight file systems, exit 1."""
    df = _tracked("apps/system/bin/df/df.c")["apps/system/bin/df/df.c"]
    header = "".join(_tracked("kernel/duneos_kernel/include/duneos/vfs_mount.h").values())
    kernel = int(re.search(r"#define DUNEOS_VFS_MOUNT_MAX\s+(\d+)", header)[1])
    assert int(re.search(r"#define DF_MAX_MOUNTS\s+(\d+)", df)[1]) >= kernel
