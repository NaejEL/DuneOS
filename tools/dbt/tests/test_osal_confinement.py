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
    assert entries[0] == "include/duneos/backend/${_osal_backend}"
    assert entries.index("include") > 0
    # ESP-IDF's FreeRTOS unless the build asks for DuneOS's own scheduler by its one environment variable.
    assert re.findall(r'set\(_osal_backend "(\w+)"\)', cmake) == ["esp_idf", "esp_idf_dsched"]
    assert re.search(r'if\("\$ENV\{DUNEOS_SCHED\}" STREQUAL "dsched"\)\s*set\(_osal_backend "esp_idf_dsched"\)', cmake)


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
    r"\b(?:x|v|ux|pc|pv|ul)(?:Task|Queue|Semaphore|Timer|EventGroup|StreamBuffer|MessageBuffer"
    r"|Ringbuffer|Port)[A-Za-z]*\b"
    r"|\bport[A-Z_]+\b|\bpd[A-Z_]+\b|\bconfig[A-Z][A-Z_]+\b|\btask[A-Z_]+\b|\btsk[A-Z_]+\b"
    r"|\b(?:Ringbuf|StreamBuffer|MessageBuffer|eTask)[A-Za-z_]*\b"
    r"|\be(?:Running|Ready|Blocked|Suspended|Deleted|Invalid)\b"
    r"|\b(?:TaskHandle|QueueHandle|SemaphoreHandle|TimerHandle|EventGroupHandle|RingbufHandle"
    r"|StreamBufferHandle|MessageBufferHandle|TickType|BaseType|UBaseType|StackType|TaskFunction"
    r"|TaskStatus|EventBits)_t\b"
    r"|\bStatic[A-Za-z]+_t\b")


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


# --- OSAL-05D (AC17, AC19): the common code reaches the RTOS through osal.h only -------------
#
# A ratchet over `kernel/`, `lib/`, `arch/` and `platform/`: no `freertos/` include and no
# FreeRTOS identifier outside a comment, except in the files below, each with its reason.
# The list only shrinks: a file that stops naming FreeRTOS must leave it, and a new file
# that names one fails. Files are read from the git index (LEG-38).

ROOTS = ("kernel/", "lib/", "arch/", "platform/")
FREERTOS_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"](?:freertos/|FreeRTOS\.h|esp_freertos_hooks)',
                              re.MULTILINE)

ALLOWLIST = {
    "kernel/duneos_kernel/src/osal_freertos.c":
        "the standard-API FreeRTOS backend of the OSAL (ADR 050)",
    "kernel/duneos_kernel/src/osal_freertos_esp.c":
        "the Espressif part of that backend (ADR 050, ADR 078)",
    "kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_backend.h":
        "the ESP-IDF flavour of the backend header: the hot-path inlines",
    "kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_freertos_port.h":
        "what the standard backend takes from ESP-IDF's FreeRTOS",
    "kernel/duneos_kernel/include/duneos/backend/esp_idf_dsched/duneos/osal_backend.h":
        "ESP-IDF's spinlock under DuneOS's own scheduler, until no ESP-IDF code takes one",
    "kernel/duneos_kernel/src/osal_esp_idf.c":
        "the task watchdog's record names tasks through the API, whichever scheduler answers",
    "kernel/duneos_kernel/src/diag/measure.c":
        "the measurement instrument (MEASURE-01, never in a shipped image): it times FreeRTOS itself",
    "kernel/duneos_kernel/src/diag/osal_conformance_target.c":
        "the OSAL conformance run on a board (never in a shipped image): it seeds faults into the FreeRTOS backend",
    "arch/xtensa_esp32s3/hal/wifi_blob_trace.c":
        "the wrapper of the Espressif WiFi blob's own OS adapter (WIFI-BLOB, ADR 078)",
}
ALLOWED_PREFIXES = {
    "platform/esp_idf/": "SDK glue by definition: the entry component of ESP-IDF (ADR 065)",
}
FORBIDDEN_HOMES = ("kernel/duneos_kernel/src/drivers/", "kernel/duneos_loader/", "lib/",
                   "arch/xtensa_esp32s3/hal/hal_", "arch/riscv32/hal/", "arch/xtensa_esp32/hal/hal_")


