"""SCHED-01 (AC1): lib/sched is pure C.

The scheduler core includes only <stdint.h>, <stdbool.h>, <stddef.h> and its own headers, and names no
allocator, SDK, RTOS or chip: it is compiled in place by a simulator, a PC port and, later, a chip port, and
anything it reached for would have to exist in each. The port directories under lib/sched/port/ are the
place where such names belong and are not scanned.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

ALLOWED_STD = {"stdint.h", "stdbool.h", "stddef.h"}
OWN = re.compile(r"^(duneos/)?dsched\w*\.h$")
INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.M)

BANNED = re.compile(
    r"\b(malloc|calloc|realloc|free|aligned_alloc|strdup|"
    r"pvPortMalloc|vPortFree|heap_caps_\w+|osal_\w+|esp_\w+|ESP_\w+|duneos_\w+|"
    r"FreeRTOS\w*|xTask\w*|vTask\w*|xQueue\w*|xSemaphore\w*|portENTER_CRITICAL\w*|portEXIT_CRITICAL\w*|"
    r"xtensa\w*|XTENSA\w*|ESP32\w*|esp32\w*|riscv\w*|RISCV\w*|cortex\w*|CORTEX\w*|rp2040|rp2350|RP2350|stm32\w*|STM32\w*|"
    r"pthread_\w+|sigaction|ucontext\w*)\b")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def violations(files: dict[str, str]) -> list[str]:
    bad = []
    for path, text in sorted(files.items()):
        for kind, name in INCLUDE.findall(_strip_c(text)):
            if kind == "<" and name in ALLOWED_STD:
                continue
            if OWN.match(Path(name).name) and (kind == '"' or name.startswith("duneos/")):
                continue
            bad.append(f"{path}: #include {kind}{name}")
        for m in BANNED.finditer(_strip_c(text)):
            bad.append(f"{path}: names {m.group(0)}")
    return bad


@pytest.fixture(scope="module")
def tree() -> dict[str, str]:
    files = {}
    for line in _git("ls-files", "-s", "lib/sched").splitlines():
        meta, path = line.split("\t", 1)
        if path.startswith("lib/sched/port/"):
            continue
        if not path.endswith((".c", ".h")):
            continue
        files[path] = _git("cat-file", "blob", meta.split()[1])
    return files


def test_the_core_is_in_the_index(tree):
    names = {Path(p).name for p in tree}
    assert {"dsched.h", "dsched_port.h", "dsched_internal.h", "dsched.c", "dsched_timer.c"} <= names


def test_lib_sched_includes_only_standard_and_own_headers_and_names_nothing_foreign(tree):
    assert violations(tree) == []


@pytest.mark.parametrize("added", [
    "#include <stdlib.h>",
    "#include <string.h>",
    "#include <errno.h>",
    '#include "freertos/FreeRTOS.h"',
    '#include "osal_backend.h"',
])
def test_a_copy_with_a_foreign_include_fails(tree, added):
    mutated = dict(tree)
    mutated["lib/sched/dsched.c"] = added + "\n" + tree["lib/sched/dsched.c"]
    assert violations(mutated)


@pytest.mark.parametrize("name", ["malloc(8)", "xTaskCreate(0)", "esp_log_write(0)", "heap_caps_malloc(4, 0)"])
def test_a_copy_that_names_an_allocator_or_an_sdk_fails(tree, name):
    mutated = dict(tree)
    mutated["lib/sched/dsched.c"] = tree["lib/sched/dsched.c"] + f"\nstatic void x(void) {{ {name}; }}\n"
    assert violations(mutated)


def test_a_comment_may_name_what_the_code_does_not_use(tree):
    mutated = dict(tree)
    mutated["lib/sched/dsched.c"] = tree["lib/sched/dsched.c"] + "\n/* not malloc, not FreeRTOS */\n"
    assert violations(mutated) == []
