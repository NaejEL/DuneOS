"""`dbt ram-ledger itemize`: split the internal-RAM gap between a stock image and
an idle DuneOS boot into named rows, from two shell transcripts and the board's
config header. The last row is the exact remainder, so the rows always sum to the gap."""
from __future__ import annotations

import re
from pathlib import Path

TMPFS_CHUNK_BYTES = 2048
TMPFS_CHUNK_DATA = 2040
APP_SLOT_BYTES = 608
UNATTRIBUTED_LIMIT = 4096
TASK_TCB_BYTES = 400

_P = "CONFIG_"
STACK_KEYS = (
    (_P + "ESP_MAIN_TASK_STACK_SIZE", 1),
    (_P + "ESP_TIMER_TASK_STACK_SIZE", 1),
)
PER_CORE_STACK_KEYS = (_P + "FREERTOS_IDLE_TASK_STACKSIZE", _P + "ESP_IPC_TASK_STACK_SIZE")

_FREE = re.compile(r"INTERNAL\s+total\s+(\d+)\s+used\s+(\d+)\s+free\s+(\d+)")
_LARGEST = re.compile(r"largest\s+(\d+)\s+low-water\s+(\d+)")
_REGION = re.compile(r"heap\s+(\S+)\s+region\s+\d+\s+start=0x[0-9a-fA-F]+\s+size=(\d+)\s+"
                     r"free=(\d+)\s+largest=(\d+)\s+caps=0x([0-9a-fA-F]+)")
_FILE = re.compile(r"^\s*-\s+(\d+)\s+\S+", re.M)
_PS_ROW = re.compile(r"^\s*\S+\s+\d+\s+\d+/\d+\s+\d+/\d+\s*$", re.M)
CAP_EXEC = 1


def parse_free(text: str) -> dict:
    m = _FREE.search(text)
    if not m:
        raise ValueError("no `INTERNAL total .. used .. free ..` line in the transcript")
    out = {"total": int(m[1]), "used": int(m[2]), "free": int(m[3])}
    lg = _LARGEST.search(text)
    if lg:
        out["largest"], out["low_water"] = int(lg[1]), int(lg[2])
    return out


def parse_regions(text: str) -> list[dict]:
    return [{"label": m[1], "size": int(m[2]), "free": int(m[3]), "largest": int(m[4]),
             "caps": int(m[5], 16)} for m in _REGION.finditer(text)]


def tmp_files_bytes(text: str) -> int:
    total = 0
    for m in _FILE.finditer(text):
        size = int(m[1])
        total += -(-size // TMPFS_CHUNK_DATA) * TMPFS_CHUNK_BYTES
    return total


def slot_count(ps_text: str) -> int:
    return len(_PS_ROW.findall(ps_text))


def _define(config_h: str, key: str) -> int:
    m = re.search(rf"^#define\s+{key}\s+(\d+)", config_h, re.M)
    if not m:
        raise ValueError(f"{key} not in config header")
    return int(m[1])


def task_stacks_bytes(config_h: str, cores: int, slots: int, kernel_stacks: int = 0) -> int:
    total = kernel_stacks
    for key, count in STACK_KEYS:
        total += _define(config_h, key) * count
    for key in PER_CORE_STACK_KEYS:
        total += _define(config_h, key) * cores
    tasks = 2 + 2 * cores
    return total + tasks * TASK_TCB_BYTES + slots * APP_SLOT_BYTES


def exec_bytes(regions: list[dict]) -> int:
    return sum(r["size"] for r in regions if r["caps"] & CAP_EXEC)


def itemize(stock_free: str, duneos_free: str, duneos_ps: str, duneos_tmp: str,
            stock_regions: str, duneos_regions: str, config_h: str,
            cores: int = 2, kernel_stacks: int = 0) -> dict:
    stock, idle = parse_free(stock_free), parse_free(duneos_free)
    gap = stock["free"] - idle["free"]
    rows = {
        "tmp_files": tmp_files_bytes(duneos_tmp),
        "task_stacks": task_stacks_bytes(config_h, cores, slot_count(duneos_ps), kernel_stacks),
        "iram_displaced_dram": max(exec_bytes(parse_regions(stock_regions))
                                   - exec_bytes(parse_regions(duneos_regions)), 0),
    }
    regs = [r for r in parse_regions(duneos_regions) if not r["caps"] & CAP_EXEC]
    rows["heap_overhead"] = max(sum(r["size"] - r["free"] for r in regs) - idle["used"], 0)
    rows["unattributed"] = gap - sum(rows.values())
    return {"stock_boot_free": stock["free"], "duneos_idle_free": idle["free"],
            "gap": gap, "rows": rows}


def render(result: dict) -> list[str]:
    lines = [f"stock_boot_free {result['stock_boot_free']}",
             f"duneos_idle_free {result['duneos_idle_free']}", f"gap {result['gap']}"]
    lines += [f"{name:<22} {value:>8}" for name, value in result["rows"].items()]
    return lines


def run_itemize(args, out=print) -> int:
    def read(p) -> str:
        return Path(p).read_text(errors="replace")

    result = itemize(read(args.stock_free), read(args.free), read(args.ps), read(args.tmp),
                     read(args.stock_regions), read(args.regions), read(args.config),
                     cores=args.cores)
    for line in render(result):
        out(line)
    if abs(result["rows"]["unattributed"]) > UNATTRIBUTED_LIMIT:
        out(f"  ✗ unattributed {result['rows']['unattributed']} B exceeds {UNATTRIBUTED_LIMIT} B")
        return 1
    return 0
