"""`dbt ram-ledger itemize`: every row from transcripts, two maps and an sdkconfig.h written
into tmp_path (LEG-38: nothing read from the tree but tracked sources, no subprocess).

The transcripts are rendered from the format strings and the labels of the firmware sources, so
a change to what `ps`, `free`, the region dump or the block dump print breaks this file instead
of the tool on a bench day."""
import re
import sys
from pathlib import Path

import pytest
import yaml

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from dbt import cli  # noqa: E402
from dbt import netledger_items as ni  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
KSRC = ROOT / "kernel" / "duneos_kernel" / "src"


def _src(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def _c_strings(text: str, anchor: str) -> str:
    """The concatenated string literals of the first call whose text starts with `anchor`."""
    start = text.index(anchor) + len(anchor)
    end = text.index(";", start)
    return "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', text[start:end]))


def _render(fmt: str, *args) -> str:
    """printf for the conversions the firmware sources use, with C escapes resolved."""
    py = re.sub(r"%(\+?[-0-9]*)l?[ux]", lambda m: "%" + m[1] + ("x" if m[0].endswith("x") else "d"), fmt)
    return (py % args).replace("\\r", "\r").replace("\\n", "\n")


PS_C = _src(ROOT / "apps" / "system" / "bin" / "ps" / "ps.c")
FREE_C = _src(ROOT / "apps" / "system" / "bin" / "free" / "free.c")
BOOT_C = _src(ROOT / "kernel" / "duneos_boot" / "duneos_boot.c")
REGIONS_C = _src(KSRC / "heap_regions.c")
REGION_FMT_C = _src(KSRC / "heap_regions_fmt.c")
BLOCKS_C = _src(KSRC / "heap_blocks.c")
PROBE_C = _src(KSRC / "heap_blocks_probe.c")

PS_HEADER = _c_strings(PS_C, 'len = snprintf(b, sizeof(b),\n        ')
PS_ROW = _c_strings(PS_C, 'len = snprintf(b, sizeof(b),\n            ')
BOOT_LABELS = re.findall(r'duneos_heap_regions_log\("([^"]+)"\)', BOOT_C)
BLOCK_LABELS = re.findall(r'strcmp\(label, "([^"]+)"\) == 0\) duneos_heap_blocks_log', REGIONS_C)
REGION_FMT = _c_strings(REGION_FMT_C, "int n = snprintf(out, cap, ")
BLOCK_FMT = _c_strings(BLOCKS_C.split("heap_snapshot_row_line")[1], "int n = snprintf(out, cap, ")
SMALL_FMT = _c_strings(BLOCKS_C.split("heap_snapshot_small_line")[1], "int n = snprintf(out, cap, ")
LOG_MIN = int(re.search(r"#define CALLER_LOG_MIN_BYTES (\d+)u?", PROBE_C)[1])


def ps_text(rows: list[tuple]) -> str:
    """The transcript of `ps`: the header, one row per app (name, data, su, sr, hu, hr, cell)."""
    out = [_render(PS_HEADER)]
    for name, data, su, sr, hu, hr, cell in rows:
        out.append(_render(PS_ROW, name, data, su, sr, hu, hr, cell))
    return "".join(out)


def free_text(total: int, used: int, free: int, largest: int, low: int) -> str:
    first = re.search(r'"(INTERNAL  total[^"]*)"', FREE_C)[1]
    second = re.search(r'"(          largest[^"]*)"', FREE_C)[1]
    return _render(first, total, used, free) + _render(second, largest, low)


def region_line(label: str, idx: int, start: int, size: int, free: int, largest: int, caps: int) -> str:
    return _render(REGION_FMT, label, idx, start, size, free, largest, caps) + "\n"


def block_line(label: str, caller: int, parent: int, count: int, nbytes: int) -> str:
    return _render(BLOCK_FMT, label, caller, parent, count, nbytes) + "\n"


def small_line(label: str, callers: int, count: int, nbytes: int) -> str:
    return _render(SMALL_FMT, label, callers, count, nbytes) + "\n"


STOCK_FREE = free_text(300000, 20000, 280000, 100000, 270000)
IDLE_FREE = free_text(250000, 60000, 190000, 80000, 180000)
PS = ps_text([("shell", 100, 1, 2, 3, 4, "-"), ("bala", 100, 1, 2, 3, 4, "20/1"),
              ("logd", 100, 1, 2, 3, 4, "-")])
TMP = "- 4080  a\n- 1  b\n- 0  c\n"
STOCK_REG = (region_line("stock", 0, 0x3ffb0000, 100000, 90000, 90000, 0x0804)
             + region_line("stock", 1, 0x40370000, 50000, 50000, 50000, 0x0001))
SMALL_BYTES = 1500
IDLE_REG = (
    region_line("kernel-ready", 0, 0x3ffb0000, 100000, 70000, 70000, 0x0804)
    + region_line("kernel-ready", 1, 0x40370000, 30000, 30000, 30000, 0x0001)
    + block_line("kernel-ready", 0x40081234, 0x0, 1, 5000)
    + small_line("kernel-ready", 3, 9, 800)
    + region_line("boot-set", 0, 0x3ffb0000, 100000, 40000, 40000, 0x0804)
    + region_line("boot-set", 1, 0x40370000, 20000, 20000, 20000, 0x0001)
    + block_line("boot-set", 0x40081234, 0x40081000, 2, 20000)
    + block_line("boot-set", 0x40085678, 0x0, 1, 10000)
    + small_line("boot-set", 7, 30, SMALL_BYTES))
SDK = ("#define CONFIG_ESP_MAIN_TASK_STACK_SIZE 3584\n#define CONFIG_ESP_TIMER_TASK_STACK_SIZE 3584\n"
       "#define CONFIG_FREERTOS_IDLE_TASK_STACKSIZE 1536\n#define CONFIG_ESP_IPC_TASK_STACK_SIZE 1280\n")
STOCK_MAP = "                0x00000000400a1000                _iram_end = .\n"
DUNEOS_MAP = "                0x00000000400a5000                _iram_end = .\n"

TMP_BYTES = 2 * 2048 + 2048
STACKS = 3584 * 2 + (1536 + 1280) * 2 + 6 * ni.TASK_TCB_BYTES + 3 * ni.APP_SLOT_BYTES
DISPLACED = 0x5000 - 0x1000
OVERHEAD = (100000 - 40000) - 30000


def _budget(consumers: dict) -> dict:
    return {"idle_itemized": {"consumers": {
        "kernel_static": {"value": consumers.get("k"), "source": "map"},
        "app_arena": {"value": consumers.get("a"), "source": "computed"},
        "tmp_files": {"value": None, "source": "pending"},
    }}}


def _full(**extra):
    return ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, IDLE_REG, SDK,
                      stock_map=STOCK_MAP, duneos_map=DUNEOS_MAP, **extra)


