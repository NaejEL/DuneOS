"""OSAL-05 AC7 — `duneos/osal.h` is hermetic: it includes no RTOS or SDK header and tests
no platform macro, so a file that includes only it parses with the bare include path.

What the build decides (the critical-section type, the static TCB, the core count, the
hot-path inlines) comes from `duneos/osal_backend.h`, which the ESP-IDF kernel component
shadows with its own by listing include/duneos/backend/esp_idf/ first. A consumer that
met the host header on target would build with the wrong `osal_spinlock_t`, so the order
is pinned here too. Files are read from the git index (LEG-38).
"""

import re
import shutil
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
INC = "kernel/duneos_kernel/include/duneos"
OSAL_H = f"{INC}/osal.h"
HOST_BACKEND = f"{INC}/osal_backend.h"
ESP_BACKEND_DIR = f"{INC}/backend/esp_idf"
KERNEL_CMAKE = "kernel/duneos_kernel/CMakeLists.txt"

INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)
FORBIDDEN_INCLUDE = re.compile(r"^(freertos/|esp_|.*portmacro)")
PLATFORM_MACRO = re.compile(r"\bESP_PLATFORM\b")
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.DOTALL)


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode(errors="replace")


def blob(path):
    return git("cat-file", "blob", git("ls-files", "-s", "--", path).split()[1])


def code(text):
    return COMMENT.sub("", text)


def hermetic_problems(text):
    """What makes a header non-hermetic: a forbidden include or a platform conditional."""
    body = code(text)
    problems = [f"includes {name}" for name in INCLUDE.findall(body)
                if FORBIDDEN_INCLUDE.match(name)]
    if PLATFORM_MACRO.search(body):
        problems.append("tests ESP_PLATFORM")
    return problems


def test_osal_h_is_hermetic():
    assert hermetic_problems(blob(OSAL_H)) == []


def test_the_host_backend_header_is_hermetic_too():
    assert hermetic_problems(blob(HOST_BACKEND)) == []


def test_osal_h_gets_its_backend_from_one_include():
    includes = INCLUDE.findall(code(blob(OSAL_H)))
    assert sorted(includes) == ["duneos/hal_time.h", "duneos/osal_backend.h",
                                "stdbool.h", "stddef.h", "stdint.h"]


def test_a_file_that_includes_only_osal_h_parses_with_the_bare_include_path(tmp_path):
    gcc = shutil.which("gcc")
    assert gcc, "gcc is needed for the hermetic-header check"
    root = tmp_path / "include"
    for path in git("ls-files", INC).split("\n"):
        if path and "/" not in path[len(INC) + 1:]:
            target = root / "duneos" / path[len(INC) + 1:]
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(blob(path))
    source = tmp_path / "probe.c"
    source.write_text('#include "duneos/osal.h"\nosal_spinlock_t g_lock = OSAL_SPINLOCK_INIT;\n'
                      "int g_cores = OSAL_NUM_CORES;\n")
    proc = subprocess.run([gcc, "-std=c17", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                           f"-I{root}", str(source)], capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr


def test_the_esp_idf_backend_directory_shadows_the_host_header_first():
    cmake = blob(KERNEL_CMAKE)
    block = re.search(r"idf_component_register\(.*?INCLUDE_DIRS\s*(.*?)PRIV_INCLUDE_DIRS",
                      cmake, re.DOTALL).group(1)
    entries = [line.strip().strip('"') for line in block.splitlines()
               if line.strip() and not line.strip().startswith("#")]
    assert entries[0] == "include/duneos/backend/esp_idf"
    assert entries.index("include") > 0


def test_the_esp_idf_backend_header_exists_for_the_shadow():
    tracked = git("ls-files", ESP_BACKEND_DIR).split("\n")
    assert f"{ESP_BACKEND_DIR}/duneos/osal_backend.h" in tracked
    assert f"{ESP_BACKEND_DIR}/duneos/osal_freertos_port.h" in tracked


@pytest.mark.parametrize("text, expected", [
    ('#include "freertos/FreeRTOS.h"\n', ["includes freertos/FreeRTOS.h"]),
    ("#include <esp_rom_sys.h>\n", ["includes esp_rom_sys.h"]),
    ('#include "portmacro.h"\n', ["includes portmacro.h"]),
    ("#ifdef ESP_PLATFORM\nint x;\n#endif\n", ["tests ESP_PLATFORM"]),
    ('/* #include "freertos/task.h" and ESP_PLATFORM */\n#include <stdint.h>\n', []),
])
def test_the_hermetic_check_catches_what_it_names(text, expected):
    assert hermetic_problems(text) == expected


# --- OSAL-05C (AC12, AC13): the supervisor and the loader rest on the contract only ---------

SUPERVISOR = "kernel/duneos_kernel/src/supervisor.c"
LOADER = "kernel/duneos_loader/src/loader.c"
BACKEND_ASSUMPTION = re.compile(r"xTasksWaitingTermination|portCLEAN_UP_TCB|\bIDLE\b|pinned to [Cc]ore 0")
FREERTOS_NAME = re.compile(
    r"\b(?:x|v|ux|pc|ul)(?:Task|Queue|Semaphore|Timer|EventGroup|StreamBuffer|Port)[A-Za-z]*\b"
    r"|\bport[A-Z_]+\b|\bpd(?:TRUE|FALSE|PASS|FAIL)\b|\bconfig[A-Z][A-Z_]+\b"
    r"|\b(?:TaskHandle|QueueHandle|SemaphoreHandle|TimerHandle|EventGroupHandle|TickType|BaseType|StackType)_t\b")


def delete_assumption_problems(text):
    """A comment or line that gives a backend's housekeeping as the reason a delete is complete."""
    return sorted({m.group(0) for m in BACKEND_ASSUMPTION.finditer(text)})


def test_the_supervisor_names_no_backend_housekeeping_as_a_reason():
    assert delete_assumption_problems(blob(SUPERVISOR)) == []


def test_a_pinning_or_idle_task_reason_is_found():
    text = "/* the delete is complete: everything is pinned to Core 0 and IDLE ran */\n"
    assert delete_assumption_problems(text) == ["IDLE", "pinned to Core 0"]


def test_the_loader_has_no_freertos():
    text = blob(LOADER)
    assert "freertos/" not in text
    assert not FREERTOS_NAME.search(code(text))


def test_the_loader_reads_its_stack_start_from_the_osal():
    text = code(blob(LOADER))
    assert "osal_task_stack_start(NULL)" in text
    assert "OSAL_STACK_GROWTH" in text
