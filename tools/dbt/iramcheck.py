"""A flash write turns the caches off, and an interrupt may still come and wake a task. In an image that runs on DuneOS's
own scheduler, everything such an interrupt can reach has to be in internal RAM or ROM.

The check follows the code of the linked image from the handlers that stay on during a flash write, instruction by
instruction along every branch and call, and refuses any address in flash, code or data, that they load. An address used
only to end in a panic is accepted. A call through a pointer cannot be followed: the handlers reached that way are named
in ROOTS.
"""

from __future__ import annotations

import re
import subprocess
from collections.abc import Callable
from pathlib import Path

from .cachecheck import in_flash

# A name an image does not link is skipped (a kernel without WiFi); REQUIRED ones must be there.
REQUIRED = (
    "dsched_xtensa_dispatch", "dsched_switch", "dsched_esp32s3_timer_irq", "dsched_xtensa_line", "dsched_port_ipi",
    "ipi_irq", "dsched_esp32s3_pulse", "esp_timer_get_time",
    # The way to a flash write and back, and what ESP-IDF calls meanwhile (platform/esp_idf/sched/freertos/flash_stop.c).
    "caches_off", "caches_back", "dsched_xtensa_park", "xPortEnterCriticalTimeout",
    "vPortExitCritical",
)
# In internal RAM too, but they also call code in flash, before the caches go off and after they are back.
AROUND = ("__wrap_spi_flash_disable_interrupts_caches_and_other_cpu",
          "__wrap_spi_flash_enable_interrupts_caches_and_other_cpu", "rtos_flash_stop", "rtos_flash_start")
ROOTS = tuple(name for name in REQUIRED if name != "dsched_switch") + (
    "tick_hook", "xTaskGetSchedulerState",
    "vTaskGenericNotifyGiveFromISR", "xPortInIsrContext",
    # The owner of the interrupt lines calls the handlers, and the brown-out detector's is one of them.
    "line_run", "on_rtc", "__wrap_esp_intr_enable", "__wrap_esp_intr_disable",
    # DuneOS's flash driver between the stop and the start (arch/xtensa_esp32s3/hal/hal_flash.c, ll_flash.h).
    "chip_size", "chip_write", "ll_flash_map_entries", "ll_flash_command_read",
    # The radio's interrupt, through its table (arch/xtensa_esp32s3/hal/wifi_blob_osi.c).
    "wb_queue_send_from_isr", "wb_int_disable", "wb_int_restore", "wb_yield_from_isr", "is_from_isr",
    "osal_queue_send_from_isr",
)
# Data that the timer interrupt reads through a pointer: the scheduler's table of hooks (osal_dsched.c).
TABLES = ("s_hooks",)
PANIC = ("esp_system_abort", "__assert_func", "abort", "dsched_port_panic", "_esp_error_check_failed", "panic_abort")

# ESP-IDF's report of a task watchdog bite, on the way to a reset: the same with FreeRTOS.
REPORT = ("task_wdt_timeout_abort", "esp_backtrace_print")

# Reached on paper only. A wait is for tasks: the same function serves both, and an interrupt asks for no time at all.
# The switch is held back while the caches are off (dsched_xtensa_hold): it is in internal RAM for its speed.
NEVER = ("park_locked", "dsched_block_locked", "dsched_gate_locked", "dsched_switch")

FLASH_CODE = range(0x42000000, 0x44000000)
FLASH_DATA = range(0x3C000000, 0x3DFFFFFF)     # the last byte is only loaded as the bound of a check

_FUNC = re.compile(r"^([0-9a-f]{8}) <([^>+]+)>:$")
_INSN = re.compile(r"^\s*([0-9a-f]{8}):\s+([0-9a-f]+)\s+(\S+)\s*(.*)$")
_TARGET = re.compile(r"([0-9a-f]{8}) <([^>+]+)(\+0x[0-9a-f]+)?>$")
_LIT = re.compile(r"\(([0-9a-f]+)(?: <([^>+]+)[^>]*>)?\)$")
_ENDS = ("ret", "ret.n", "retw", "retw.n", "jx", "rfe", "rfi", "ill", "ill.n", "break", "break.n")