def test_the_labels_come_from_the_firmware_and_the_default_is_the_last_one_with_blocks():
    assert BOOT_LABELS == ["kernel-ready", "boot-set"]
    assert BLOCK_LABELS == ["kernel-ready", "boot-set"]
    assert ni.CALLER_LOG_MIN_BYTES == LOG_MIN
    assert ni.last_label(IDLE_REG) == BOOT_LABELS[-1]


def test_slot_count_reads_the_ps_rows_with_and_without_the_thread_column():
    assert PS.splitlines()[0].rstrip().endswith("THREAD prio/core")
    assert ni.slot_count(PS) == 3
    assert ni.slot_count(PS_HEADER) == 0
    old = "\n".join(line.rsplit("     ", 1)[0] for line in PS.splitlines()[1:])
    assert ni.slot_count(old) == 3


def test_slot_count_ignores_the_total_row():
    total = _render(re.search(r'"(----\\r\\n%-15s[^"]*)"', PS_C)[1], "total", 300, 3, 6, 9, 12)
    assert ni.slot_count(PS + total) == 3


def test_free_transcript_parses():
    assert ni.parse_free(IDLE_FREE) == {"total": 250000, "used": 60000, "free": 190000,
                                        "largest": 80000, "low_water": 180000}


def test_every_row_with_its_provenance_and_the_exact_remainder():
    r = _full(budget=_budget({"k": 5000, "a": 20000}))
    assert r["label"] == "boot-set"
    assert r["gap"] == 280000 - 190000
    assert r["rows"]["tmp_files"] == TMP_BYTES == 6144
    assert r["rows"]["task_stacks"] == STACKS == 15408 + 608
    assert r["rows"]["iram_displaced_dram"] == DISPLACED == 16384
    assert r["rows"]["heap_overhead"] == OVERHEAD == 30000
    assert r["consumers"] == 25000
    assert r["rows"]["unattributed"] == (
        r["stock_boot_free"] - r["duneos_idle_free"] - r["consumers"]
        - TMP_BYTES - STACKS - DISPLACED - OVERHEAD)
    assert r["sources"] == {"tmp_files": "computed", "task_stacks": "computed",
                            "iram_displaced_dram": "map", "heap_overhead": "measured",
                            "unattributed": "computed"}


def test_heap_overhead_is_regions_minus_free_minus_listed_blocks():
    r = _full(label="kernel-ready")
    assert r["rows"]["heap_overhead"] == (100000 - 70000) - 5000


