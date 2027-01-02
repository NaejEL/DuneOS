"""The link wrap of xTaskPriorityInherit (OSAL-MUTEX-01, ADR 050 addendum) and the day it goes dead.

ESP-IDF's two-core xTaskPriorityInherit() donates a waiter's priority to a mutex holder and asks no
core to switch; osal_freertos_esp.c wraps it at link time to ask. Two things can silently end the
wrap's use: a later ESP-IDF that asks the core itself (the wrap is then redundant and should go),
and one that renames the function or stops calling it from queue.c (a `--wrap` of a symbol nobody
references links without a word, and only the target's conformance run would notice). The check
reads the pinned ESP-IDF source, when a tree is installed, and what the repository itself wires.
What is read from the tree is read from the git index (LEG-38).
"""

import os
import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
CMAKE = "kernel/duneos_kernel/CMakeLists.txt"
BACKEND = "kernel/duneos_kernel/src/osal_freertos_esp.c"
FREERTOS = "components/freertos/FreeRTOS-Kernel"

YIELDS = re.compile(r"\b(?:taskYIELD_CORE|portYIELD_CORE|prvIsYieldRequiredSMP|taskIS_YIELD_REQUIRED\w*)\b")


def blob(path):
    entry = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path],
                           capture_output=True, check=True).stdout.decode().split()
    assert entry, f"{path} is not tracked"
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", entry[1]],
                          capture_output=True, check=True).stdout.decode()


def function_body(source, name):
    """The text of the definition of `name` (a line `name(` at column 0 or after a return type,
    up to the closing brace at the same indentation), or None."""
    m = re.search(rf"^([ \t]*)(?:[A-Za-z_][\w \t\*]*\s)?{re.escape(name)}\s*\(.*?\)\s*\n\1\{{", source,
                  re.MULTILINE)
    if not m:
        return None
    end = source.find(f"\n{m.group(1)}}}", m.end())
    return source[m.start():end] if end > 0 else None


def verdict(tasks_c, queue_c):
    """'needed' while the RTOS leaves the holder's core alone and queue.c is the caller; 'redundant'
    once the function asks a core itself; 'dead' when queue.c no longer calls it."""
    body = function_body(tasks_c, "xTaskPriorityInherit")
    if body is None or "xTaskPriorityInherit(" not in queue_c:
        return "dead"
    return "redundant" if YIELDS.search(body) else "needed"


def idf_tree():
    candidates = [os.environ.get("IDF_PATH", ""), str(Path.home() / "esp" / "esp-idf-v6.1.1"),
                  str(Path.home() / ".espressif" / "v6.1.1" / "esp-idf")]
    for c in candidates:
        if c and (Path(c) / FREERTOS / "tasks.c").is_file():
            return Path(c)
    return None


TASKS_NEEDS = """
BaseType_t xTaskPriorityInherit( TaskHandle_t const pxMutexHolder )
{
    if( pxMutexHolderTCB->uxPriority < pxCurrentTCBs[ xCurCoreID ]->uxPriority )
    {
        prvAddTaskToReadyList( pxMutexHolderTCB );
    }
    return xReturn;
}
"""
TASKS_FIXED = TASKS_NEEDS.replace("prvAddTaskToReadyList( pxMutexHolderTCB );",
                                  "prvAddTaskToReadyList( pxMutexHolderTCB );\n        taskYIELD_CORE( !xCurCoreID );")
QUEUE_CALLS = "xInheritanceOccurred = xTaskPriorityInherit( pxQueue->u.xSemaphore.xMutexHolder );"


def test_the_verdict_tells_a_needed_wrap_from_a_redundant_and_a_dead_one():
    assert verdict(TASKS_NEEDS, QUEUE_CALLS) == "needed"
    assert verdict(TASKS_FIXED, QUEUE_CALLS) == "redundant"
    assert verdict(TASKS_NEEDS, "no mutex code here") == "dead"
    assert verdict(TASKS_NEEDS.replace("xTaskPriorityInherit", "xTaskPriorityBoost"), QUEUE_CALLS) == "dead"


def test_the_repository_wraps_the_function_it_defines_the_wrapper_for():
    cmake = blob(CMAKE)
    assert '"-Wl,--wrap=xTaskPriorityInherit"' in cmake
    assert re.search(r"if\(CONFIG_FREERTOS_NUMBER_OF_CORES GREATER 1 AND _osal_backend STREQUAL \"esp_idf\"\)\s*\n\s*target_link_libraries"
                     r"\(\$\{COMPONENT_LIB\} INTERFACE \"-Wl,--wrap=xTaskPriorityInherit\"\)", cmake)
    backend = blob(BACKEND)
    assert "BaseType_t __wrap_xTaskPriorityInherit(" in backend
    assert "__real_xTaskPriorityInherit(holder)" in backend


def test_the_pinned_espidf_still_needs_the_wrap_and_still_calls_it_from_queue_c():
    root = idf_tree()
    if root is None:
        pytest.skip("no ESP-IDF 6.1.1 tree installed here")
    tasks_c = (root / FREERTOS / "tasks.c").read_text(errors="replace")
    queue_c = (root / FREERTOS / "queue.c").read_text(errors="replace")
    got = verdict(tasks_c, queue_c)
    assert got != "redundant", (
        "ESP-IDF's xTaskPriorityInherit now asks a core to switch: remove the wrap "
        "(CMakeLists.txt, __wrap_xTaskPriorityInherit in osal_freertos_esp.c, this test), run "
        "`dbt qemu --conformance` and keep the clause C10 test as the proof (ADR 050 addendum)")
    assert got != "dead", (
        "xQueueSemaphoreTake no longer calls xTaskPriorityInherit by that name: the wrap links "
        "without effect. Find the new call and wrap that, or the clause C10 test fails on the target")
