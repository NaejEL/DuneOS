"""NET-FIX-01 - the network drivers validate an app pointer for the length they read.

`check_user_ptr(p, 1)` followed by a `strnlen` of 16 reads 15 bytes nobody
checked. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
ONE_BYTE = re.compile(r"check_(?:user|app_writable)_ptr\s*\([^;]*,\s*1\s*\)")


def test_no_one_byte_pointer_check_in_the_net_drivers():
    files = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "ls-files", "kernel/duneos_kernel/src/drivers/net"],
        capture_output=True, text=True, check=True).stdout.split()
    assert files
    bad = []
    for f in files:
        if not f.endswith((".c", ".h")):
            continue
        text = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{f}"],
                              capture_output=True, text=True, check=True).stdout
        bad += [f"{f}: {m.group(0)}" for m in ONE_BYTE.finditer(text)]
    assert not bad, bad


def test_the_pattern_matches_the_old_spelling():
    assert ONE_BYTE.search("if (!duneos_supervisor_check_user_ptr(rt->rt_dev, 1)) return")
    assert not ONE_BYTE.search("check_user_ptr(rt->rt_dev, sizeof(name))")
