"""`dbt ram-ledger itemize`: every row from transcripts, two maps and an sdkconfig.h written
into tmp_path (LEG-38: nothing read from the tree, no subprocess)."""
import sys
from pathlib import Path

import pytest
import yaml

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from dbt import cli  # noqa: E402
from dbt import netledger_items as ni  # noqa: E402

STOCK_FREE = "INTERNAL  total 300000  used  20000  free 280000\nlargest 100000  low-water 270000\n"
IDLE_FREE = "INTERNAL  total 250000  used  60000  free 190000\nlargest  80000  low-water 180000\n"
PS = "NAME DATA STACK HEAP\nshell 100 1/2 3/4\nlogd 100 1/2 3/4\n"
TMP = "- 4080  a\n- 1  b\n- 0  c\n"
STOCK_REG = ("heap internal region 0 start=0x3ffb0000 size=100000 free=90000 largest=90000 caps=0x0804\n"
             "heap iram region 1 start=0x40370000 size=50000 free=50000 largest=50000 caps=0x0001\n")
IDLE_REG = (
    "heap kernel-ready region 0 start=0x3ffb0000 size=100000 free=70000 largest=70000 caps=0x0804\n"
    "heap kernel-ready region 1 start=0x40370000 size=30000 free=30000 largest=30000 caps=0x0001\n"
    "heap blocks kernel-ready caller=0x40081234 parent=0x0 count=1 bytes=5000\n"
    "heap launched region 0 start=0x3ffb0000 size=100000 free=40000 largest=40000 caps=0x0804\n"
    "heap launched region 1 start=0x40370000 size=20000 free=20000 largest=20000 caps=0x0001\n"
    "heap blocks launched caller=0x40081234 parent=0x40081000 count=2 bytes=20000\n"
    "heap blocks launched caller=0x40085678 parent=0x0 count=1 bytes=10000\n")
SDK = ("#define CONFIG_ESP_MAIN_TASK_STACK_SIZE 3584\n#define CONFIG_ESP_TIMER_TASK_STACK_SIZE 3584\n"
       "#define CONFIG_FREERTOS_IDLE_TASK_STACKSIZE 1536\n#define CONFIG_ESP_IPC_TASK_STACK_SIZE 1280\n")
STOCK_MAP = "                0x00000000400a1000                _iram_end = .\n"
DUNEOS_MAP = "                0x00000000400a5000                _iram_end = .\n"

TMP_BYTES = 2 * 2048 + 2048
STACKS = 3584 * 2 + (1536 + 1280) * 2 + 6 * ni.TASK_TCB_BYTES + 2 * ni.APP_SLOT_BYTES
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


def test_every_row_with_its_provenance_and_the_exact_remainder():
    r = _full(budget=_budget({"k": 5000, "a": 20000}))
    assert r["label"] == "launched"
    assert r["gap"] == 280000 - 190000
    assert r["rows"]["tmp_files"] == TMP_BYTES == 6144
    assert r["rows"]["task_stacks"] == STACKS == 15408
    assert r["rows"]["iram_displaced_dram"] == DISPLACED == 16384
    assert r["rows"]["heap_overhead"] == OVERHEAD == 30000
    assert r["consumers"] == 25000
    assert r["rows"]["unattributed"] == (
        r["stock_boot_free"] - r["duneos_idle_free"] - r["consumers"]
        - TMP_BYTES - STACKS - DISPLACED - OVERHEAD) == -2936
    assert r["sources"] == {"tmp_files": "computed", "task_stacks": "computed",
                            "iram_displaced_dram": "map", "heap_overhead": "measured",
                            "unattributed": "computed"}


def test_heap_overhead_is_regions_minus_free_minus_listed_blocks():
    r = _full(label="kernel-ready")
    assert r["rows"]["heap_overhead"] == (100000 - 70000) - 5000


def test_iram_displaced_falls_back_to_the_region_dump_without_maps():
    r = ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, IDLE_REG, SDK)
    assert r["rows"]["iram_displaced_dram"] == 50000 - 20000
    assert r["sources"]["iram_displaced_dram"] == "measured"


def test_tcb_size_is_a_parameter():
    a = ni.task_stacks_bytes(SDK, 2, 0, tcb_bytes=100)
    b = ni.task_stacks_bytes(SDK, 2, 0, tcb_bytes=101)
    assert b - a == 6


def test_blocks_missing_or_exceeding_the_regions_is_refused():
    no_blocks = "\n".join(line for line in IDLE_REG.splitlines() if "blocks" not in line)
    with pytest.raises(ValueError, match="heap blocks"):
        ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, no_blocks, SDK)
    big = IDLE_REG + "heap blocks launched caller=0x1 parent=0x0 count=1 bytes=90000\n"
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
    assert "unattributed" in text and "-2936 computed" in text


def test_cli_itemize_exit_codes(tmp_path, capsys):
    argv = _write_inputs(tmp_path, {"k": 5000, "a": 20000})
    with pytest.raises(SystemExit) as ok:
        cli.main(argv)
    assert ok.value.code == 0
    out = capsys.readouterr().out
    assert "stock_boot_free 280000" in out and "gap 90000" in out
    assert "15408 computed" in out

    argv = _write_inputs(tmp_path, {"k": 0, "a": 0})
    with pytest.raises(SystemExit) as bad:
        cli.main(argv)
    assert bad.value.code == 1
    assert "exceeds 4096 B" in capsys.readouterr().out
