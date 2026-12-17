"""Phase 28.5 (ADR 065): the boot core reaches no SDK, and there is one app_main.

Read from the git index (LEG-38). The core is the one source every SDK's entry
compiles; an SDK name in it would be the first thing a second SDK has to cut out.
"""

import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import port_inventory as pi  # noqa: E402

CORE = "kernel/duneos_boot/duneos_boot.c"
ENTRY_DIR = "platform/esp_idf/"

STD_HEADERS = {
    "errno.h", "fcntl.h", "stdbool.h", "stdint.h", "stdio.h", "stdlib.h",
    "string.h", "sys/stat.h", "unistd.h",
}

FORBIDDEN = re.compile(
    r"\besp_\w+|\bESP_\w+|\bgpio_set_\w+|\b(?:x|v|ux|pv)Task\w*|\bpd[A-Z]\w*"
    r"|\bStackType_t\b|\bCONFIG_ESP\w*|\bCONFIG_IDF\w*|\bapp_main\b")

_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*([<"])([^>"]+)[>"]', re.M)

BOOT_CALLS = ("duneos_vfs_init", "duneos_loader_init", "duneos_loader_scan",
              "duneos_supervisor_init", "duneos_supervisor_launch",
              "duneos_init_load", "duneos_init_run")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def tracked(*dirs, suffix=".c"):
    return [p for p in git("ls-files", "--", *dirs).splitlines() if p.endswith(suffix)]


def violations(text):
    found = []
    for kind, name in _INCLUDE.findall(text):
        ok = (name.startswith("duneos/") or name == "board_config.h"
              or (kind == "<" and name in STD_HEADERS))
        if not ok:
            found.append(f"include {name}")
    found += [f"scan {k}: {v}" for k, v in pi.scan_text(CORE, text).items()]
    body = pi.strip_c_comments(text)
    found += [f"identifier {m.group(0)}" for m in FORBIDDEN.finditer(body)]
    return found


def test_the_boot_core_names_no_sdk():
    assert violations(blob(CORE)) == []


def test_a_planted_sdk_include_is_refused():
    planted = blob(CORE).replace('#include "duneos/abi.h"',
                                 '#include "duneos/abi.h"\n#include "esp_system.h"', 1)
    assert planted != blob(CORE)
    assert any("esp_system.h" in v for v in violations(planted))


def test_a_planted_rtos_call_is_refused():
    planted = blob(CORE).replace("duneos_meminfo_mark(0);",
                                 "duneos_meminfo_mark(0);\n    vTaskDelay(1);", 1)
    assert planted != blob(CORE)
    assert any("vTaskDelay" in v for v in violations(planted))


def test_no_file_outside_the_sdk_directory_defines_app_main():
    definition = re.compile(r"^[ \t]*(?:void|int)[ \t]+app_main[ \t]*\(", re.M)
    offenders = [p for p in tracked("kernel", "arch", "lib", "libdune")
                 if definition.search(pi.strip_c_comments(blob(p)))]
    assert offenders == []


def test_exactly_one_sdk_file_defines_app_main_and_only_calls_the_core():
    definition = re.compile(r"^[ \t]*void[ \t]+app_main[ \t]*\(", re.M)
    files = [p for p in tracked("platform") if p.startswith(ENTRY_DIR)
             and definition.search(pi.strip_c_comments(blob(p)))]
    assert len(files) == 1
    body = pi.strip_c_comments(blob(files[0]))
    assert "duneos_boot_run(" in body
    assert not [c for c in BOOT_CALLS if c in body]


def test_the_old_main_directory_is_gone():
    assert git("ls-files", "main/").strip() == ""