def names_freertos(text):
    body = code(text)
    return bool(FREERTOS_INCLUDE.search(body) or FREERTOS_NAME.search(body))


def allowed(path):
    return path in ALLOWLIST or any(path.startswith(p) for p in ALLOWED_PREFIXES)


def rtos_offenders(paths, read):
    return [p for p in paths
            if p.startswith(ROOTS) and p.endswith((".c", ".h")) and not allowed(p)
            and names_freertos(read(p))]


def test_no_common_file_names_freertos_outside_the_allowlist():
    tracked = [p for p in git("ls-files").split("\n") if p]
    assert rtos_offenders(tracked, blob) == []


def test_every_allowlist_entry_still_names_freertos():
    tracked = set(git("ls-files").split("\n"))
    for path in sorted(ALLOWLIST):
        assert path in tracked, f"{path} is allowlisted but not tracked"
        assert names_freertos(blob(path)), f"{path} no longer names FreeRTOS: take it off the list"


def test_the_allowlist_names_no_driver_loader_lib_or_hal_file():
    assert [p for p in ALLOWLIST if p.startswith(FORBIDDEN_HOMES)] == []


def test_every_allowlist_entry_has_a_reason():
    assert all(reason.strip() for reason in [*ALLOWLIST.values(), *ALLOWED_PREFIXES.values()])


def test_a_constructed_file_outside_the_list_fails():
    files = {
        "kernel/duneos_kernel/src/drivers/new_driver.c": '#include "freertos/FreeRTOS.h"\n',
        "arch/xtensa_esp32s3/hal/hal_new.c": "static portMUX_TYPE m;\n",
        "lib/x/x.c": "void f(void) { vTaskDelay(1); }\n",
        "kernel/duneos_loader/src/l.c": "TaskHandle_t t;\n",
    }
    assert rtos_offenders(files, files.__getitem__) == sorted(files, key=list(files).index)


def test_comments_and_the_allowlist_do_not_count():
    files = {
        "kernel/duneos_kernel/src/drivers/a.c": "/* vTaskDelay and portMUX_TYPE, historically */\nint x;\n",
        "kernel/duneos_kernel/src/osal_freertos.c": "vTaskDelay(1);\n",
        "platform/esp_idf/duneos_entry/platform.c": '#include "freertos/task.h"\n',
        "tests/host/x.c": "vTaskDelay(1);\n",
    }
    assert rtos_offenders(files, files.__getitem__) == []


FAMILIES = {
    "pdMS_TO_TICKS": "int t = pdMS_TO_TICKS(5);",
    "pd constants": "if (r == pdTRUE) {}",
    "port macros": "portENTER_CRITICAL(&m);",
    "port type": "static portMUX_TYPE m;",
    "task macros": "taskYIELD();",
    "tsk macros": "int p = tskIDLE_PRIORITY;",
    "UBaseType_t": "UBaseType_t n;",
    "BaseType_t": "BaseType_t n;",
    "Static types": "static StaticSemaphore_t s;",
    "ring buffers": "RingbufHandle_t rb; xRingbufferSend(rb, 0, 0, 0);",
    "stream buffers": "StreamBufferHandle_t sb = xStreamBufferCreate(8, 1);",
    "message buffers": "MessageBufferHandle_t mb;",
    "eTask": "eTaskState st = eTaskGetState(h);",
    "e states": "if (st == eSuspended) {}",
    "pvTask": "void *p = pvTaskGetThreadLocalStoragePointer(h, 0);",
    "pcTask": "const char *n = pcTaskGetName(h);",
    "TaskFunction_t": "TaskFunction_t f;",
    "TaskStatus_t": "TaskStatus_t st;",
    "EventBits_t": "EventBits_t bits;",
    "xTask": "xTaskCreate(f, \"n\", 1, 0, 1, 0);",
    "queue": "xQueueSend(q, &m, 0);",
    "timers": "xTimerStart(t, 0);",
}


def test_every_family_of_freertos_name_is_caught():
    for family, line in FAMILIES.items():
        path = "kernel/duneos_kernel/src/drivers/x.c"
        assert rtos_offenders([path], lambda _p, line=line: f"void f(void) {{ {line} }}\n") == [path], family


def test_ordinary_names_are_not_taken_for_freertos():
    assert not names_freertos("int taskName = 1; const char *portal; int pdf; osal_task_t t;")
