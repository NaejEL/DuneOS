"""SHELL-SPAWN-01 board-run regressions, read from the git index (never the
working tree, never a gitignored artefact).

1. A bin's `open("/tmp/.exec_args")` reaches the kernel through the API table
   (libdune -> api_open) as well as through the symbol table (duneos_open); both
   must serve the per-child args file, or a spawned bin sees no argv at all.
2. `sizeof(p)` of a `char *p` is the pointer size: it truncated the redirection
   target of `echo x > /tmp/f` to three characters.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _tracked_text(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_both_open_paths_serve_the_per_child_args_file():
    for path in ("kernel/duneos_kernel/src/api.c",
                 "kernel/duneos_kernel/src/symbols.c"):
        assert "duneos_supervisor_child_args_open(" in _tracked_text(path), path


def test_shell_cmds_never_takes_sizeof_a_char_pointer():
    src = _tracked_text("apps/system/shell_core/shell_cmds.c")
    pointers = set(re.findall(r"\bchar\s*\*\s*(\w+)\s*(?:=|;)", src))
    arrays = set(re.findall(r"\bchar\s+(\w+)\s*\[", src))
    bad = [n for n in sorted(pointers - arrays)
           if re.search(rf"sizeof\(\s*{n}\s*\)", src)]
    assert not bad, f"sizeof of a char pointer: {bad}"
