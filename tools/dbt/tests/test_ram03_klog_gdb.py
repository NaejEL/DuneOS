"""RAM-03: the QEMU GDB report reads klog.c's ring by symbol name; a rename in
klog.c must break this test, not the post-mortem on the day it is needed."""

import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402

GDB_WORDS = {"print", "sizeof", "dump", "binary", "memory", "char"}


def test_gdb_report_names_klog_symbols():
    commands = ESP_IDF.klog_gdb_commands(Path("ring.bin"))
    kernel = REPO_ROOT / "kernel/duneos_kernel"
    root_source = (kernel / "src/klog.c").read_text()
    # Member names (`hdr`, `write_abs`, `data`) are declared in klog_ring.h.
    member_source = (kernel / "include/duneos/klog_ring.h").read_text()
    in_klog = set(re.findall(r"[A-Za-z_]\w*", root_source))
    in_source = in_klog | set(re.findall(r"[A-Za-z_]\w*", member_source))

    names: set[str] = set()
    for cmd in commands:
        words = cmd.split()
        if words[:3] == ["dump", "binary", "memory"]:
            cmd = " ".join(words[4:])
        names |= set(re.findall(r"[A-Za-z_]\w*", cmd))
    names -= GDB_WORDS

    assert "s_klog_store" in names
    assert "s_klog_store" in in_klog
    missing = sorted(n for n in names if n not in in_source)
    assert not missing, f"klog.c has no identifier {missing}"