class Code:
    """The instructions of internal RAM, by address. A disassembler reads on through the padding before the target of a
    branch and loses its place, so a target it has not decoded is disassembled again from there."""

    def __init__(self, dump: Callable[[int], str]):
        self._dump = dump
        self.insns: dict[int, tuple[int, str, str]] = {}     # address -> (next address, mnemonic, operands)
        self.starts: dict[str, list[int]] = {}               # a static name may exist more than once
        self.names: dict[int, str] = {}
        self._read(dump(0))

    def _read(self, text: str) -> None:
        for line in text.splitlines():
            head = _FUNC.match(line)
            if head and int(head[1], 16) not in self.names:
                self.names[int(head[1], 16)] = head[2]
                self.starts.setdefault(head[2], []).append(int(head[1], 16))
            insn = _INSN.match(line)
            if insn:
                at = int(insn[1], 16)
                self.insns.setdefault(at, (at + len(insn[2]) // 2, insn[3], insn[4]))

    def at(self, addr: int) -> tuple[int, str, str] | None:
        if addr not in self.insns and addr >= min(self.insns, default=0):
            self._read(self._dump(addr))
        return self.insns.get(addr)


def _target(operands: str) -> tuple[int, str]:
    found = _TARGET.search(operands)
    return (int(found[1], 16), found[2] if not found[3] else "") if found else (0, "")


def _ends_in_panic(code: Code, at: int) -> bool:
    """Whatever comes next, without a choice, is a call that does not come back."""
    for _ in range(40):
        insn = code.at(at)
        if insn is None:
            return False
        after, op, args = insn
        if op.startswith("call"):
            return _target(args)[1] in PANIC
        lit = _LIT.search(args) if op == "l32r" else None
        if lit and lit[2] in PANIC:
            return True
        if op == "j":
            after = _target(args)[0]
        elif op in _ENDS or op.startswith(("b", "loop")):
            return False
        at = after
    return False


def _uses(code: Code, start: int) -> list[tuple[int, int, str]]:
    """(where, address, name) of each address that the function at `start` calls or loads, on every way through it."""
    used, seen, todo = [], set(), [start]
    while todo:
        at = todo.pop()
        while at not in seen and (at == start or at not in code.names):
            insn = code.at(at)
            if insn is None:
                break
            seen.add(at)
            after, op, args = insn
            if op == "l32r":
                lit = _LIT.search(args)
                if lit:
                    used.append((at, int(lit[1], 16), lit[2] or ""))
            elif op.startswith("call") and not op.startswith("callx"):
                addr, name = _target(args)
                used.append((at, addr, name))
                if name in PANIC:
                    break
            elif op == "j":
                after, name = _target(args)
                if after in code.names and after != start:
                    used.append((at, after, name))
                    break
            elif op in _ENDS:
                break
            elif op.startswith(("b", "loop")):
                todo.append(_target(args)[0])
            at = after
    return used


def follow(code: Code, roots=ROOTS) -> tuple[dict[int, tuple[str, ...]], list[str]]:
    """The functions of internal RAM that an interrupt may run, by address, each with the calls that lead to it, and
    the addresses in flash that they touch."""
    out: list[str] = []
    path = {addr: (name,) for name in roots for addr in code.starts.get(name, [])}
    todo = list(path)
    while todo:
        fn = todo.pop()
        for at, addr, name in _uses(code, fn):
            if name in PANIC + REPORT + NEVER + AROUND:
                continue
            if addr in FLASH_CODE or addr in FLASH_DATA:
                if not _ends_in_panic(code, at):
                    what = "calls" if addr in FLASH_CODE else "reads"
                    out.append(f"{' -> '.join(path[fn])} {what} {name or hex(addr)}, in flash at 0x{addr:08x}")
            elif addr in code.names and addr not in path:
                path[addr] = path[fn] + (code.names[addr],)
                todo.append(addr)
    return path, out


def problems(code: Code, roots=ROOTS, required=REQUIRED + AROUND) -> list[str]:
    return [f"{name}: not found in internal RAM (moved to flash, renamed, or no longer linked)"
            for name in required if name not in code.starts] + follow(code, roots)[1]


def read_elf(elf: Path, objdump: str) -> Code:
    def dump(start: int) -> str:
        window = [f"--start-address={start}", f"--stop-address={start + 0x400}"] if start else []
        return subprocess.run([objdump, "-d", "-j", ".iram0.text", "-j", ".iram0.vectors", *window, str(elf)],
                              capture_output=True, text=True, check=True).stdout
    return Code(dump)


def moved(symbol_table: str, roots=ROOTS, tables=TABLES) -> list[str]:
    """The roots that `objdump -t` places in the flash, where the way through internal RAM does not meet them, and the
    tables that an interrupt reads through a pointer, which the walk cannot follow."""
    return ([f"{name}: in the flash" for name in in_flash(symbol_table, roots)]
            + [f"{name}: a table read by the timer interrupt is in the flash" for name in in_flash(symbol_table, tables)])


def check_elf(elf: Path, objdump: str) -> list[str]:
    table = subprocess.run([objdump, "-t", str(elf)], capture_output=True, text=True, check=True).stdout
    return moved(table) + problems(read_elf(elf, objdump))