def test_the_callers_under_the_log_bound_are_reported_apart_not_folded_into_the_overhead():
    r = _full()
    assert r["small_callers"] == (7, 30, SMALL_BYTES)
    lines = ni.render(r)
    row = lines.index(next(x for x in lines if x.startswith("heap_overhead")))
    assert f"{OVERHEAD} measured" in lines[row]
    assert f"of which 7 callers under {LOG_MIN} B (30 blocks)" in lines[row + 1]
    assert f"{SMALL_BYTES} measured" in lines[row + 1]
    assert re.search(rf"allocator overhead and untraced\s+{OVERHEAD - SMALL_BYTES} computed", lines[row + 2])


def test_a_transcript_without_the_small_line_says_so():
    bare = "\n".join(x for x in IDLE_REG.splitlines() if " small " not in x) + "\n"
    r = ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, bare, SDK)
    assert r["small_callers"] is None
    assert any("not in the transcript" in x for x in ni.render(r))


def test_small_callers_larger_than_the_unlisted_heap_are_refused():
    big = IDLE_REG + small_line("boot-set", 1, 1, 60000)
    with pytest.raises(ValueError, match="small callers"):
        ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, big, SDK)


def test_iram_displaced_falls_back_to_the_region_dump_without_maps():
    r = ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, IDLE_REG, SDK)
    assert r["rows"]["iram_displaced_dram"] == 50000 - 20000
    assert r["sources"]["iram_displaced_dram"] == "measured"


def test_tcb_size_is_a_parameter():
    a = ni.task_stacks_bytes(SDK, 2, 0, tcb_bytes=100)
    b = ni.task_stacks_bytes(SDK, 2, 0, tcb_bytes=101)
    assert b - a == 6


def test_blocks_missing_or_exceeding_the_regions_is_refused():
    no_blocks = "\n".join(line for line in IDLE_REG.splitlines() if "heap blocks" not in line)
    with pytest.raises(ValueError, match="heap blocks"):
        ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, no_blocks, SDK)
    big = IDLE_REG + block_line("boot-set", 0x1, 0x0, 1, 90000)
    with pytest.raises(ValueError, match="exceed"):
        ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, big, SDK)


def test_missing_free_line_is_an_error():
    with pytest.raises(ValueError):
        ni.parse_free("nothing")


def _write_inputs(tmp_path: Path, consumers: dict) -> list[str]:
    files = {"stock_free": STOCK_FREE, "free": IDLE_FREE, "ps": PS, "tmp": TMP,
             "stock_regions": STOCK_REG, "regions": IDLE_REG, "config": SDK,
             "stock_map": STOCK_MAP, "map": DUNEOS_MAP}
    argv = ["ram-ledger", "itemize"]
    for flag, text in files.items():
        p = tmp_path / f"{flag}.txt"
        p.write_text(text)
        argv += [f"--{flag.replace('_', '-')}", str(p)]
    budget = tmp_path / "ram_budget.yaml"
    budget.write_text(yaml.safe_dump(_budget(consumers)))
    return argv + ["--budget", str(budget)]


def test_run_itemize_prints_rows_and_passes_within_the_limit(tmp_path):
    class A:
        pass
    argv = _write_inputs(tmp_path, {"k": 5000, "a": 20000})
    a = A()
    opts = dict(zip(argv[2::2], argv[3::2]))
    for key, flag in (("stock_free", "--stock-free"), ("free", "--free"), ("ps", "--ps"),
                      ("tmp", "--tmp"), ("stock_regions", "--stock-regions"),
                      ("regions", "--regions"), ("config", "--config"),
                      ("stock_map", "--stock-map"), ("map", "--map"), ("budget", "--budget")):
        setattr(a, key, opts[flag])
    a.cores = 2
    a.label = None
    lines: list[str] = []
    assert ni.run_itemize(a, out=lines.append) == 0
    text = "\n".join(lines)
    assert "heap_overhead" in text and "30000 measured" in text
    assert "iram_displaced_dram" in text and "16384 map" in text
    assert "unattributed" in text


def test_cli_itemize_exit_codes(tmp_path, capsys):
    argv = _write_inputs(tmp_path, {"k": 5000, "a": 20000})
    with pytest.raises(SystemExit) as ok:
        cli.main(argv)
    assert ok.value.code == 0
    out = capsys.readouterr().out
    assert "stock_boot_free 280000" in out and "gap 90000" in out
    assert "16016 computed" in out

    argv = _write_inputs(tmp_path, {"k": 0, "a": 0})
    with pytest.raises(SystemExit) as bad:
        cli.main(argv)
    assert bad.value.code == 1
    assert "exceeds 4096 B" in capsys.readouterr().out
