"""`dbt ram-ledger itemize`: split the internal-RAM gap between a stock image and
an idle DuneOS boot into named rows, from two shell transcripts, two linker maps and the
board's config header. Each row prints with its provenance (measured, computed or map).
`unattributed` is the exact remainder: stock_boot_free - duneos_idle_free - consumers."""
from __future__ import annotations

import re
from pathlib import Path

TMPFS_CHUNK_BYTES = 2048
TMPFS_CHUNK_DATA = 2040
APP_SLOT_BYTES = 608
UNATTRIBUTED_LIMIT = 4096
# sizeof(StaticTask_t), which FreeRTOS asserts equal to tskTCB: 232 B (docs/audit-ram-2026-06.md).
# The compiler cannot be asked offline, so the row stays `computed`; `tcb_bytes` overrides it.
TASK_TCB_BYTES = 232
# SOC_DIRAM_IRAM_LOW of the plain ESP32: IRAM above it is the shared D/IRAM the heap would own.
DIRAM_IRAM_LOW = 0x400A0000

_P = "CONFIG_"
STACK_KEYS = (
    (_P + "ESP_MAIN_TASK_STACK_SIZE", 1),
    (_P + "ESP_TIMER_TASK_STACK_SIZE", 1),
)
PER_CORE_STACK_KEYS = (_P + "FREERTOS_IDLE_TASK_STACKSIZE", _P + "ESP_IPC_TASK_STACK_SIZE")

# heap_blocks_probe.c CALLER_LOG_MIN_BYTES: a caller holding less is not listed, only summed.
CALLER_LOG_MIN_BYTES = 1000
ITEM_ROWS = ("tmp_files", "task_stacks", "iram_displaced_dram", "heap_overhead")

_FREE = re.compile(r"INTERNAL\s+total\s+(\d+)\s+used\s+(\d+)\s+free\s+(\d+)")
_LARGEST = re.compile(r"largest\s+(\d+)\s+low-water\s+(\d+)")
_REGION = re.compile(r"heap\s+(\S+)\s+region\s+\d+\s+start=0x[0-9a-fA-F]+\s+size=(\d+)\s+"
                     r"free=(\d+)\s+largest=(\d+)\s+caps=0x([0-9a-fA-F]+)")
_BLOCKS = re.compile(r"heap\s+blocks\s+(\S+)\s+caller=0x[0-9a-fA-F]+\s+parent=0x[0-9a-fA-F]+\s+"
                     r"count=(\d+)\s+bytes=(\d+)")
_SMALL = re.compile(r"heap\s+small\s+(\S+)\s+callers=(\d+)\s+count=(\d+)\s+bytes=(\d+)")
_FILE = re.compile(r"^\s*-\s+(\d+)\s+\S+", re.M)
# NAME DATA STACK use/rsv HEAP use/rsv [THREAD prio/core | -]: the last column is `ps` since ABI 17.
_PS_ROW = re.compile(r"^\s*\S+\s+\d+\s+\d+/\d+\s+\d+/\d+(?:\s+(?:-|\d+/\d+))?\s*$", re.M)
_IRAM_END = re.compile(r"0x([0-9a-fA-F]+)\s+_iram_end\b")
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


def parse_regions(text: str, label: str | None = None) -> list[dict]:
    regs = [{"label": m[1], "size": int(m[2]), "free": int(m[3]), "largest": int(m[4]),
             "caps": int(m[5], 16)} for m in _REGION.finditer(text)]
    return [r for r in regs if label is None or r["label"] == label]


def last_label(text: str) -> str:
    """The last snapshot that has both its region lines and its block lines: the boot set's
    (`boot-set`), taken after the launches and so the closest to the idle `free`."""
    regs = {r["label"] for r in parse_regions(text)}
    if not regs:
        raise ValueError("no `heap <label> region ..` line in the region transcript")
    labelled = [m[1] for m in _BLOCKS.finditer(text) if m[1] in regs]
    if not labelled:
        raise ValueError("no `heap blocks <label> caller=..` line under a labelled region dump: "
                         "take the snapshot on the probe build")
    return labelled[-1]


def small_callers(text: str, label: str) -> tuple[int, int, int] | None:
    """(callers, blocks, bytes) the probe summed for the callers under CALLER_LOG_MIN_BYTES, or
    None when the transcript has no `heap small` line for the label."""
    found = [m for m in _SMALL.finditer(text) if m[1] == label]
    return (int(found[-1][2]), int(found[-1][3]), int(found[-1][4])) if found else None


def listed_allocations(text: str, label: str) -> int:
    rows = [int(m[3]) for m in _BLOCKS.finditer(text) if m[1] == label]
    if not rows:
        raise ValueError(f"no `heap blocks {label} caller=..` line: take the snapshot on the probe build")
    return sum(rows)


