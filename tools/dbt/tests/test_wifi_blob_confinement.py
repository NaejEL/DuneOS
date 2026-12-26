"""The WiFi blob's adapter stands on the OSAL and the chip, never on ESP-IDF's RTOS or event loop."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
HAL = "arch/xtensa_esp32s3/hal/"
TRACE = HAL + "wifi_blob_trace.c"

_COMMENTS = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)
_RTOS = re.compile(r'#\s*include\s*[<"]freertos/|\b(?:[xv]|ux|pv|pc)(?:Task|Queue|Semaphore|Timer|EventGroup)\w*'
                   r'|\bportM\w+|\bport[A-Z]+_CRITICAL\w*|\bpd(?:TRUE|FALSE|PASS|MS_TO_TICKS)\b')
_CALL = re.compile(r"(?<!esp_err_t )\b(?:esp_event_(?:post|loop|handler)\w*|esp_wifi_init)\s*\(")

# The companion's radio and the plain ESP32 (and the comparison build) go through ESP-IDF.
THROUGH_IDF = {HAL + "hal_wifi_idf.c", HAL + "hal_wifi_hosted.c", HAL + "hal_companion_hosted.c",
               "arch/xtensa_esp32/hal/hal_eth.c"}
FROM_THE_INTERRUPT = ("wb_int_disable", "wb_int_restore", "wb_yield_from_isr", "wb_queue_send_from_isr")


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True, check=True).stdout.decode(errors="replace")


def code(path):
    text = git("cat-file", "blob", git("ls-files", "-s", "--", path).split()[1])
    return _COMMENTS.sub(lambda m: m.group(0) if m.group(0).startswith('"') else " ", text)


def adapter_files():
    files = [p for p in git("ls-files", "--", HAL + "wifi_blob*").split() if p != TRACE]
    assert HAL + "wifi_blob_osi.c" in files
    return files


def test_the_adapter_names_no_rtos():
    assert {p: _RTOS.findall(code(p)) for p in adapter_files() if _RTOS.search(code(p))} == {}
    for planted in ('#include "freertos/task.h"\n', "xQueueSend(q, i, 0);", "vTaskDelay(1);", "portENTER_CRITICAL(&m);",
                    "uxQueueMessagesWaiting(q);", "return x == pdTRUE;"):
        assert _RTOS.search(planted), planted


def test_only_the_idf_backends_call_the_event_loop_and_the_wrapper():
    callers = {p for p in git("ls-files", "--", "arch/", "kernel/", "platform/").split()
               if p.endswith((".c", ".h")) and _CALL.search(code(p))}
    assert callers == THROUGH_IDF
    assert _CALL.search("    esp_event_post(WIFI_EVENT, 1, 0, 0, 0);")
    assert _CALL.search("err = esp_wifi_init(&cfg);")


def test_the_shared_hal_includes_neither_events_nor_nvs():
    assert not re.search(r'#\s*include\s*"(?:esp_event|nvs\w*)\.h"', code(HAL + "hal_wifi.c"))


def test_every_member_of_the_table_is_set():
    src = code(HAL + "wifi_blob_osi.c")
    count = int(re.search(r"sizeof\(wifi_osi_funcs_t\)\s*==\s*(\d+)\s*\*", src).group(1))
    table = src.split("wifi_osi_funcs_t g_wifi_osi_funcs = {", 1)[1].split("};", 1)[0]
    members = re.findall(r"\.(_\w+)\s*=\s*(?!NULL\b|0\b)\S", table)
    assert len(members) == len(set(members)) == count


def test_what_the_interrupt_calls_is_in_iram():
    src = code(HAL + "wifi_blob_osal.c")
    for name in FROM_THE_INTERRUPT:
        assert re.search(r"\bIRAM_ATTR\s+" + name + r"\s*\(", src), name
    assert re.search(r"OSAL_PORT_ISR_ATTR\s+osal_queue_send_from_isr\s*\(", code("kernel/duneos_kernel/src/osal_freertos.c"))
