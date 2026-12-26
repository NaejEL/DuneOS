"""A flash write turns the caches off, and an interrupt may still come and wake a task. In an image that runs on DuneOS's
own scheduler, everything such an interrupt can reach has to be in internal RAM or ROM.

The check follows the calls of the linked image from the handlers that stay on during a flash write, and refuses any
address in flash, code or data, that they load. An address used only to end in a panic is accepted. A call through a
pointer cannot be followed: the handlers reached that way are named in ROOTS.
"""

from __future__ import annotations

import re
import subprocess
from pathlib import Path

# A name an image does not link is skipped (a kernel without WiFi); REQUIRED ones must be there.
REQUIRED = (
    "dsched_xtensa_dispatch", "dsched_switch", "dsched_esp32s3_timer_irq", "dsched_xtensa_line", "dsched_port_ipi",
    "esp_crosscore_isr", "timer_alarm_isr", "timer_alarm_handler",
    # ESP-IDF calls these with the caches off, or on the way there and back.
    "vTaskSuspendAll", "xTaskResumeAll", "xTaskGetSchedulerState", "xPortEnterCriticalTimeout", "vPortExitCritical",
)
ROOTS = REQUIRED + (
    "tick_hook",
    "xQueueGenericSendFromISR", "xQueueGiveFromISR", "xQueueReceiveFromISR", "xTaskGenericNotifyFromISR",
    "vTaskGenericNotifyGiveFromISR", "xTaskGetTickCountFromISR", "xPortInIsrContext",
    # The radio's interrupt, through its table (arch/xtensa_esp32s3/hal/wifi_blob_osi.c).
    "wb_queue_send_from_isr", "wb_int_disable", "wb_int_restore", "wb_yield_from_isr", "is_from_isr",
    "osal_queue_send_from_isr",
)
PANIC = ("esp_system_abort", "__assert_func", "abort", "dsched_port_panic", "_esp_error_check_failed", "panic_abort")

# ESP-IDF's report of a task watchdog bite, on the way to a reset: the same with FreeRTOS.
REPORT = ("task_wdt_timeout_abort", "esp_backtrace_print")

FLASH_CODE = range(0x42000000, 0x44000000)
FLASH_DATA = range(0x3C000000, 0x3E000000)

_FUNC = re.compile(r"^([0-9a-f]{8}) <([^>+]+)>:$")
_INSN = re.compile(r"^\s*([0-9a-f]{8}):\s+[0-9a-f]+\s+(\S+)\s*(.*)$")
_CALL = re.compile(r"^(?:call(?:0|4|8|12)|j)\s+([0-9a-f]{8}) <([^>+]+)")
_LIT = re.compile(r"^l32r\s+(a\d+), [0-9a-f]+ <[^>]*> \(([0-9a-f]+)(?: <([^>+]+)[^>]*>)?\)")


def parse(disassembly: str) -> dict[str, list[tuple[str, int, str]]]:
    """function -> its instructions of interest: ('call'|'jump'|'lit'|'callx', address, name)."""
    funcs: dict[str, list[tuple[str, int, str]]] = {}
    body: list[tuple[str, int, str]] = []
    for line in disassembly.splitlines():
        head = _FUNC.match(line)
        if head:
            body = funcs.setdefault(head[2], [])
            continue
        insn = _INSN.match(line)
        if not insn:
            continue
        text = f"{insn[2]} {insn[3]}"
        call = _CALL.match(text)
        if call:
            body.append(("jump" if insn[2] == "j" else "call", int(call[1], 16), call[2]))
        elif insn[2].startswith("callx"):
            body.append(("callx", 0, ""))
        else:
            lit = _LIT.match(text)
            if lit:
                body.append(("lit", int(lit[2], 16), lit[3] or ""))
    return funcs


def _ends_in_panic(body: list[tuple[str, int, str]], at: int) -> bool:
    """The next call after instruction `at` is one that does not come back."""
    for kind, _, name in body[at:]:
        if kind == "lit" and name in PANIC:
            return True
        if kind in ("call", "callx"):
            return name in PANIC
    return False


def problems(funcs: dict[str, list[tuple[str, int, str]]], roots=ROOTS, required=REQUIRED) -> list[str]:
    """Each address in flash that an interrupt may touch, with the calls that lead to it."""
    out = [f"{name}: not found in internal RAM (moved to flash, renamed, or no longer linked)"
           for name in required if name not in funcs]
    path = {r: (r,) for r in roots if r in funcs}
    todo = list(path)
    while todo:
        fn = todo.pop()
        for i, (kind, addr, name) in enumerate(funcs[fn]):
            if name in PANIC + REPORT or kind == "callx":
                continue
            if addr in FLASH_CODE or addr in FLASH_DATA:
                if not _ends_in_panic(funcs[fn], i):
                    what = "calls" if addr in FLASH_CODE else "reads"
                    out.append(f"{' -> '.join(path[fn])} {what} {name or hex(addr)}, in flash at 0x{addr:08x}")
            elif name in funcs and name not in path:
                path[name] = path[fn] + (name,)
                todo.append(name)
    return out


def check_elf(elf: Path, objdump: str) -> list[str]:
    text = subprocess.run([objdump, "-d", "-j", ".iram0.text", "-j", ".iram0.vectors", str(elf)],
                          capture_output=True, text=True, check=True).stdout
    return problems(parse(text))