def tmp_files_bytes(text: str) -> int:
    total = 0
    for m in _FILE.finditer(text):
        size = int(m[1])
        total += -(-size // TMPFS_CHUNK_DATA) * TMPFS_CHUNK_BYTES
    return total


def slot_count(ps_text: str) -> int:
    return sum(1 for line in _PS_ROW.findall(ps_text) if line.split()[0] != "total")


def _define(config_h: str, key: str) -> int:
    m = re.search(rf"^#define\s+{key}\s+(\d+)", config_h, re.M)
    if not m:
        raise ValueError(f"{key} not in config header")
    return int(m[1])


def task_stacks_bytes(config_h: str, cores: int, slots: int, kernel_stacks: int = 0,
                      tcb_bytes: int = TASK_TCB_BYTES) -> int:
    total = kernel_stacks
    for key, count in STACK_KEYS:
        total += _define(config_h, key) * count
    for key in PER_CORE_STACK_KEYS:
        total += _define(config_h, key) * cores
    tasks = 2 + 2 * cores
    return total + tasks * tcb_bytes + slots * APP_SLOT_BYTES


def exec_bytes(regions: list[dict]) -> int:
    return sum(r["size"] for r in regions if r["caps"] & CAP_EXEC)


def iram_end(map_text: str) -> int:
    m = _IRAM_END.search(map_text)
    if not m:
        raise ValueError("no `_iram_end` symbol in the linker map")
    return int(m[1], 16)


def displaced_from_maps(stock_map: str, duneos_map: str, boundary: int = DIRAM_IRAM_LOW) -> int:
    """Bytes of the shared D/IRAM the DuneOS image's code covers beyond stock's."""
    def over(end: int) -> int:
        return max(end - boundary, 0)
    return max(over(iram_end(duneos_map)) - over(iram_end(stock_map)), 0)


def known_consumers(budget: dict | None) -> int:
    if not budget:
        return 0
    cons = (budget.get("idle_itemized") or {}).get("consumers") or {}
    return sum(v["value"] for k, v in cons.items()
               if k not in ITEM_ROWS and isinstance(v, dict) and isinstance(v.get("value"), int))


def itemize(stock_free: str, duneos_free: str, duneos_ps: str, duneos_tmp: str,
            stock_regions: str, duneos_regions: str, config_h: str,
            cores: int = 2, kernel_stacks: int = 0, stock_map: str | None = None,
            duneos_map: str | None = None, budget: dict | None = None,
            label: str | None = None, tcb_bytes: int = TASK_TCB_BYTES) -> dict:
    stock, idle = parse_free(stock_free), parse_free(duneos_free)
    gap = stock["free"] - idle["free"]
    label = label or last_label(duneos_regions)
    regs = parse_regions(duneos_regions, label)
    if not regs:
        raise ValueError(f"no region line labelled {label!r}")
    rows: dict[str, int] = {}
    src: dict[str, str] = {}
    rows["tmp_files"], src["tmp_files"] = tmp_files_bytes(duneos_tmp), "computed"
    rows["task_stacks"] = task_stacks_bytes(config_h, cores, slot_count(duneos_ps),
                                            kernel_stacks, tcb_bytes)
    src["task_stacks"] = "computed"
    if stock_map is not None and duneos_map is not None:
        rows["iram_displaced_dram"] = displaced_from_maps(stock_map, duneos_map)
        src["iram_displaced_dram"] = "map"
    else:
        rows["iram_displaced_dram"] = max(exec_bytes(parse_regions(stock_regions))
                                          - exec_bytes(regs), 0)
        src["iram_displaced_dram"] = "measured"
    heap = [r for r in regs if not r["caps"] & CAP_EXEC]
    listed = listed_allocations(duneos_regions, label)
    overhead = sum(r["size"] - r["free"] for r in heap) - listed
    if overhead < 0:
        raise ValueError(f"listed allocations ({listed} B) exceed the regions' used bytes")
    rows["heap_overhead"], src["heap_overhead"] = overhead, "measured"
    small = small_callers(duneos_regions, label)
    if small is not None and small[2] > overhead:
        raise ValueError(f"the small callers ({small[2]} B) exceed the unlisted heap ({overhead} B)")
    consumers = known_consumers(budget)
    rows["unattributed"] = gap - consumers - sum(rows.values())
    src["unattributed"] = "computed"
    return {"stock_boot_free": stock["free"], "duneos_idle_free": idle["free"], "gap": gap,
            "consumers": consumers, "rows": rows, "sources": src, "label": label,
            "small_callers": small}


def render(result: dict) -> list[str]:
    lines = [f"stock_boot_free {result['stock_boot_free']}",
             f"duneos_idle_free {result['duneos_idle_free']}", f"gap {result['gap']}",
             f"consumers {result['consumers']}"]
    for name, value in result["rows"].items():
        lines.append(f"{name:<22} {value:>8} {result['sources'][name]}")
        if name != "heap_overhead":
            continue
        small = result.get("small_callers")
        if small is None:
            lines.append(f"  of which callers under {CALLER_LOG_MIN_BYTES} B: not in the transcript "
                         f"(no `heap small {result['label']}` line), counted in the row above")
            continue
        lines.append(f"  of which {small[0]} callers under {CALLER_LOG_MIN_BYTES} B "
                     f"({small[1]} blocks) {small[2]:>8} measured")
        lines.append(f"  of which allocator overhead and untraced {value - small[2]:>8} computed")
    return lines


def run_itemize(args, out=print) -> int:
    import yaml

    def read(p) -> str:
        return Path(p).read_text(errors="replace")

    budget = yaml.safe_load(read(args.budget)) if getattr(args, "budget", None) else None
    stock_map = read(args.stock_map) if getattr(args, "stock_map", None) else None
    duneos_map = read(args.map) if getattr(args, "map", None) else None
    result = itemize(read(args.stock_free), read(args.free), read(args.ps), read(args.tmp),
                     read(args.stock_regions), read(args.regions), read(args.config),
                     cores=args.cores, stock_map=stock_map, duneos_map=duneos_map,
                     budget=budget, label=getattr(args, "label", None))
    for line in render(result):
        out(line)
    if abs(result["rows"]["unattributed"]) > UNATTRIBUTED_LIMIT:
        out(f"  x unattributed {result['rows']['unattributed']} B exceeds {UNATTRIBUTED_LIMIT} B")
        return 1
    return 0
