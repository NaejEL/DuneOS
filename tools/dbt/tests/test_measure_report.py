"""MEASURE-01: the report parser and ledger tool, the build variants, and the load scripts.

The golden lines come from tests/host/measure_golden.h, which test_measure.c checks the C
formatter against, so the writer and the parser cannot drift apart. The toolchain plugin is a
recorder (nothing builds); the CLI is entered through `dbt.cli.main`.
"""

import importlib.util
import os
import re
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, constants, kernel  # noqa: E402
from dbt.toolchain import _esp_idf_env as ESP_IDF_ENV  # noqa: E402

_spec = importlib.util.spec_from_file_location("measure_report", REPO_ROOT / "tools" / "measure-report.py")
mr = importlib.util.module_from_spec(_spec)
sys.modules["measure_report"] = mr
_spec.loader.exec_module(mr)

GOLDEN = dict(re.findall(r'#define GOLDEN_(\w+)\s+"(.*)"',
                         (REPO_ROOT / "tests/host/measure_golden.h").read_text()))
ENVS = ("DUNEOS_MEASURE", "DUNEOS_MEASURE_GPIO_OVERLAY", "DUNEOS_CPU_TRIAL")


def _clock(core, expect=160, measured="159.9", ok=1, freq="fixed"):
    return (f"measure: clock core={core} expect_mhz={expect} cpu_mhz={expect} measured_mhz={measured} "
            f"window_ms=200 stamp_ns=410 ok={ok} freq={freq}")


def _timer(core, lost=0):
    return GOLDEN["TIMER"].replace("core=1", f"core={core}").replace("lost=0", f"lost={lost}")


def _block(trigger="dump", run=3, body=None, dropped=0, lines=None, freq="fixed"):
    g = GOLDEN
    begin = g["BEGIN"].replace("trigger=dump", f"trigger={trigger}").replace("run=3", f"run={run}")
    begin = begin.replace("freq=fixed", f"freq={freq}")
    body = body if body is not None else [
        _clock(0), _clock(1), _timer(0), _timer(1), g["HIST"], g["IRQ"], g["TOP"], g["CPU"], g["WORK"],
        g["OWNISR"], g["GPIO"], g["FLASH"]]
    rows = [begin, *body]
    n = len(rows) if lines is None else lines
    return rows + [f"measure: end lines={n} dropped={dropped}"]


def _census(dropped=0, lines=2):
    return [GOLDEN["TASK"], GOLDEN["INTR"], f"measure: census_end lines={lines} dropped={dropped}"]


def _transcript(extra="", block=None, census=None):
    return "\n".join([
        "noise before", "[12.3] \x1b[0mmeasure: task name=old core=0 prio=1 cpu_ms=1 state=R",
        *(block if block is not None else _block()), *(census if census is not None else _census()),
        extra, "shell> "])


def test_golden_lines_parse_into_typed_fields():
    run = mr.parse_run(_transcript())
    assert run["begin"]["cpu_mhz"] == 160 and run["begin"]["board"] == "m5stack-cardputer"
    assert run["begin"]["trigger"] == "dump" and run["begin"]["freq"] == "fixed"
    assert run["hist"][("timer_task", "0")]["p999_us"] == 39.75
    assert run["irqoff"][(1, 1)]["max_us"] == 200.0 and run["irqoff"][(1, 1)]["gaps"] == 1
    assert run["irqoff"][(1, 1)]["waited_max_us"] == 63.75
    assert run["irqoff"][(1, 1)]["bound"] == "upper" and run["irqoff"][(1, 1)]["excm_as_l3"] == 1
    assert run["irqtop"][(1, 1)][0]["pc_first"] == "0x403a0b12"
    assert run["cpu"][0]["idle_pct"] == 90.0 and run["work"][1]["usable_mhz"] == 151.6
    assert run["cpu"][0]["idle_floor_pct"] == 88.0 and run["ownisr"][0]["total_pct"] == 2.1
    assert run["flash"]["erase"]["stops"] == 9 and run["flash"]["erase"]["stops_lost"] == 0
    assert run["timer"][1]["missed"] == 12 and run["gpio"]["merged"] == 3
    assert run["tasks"][0]["name"] == "wifi" and run["intrs"][0]["src"] == "WIFI_MAC,WIFI_BB"


def test_golden_clock_line_is_the_one_the_tool_reads():
    f = mr.parse_fields(GOLDEN["CLOCK"].split("clock", 1)[1])
    assert f["expect_mhz"] == 240 and f["measured_mhz"] == 239.8 and f["ok"] == 1 and f["freq"] == "fixed"
    assert mr.parse_fields(GOLDEN["END"].split("end", 1)[1]) == {"lines": 41, "dropped": 0}


def test_the_last_report_wins_and_a_cut_run_is_refused():
    old = _transcript(block=_block(run=1))
    assert mr.parse_run(old + "\n" + _transcript())["begin"]["run"] == 3
    with pytest.raises(mr.ReportError):
        mr.parse_run("\n".join(_block()[:3]))
    with pytest.raises(mr.ReportError):
        mr.parse_run("nothing here")


def test_the_automatic_report_is_never_taken_as_the_last_block():
    asked = _transcript(block=_block(run=3))
    after = "\n".join(_block(trigger="auto", run=4))
    assert mr.parse_run(asked + "\n" + after)["begin"]["run"] == 3
    with pytest.raises(mr.ReportError, match="periodic"):
        mr.parse_run(after)


def test_a_report_that_lost_lines_is_refused():
    with pytest.raises(mr.ReportError, match="dropped 7"):
        mr.parse_run(_transcript(block=_block(dropped=7)))
    with pytest.raises(mr.ReportError, match="missing lines"):
        mr.parse_run(_transcript(block=_block(lines=40)))
    cut = _block()
    del cut[5]
    with pytest.raises(mr.ReportError, match="missing lines"):
        mr.parse_run(_transcript(block=cut))
    with pytest.raises(mr.ReportError, match="census lost"):
        mr.parse_run(_transcript(census=_census(dropped=2)))
    with pytest.raises(mr.ReportError, match="census lost"):
        mr.parse_run(_transcript(census=_census(lines=3)))


def test_a_report_with_an_old_begin_line_is_refused():
    old = _block()
    old[0] = old[0].replace(" trigger=dump", "")
    with pytest.raises(mr.ReportError, match="older instrument"):
        mr.parse_run(_transcript(block=old))


def test_a_cpu_that_is_not_at_the_expected_frequency_is_refused():
    slow = _block(body=[_clock(0, ok=0, measured="138.8"), _clock(1), GOLDEN["HIST"]])
    with pytest.raises(mr.ReportError, match="138.8 MHz"):
        mr.parse_run(_transcript(block=slow))
    with pytest.raises(mr.ReportError, match="no `measure: clock`"):
        mr.parse_run(_transcript(block=_block(body=[_clock(0), GOLDEN["HIST"]])))


def test_a_run_is_checked_against_the_kernel_its_file_name_claims(tmp_path):
    log = tmp_path / "l.log"
    log.write_text(_transcript())
    runs = tmp_path / "runs"
    with pytest.raises(mr.ReportError, match="must be built for 240"):
        mr.add_run(log, "measure-cpu240", "m5stack-cardputer", "idle", runs_dir=runs)
    with pytest.raises(mr.ReportError, match="must be built for 360"):
        mr.add_run(log, "measure", "guition-jc4880p443c", "idle", runs_dir=runs)
    with pytest.raises(mr.ReportError, match="dynamic-frequency"):
        mr.add_run(log, "measure-cpu240dfs", "m5stack-cardputer", "idle", runs_dir=runs)
    fast = _block(body=[_clock(0, 240, "239.8"), _clock(1, 240, "239.9"), GOLDEN["HIST"]])
    log.write_text(_transcript(block=fast))
    assert mr.add_run(log, "measure-cpu240", "m5stack-cardputer", "idle", runs_dir=runs).exists()
    with pytest.raises(mr.ReportError, match="must be built for 160"):
        mr.add_run(log, "measure", "m5stack-cardputer", "idle", runs_dir=runs)


def test_lost_timer_pairs_make_the_report_a_bound_and_are_refused():
    lost = _block(body=[_clock(0), _clock(1), _timer(0, lost=3), GOLDEN["HIST"]])
    with pytest.raises(mr.ReportError, match="lost 3 timer event"):
        mr.parse_run(_transcript(block=lost))


def test_cycle_counted_figures_are_refused_when_the_clock_changes():
    dfs = _block(freq="dfs", body=[_clock(0, freq="dfs"), _clock(1, freq="dfs"), GOLDEN["HIST"]])
    run = mr.parse_run(_transcript(block=dfs))
    m = mr.metrics(run)
    assert m["freq"] == "dfs" and not any(k.startswith(("usable", "irq.")) for k in m)
    for rec in ("IRQ", "WORK", "OWNISR"):
        bad = _block(freq="dfs", body=[_clock(0, freq="dfs"), _clock(1, freq="dfs"), GOLDEN[rec]])
        with pytest.raises(mr.ReportError, match="CPU cycles"):
            mr.parse_run(_transcript(block=bad))
    stop = _block(freq="dfs", body=[_clock(0, freq="dfs"), _clock(1, freq="dfs"), GOLDEN["FLASH"]])
    with pytest.raises(mr.ReportError, match="CPU cycles"):
        mr.parse_run(_transcript(block=stop))


def test_load_figures_are_read_from_the_apps_own_lines():
    run = mr.parse_run(_transcript("netmem: source bytes=1 ms=2 kBps=612\ncycle_us mean=4000 max=4900"))
    assert run["extra"]["netmem_source_kBps"] == 612 and run["extra"]["bala_max_us"] == 4900


def test_table_and_metrics_name_the_figures_and_the_address():
    run = mr.parse_run(_transcript())
    m = mr.metrics(run)
    assert m["irq.l1.max_us.c1"] == 200.0 and m["timer_task.p99_us.c0"] == 19.75
    assert m["irq.l1.waited_us.c1"] == 63.75
    run["symbols"]["0x403a0b12"] = {"name": "spi_flash_op", "loc": "x.c:1"}
    assert "spi_flash_op .. 0x403a0b6e" in mr.table_of_run(run)


def test_addresses_are_resolved_through_an_injected_addr2line():
    calls = []

    def runner(cmd, **kw):
        calls.append(cmd)
        return SimpleNamespace(returncode=0, stdout="func_a\na.c:1\nfunc_b\nb.c:2\n", stderr="")

    run = mr.parse_run(_transcript())
    lines = mr.symbol_records(run, "x.elf", "addr2line", runner)
    assert calls[0][-2:] == ["0x403a0b12", "0x403a0b6e"]
    assert lines[0] == "measure: symbol pc=0x403a0b12 name=func_a loc=a.c:1"


def test_normalized_run_keeps_only_measure_lines(tmp_path):
    log = tmp_path / "l.log"
    log.write_text(_transcript("password=hunter2"))
    out = mr.add_run(log, "measure", "m5stack-cardputer", "idle", runs_dir=tmp_path / "runs")
    body = out.read_text()
    assert out.name == "measure__m5stack-cardputer__idle__1.txt"
    assert "hunter2" not in body and "noise" not in body and "old core=0" not in body
    assert mr.parse_run(body)["begin"]["run"] == 3


def _filed(tmp_path, n, **swap):
    """File one run whose figures are the golden ones with `swap` replaced; returns the runs dir."""
    log = tmp_path / f"{n}.log"
    text = _transcript()
    for old, new in swap.items():
        old = old.replace("__", "=")
        assert old in text, old
        text = text.replace(old, new)
    log.write_text(text)
    mr.add_run(log, "measure", "m5stack-cardputer", "idle", runs_dir=tmp_path / "runs")
    return tmp_path / "runs"


def test_ledger_cells_are_not_measured_until_a_run_exists_and_median_is_taken(tmp_path):
    for i, mhz in enumerate(("100.0", "150.0", "120.0")):
        runs = _filed(tmp_path, i, **{"usable_mhz__151.6": f"usable_mhz={mhz}"})
    text = mr.render_tables(mr.load_runs(runs))
    assert "| measure | m5stack-cardputer | idle | 3 |" in text and "120 [100-150]" in text
    assert "| measure | m5stack-cardputer | wifi-send | 0 | not measured" in text
    assert "n/a: RISC-V, no level-5 sampler" in text
    assert "| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | n/a" in text


def test_worst_case_columns_show_the_worst_run_not_the_median(tmp_path):
    """The median of runs [63, 70, 5000] hides the run that went wrong; the maximum shows it."""
    for i, (mx, p999, waited) in enumerate((("61.50", "39.75", "63.75"), ("70.00", "40.00", "64.00"),
                                           ("5000.00", "900.00", "4800.00"))):
        runs = _filed(tmp_path, i, **{"p999_us__39.75 max_us__61.50": f"p999_us={p999} max_us={mx}",
                                      "waited_max_us__63.75": f"waited_max_us={waited}"})
    got = mr.load_runs(runs)[("measure", "m5stack-cardputer", "idle")]
    assert mr.cell(got, "timer_task.max_us.c0") == "5000"
    assert mr.cell(got, "timer_task.p999_us.c0") == "900"
    assert mr.cell(got, "irq.l1.waited_us.c1") == "4800"
    assert mr.cell(got, "timer_task.p99_us.c0") == "19.75 [19.75-19.75]"
    assert mr.cell(got, "timer_task.n.c0") == "3000"
    assert mr.cell(got, "timer.missed.c1") == "36"


def test_the_where_of_a_cell_is_that_of_the_longest_run(tmp_path):
    runs = _filed(tmp_path, 0)
    runs = _filed(tmp_path, 1, **{"max_us__200.00 gaps": "max_us=900.00 gaps",
                                  "pc_first__0x403a0b12": "pc_first=0x40000001"})
    got = mr.load_runs(runs)[("measure", "m5stack-cardputer", "idle")]
    assert mr.cell(got, "irq.l1.where.c1") == "0x40000001 .. 0x403a0b6e"
    assert mr.cell(got, "irq.l1.max_us.c1") == "900"


def test_upper_bound_and_exception_mode_are_said_next_to_the_figure():
    l3 = GOLDEN["IRQ"].replace("level=1", "level=3")
    run = mr.parse_run(_transcript(block=_block(body=[_clock(0), _clock(1), GOLDEN["IRQ"], l3])))
    text = mr.table_of_run(run)
    assert "UPPER BOUND" in text and "exception-mode entries count as level 3" in text
    full = mr.table_of_run(mr.parse_run(_transcript()))
    assert "own interrupts taken out" in full and "included in every latency" in full
    tables = mr.render_tables({})
    assert "UPPER BOUND" in tables and "EXCM as L3" in tables and "L1 streak c0 (upper bound)" in tables


def test_withdrawn_runs_are_left_out_of_the_tables_and_listed(tmp_path):
    runs = tmp_path / "runs"
    runs.mkdir()
    (runs / "measure__m5stack-cardputer__idle__1.txt").write_text("measure: begin run=1 old format\n")
    (runs / mr.WITHDRAWN).write_text("# comment\nmeasure__m5stack-cardputer__idle__1.txt: first instrument\n")
    assert mr.load_runs(runs) == {}
    assert "first instrument" in mr.render_tables({}, runs_dir=runs)
    assert mr.withdrawn_runs(runs) == {"measure__m5stack-cardputer__idle__1.txt": "first instrument"}
    (runs / mr.WITHDRAWN).unlink()
    with pytest.raises(mr.ReportError):
        mr.load_runs(runs)


def test_every_shipped_run_is_either_valid_for_this_tool_or_withdrawn():
    gone = mr.withdrawn_runs()
    for path in (REPO_ROOT / "project/latency-runs").glob("*.txt"):
        if path.name in gone:
            continue
        mr.parse_run(path.read_text(encoding="utf-8"))
    for name in gone:
        assert (REPO_ROOT / "project/latency-runs" / name).is_file(), name
    ledger = (REPO_ROOT / "project/latency-ledger.md").read_text()
    assert all(name in ledger for name in gone)


def test_the_shipped_ledger_is_the_render_of_its_run_files():
    text = (REPO_ROOT / "project/latency-ledger.md").read_text()
    head, rest = text.split(mr.TABLES_BEGIN)
    generated = rest.split(mr.TABLES_END)[0]
    assert generated.strip() == mr.render_tables(mr.load_runs()).strip()
    assert "not measured" in generated


# --- build variants ----------------------------------------------------------------------

class _Plugin:
    TOOLCHAIN_MARKER = ".duneos_idf"

    def __init__(self):
        self.builds = []

    def find_toolchain_root(self):
        return Path("/idf")

    def write_toolchain_path_marker(self, root):
        pass

    def build_kernel(self, board_dir, build_dir, port, sdkconfig=None):
        self.builds.append({"dir": build_dir, "env": {k: os.environ.get(k) for k in ENVS}})
        return 0


@pytest.fixture
def harness(monkeypatch, tmp_path):
    plugin = _Plugin()
    enforced = []
    monkeypatch.setattr(kernel, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(constants, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(ESP_IDF_ENV, "_IDF_FILE", tmp_path / ".duneos_idf")
    monkeypatch.setattr(kernel, "ensure_board", lambda c: "m5stack-cardputer")
    monkeypatch.setattr(kernel, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(kernel, "enforce_sdkconfig", lambda *a, **kw: enforced.append((a, kw)))
    monkeypatch.setattr(kernel, "get_board_plugin",
                        lambda: (plugin, "xtensa", "esp32s3", {"board": {}}))
    for k in ENVS:
        monkeypatch.delenv(k, raising=False)
    return SimpleNamespace(plugin=plugin, enforced=enforced, root=tmp_path)


def test_default_build_has_no_variant_and_ignores_stray_variables(harness, monkeypatch):
    for k in ENVS:
        monkeypatch.setenv(k, "240" if k == "DUNEOS_CPU_TRIAL" else "1")
    cli.main(["flash", "kernel", "--build-only"])
    (b,) = harness.plugin.builds
    assert b["dir"] == harness.root / "build-m5stack-cardputer"
    assert set(b["env"].values()) == {None}
    assert os.environ["DUNEOS_MEASURE"] == "1"


@pytest.mark.parametrize("flags,suffix,env", [
    (["--measure"], "measure", {"DUNEOS_MEASURE": "1"}),
    (["--cpu-trial", "240"], "cpu240", {"DUNEOS_CPU_TRIAL": "240"}),
    (["--cpu-trial", "240dfs"], "cpu240dfs", {"DUNEOS_CPU_TRIAL": "240dfs"}),
    (["--measure", "--cpu-trial", "240"], "measure-cpu240",
     {"DUNEOS_MEASURE": "1", "DUNEOS_CPU_TRIAL": "240"}),
])
def test_each_variant_has_its_own_dir_and_only_its_own_variables(harness, flags, suffix, env):
    cli.main(["flash", "kernel", "--build-only", *flags])
    (b,) = harness.plugin.builds
    assert b["dir"] == harness.root / f"build-m5stack-cardputer.{suffix}"
    assert {k: v for k, v in b["env"].items() if v} == env


def test_measure_gpio_needs_measure_and_is_written_next_to_the_build(harness):
    with pytest.raises(SystemExit):
        cli.main(["flash", "kernel", "--build-only", "--measure-gpio", "5"])
    cli.main(["flash", "kernel", "--build-only", "--measure", "--measure-gpio", "5"])
    overlay = harness.root / "build-m5stack-cardputer.measure" / kernel.MEASURE_GPIO_OVERLAY_NAME
    assert overlay.read_text() == "CONFIG_DUNEOS_MEASURE_GPIO=5\n"


def test_measurement_does_not_combine_with_the_other_variants(harness):
    for other in (["--net-tune", "wifi"], ["--no-psram-exec"]):
        with pytest.raises(SystemExit):
            cli.main(["flash", "kernel", "--build-only", "--measure", *other])
    assert harness.plugin.builds == []


def test_nothing_that_ships_selects_a_measurement_or_240_mhz_kernel():
    needles = ("DUNEOS_MEASURE", "DUNEOS_CPU_TRIAL", "sdkconfig.measure", "sdkconfig.cpu240",
               "DUNEOS_DIAG_MEASURE", "DUNEOS_DIAG_CPU_DFS", "CPU_FREQ_MHZ_240", "PM_ENABLE")
    shipped = list((REPO_ROOT / "boards").glob("*/board.yaml")) + \
        list((REPO_ROOT / "profiles").glob("*/profile.yaml")) + \
        [REPO_ROOT / "sdkconfig.defaults"] + list((REPO_ROOT / "boards").glob("*/init.yaml")) + \
        list((REPO_ROOT / "tools/dbt").glob("release*.py")) + [REPO_ROOT / "tools/dbt/system.py",
                                                               REPO_ROOT / "tools/duneos-bspgen.py"]
    for path in shipped:
        text = path.read_text(encoding="utf-8")
        for needle in needles:
            assert needle not in text, f"{path.relative_to(REPO_ROOT)} mentions {needle}"


def test_the_kconfig_symbols_default_to_off_and_only_the_overlays_set_them():
    kc = (REPO_ROOT / "kernel/duneos_kernel/Kconfig").read_text()
    for sym in ("DUNEOS_DIAG_MEASURE", "DUNEOS_DIAG_CPU_DFS"):
        block = kc.split(f"config {sym}\n")[1].split("\nconfig ")[0]
        assert "default n" in block or "default y" not in block
    assert (REPO_ROOT / "kconfig/sdkconfig.measure").read_text().count("CONFIG_DUNEOS_DIAG_MEASURE=y") == 1
    assert "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y" in (REPO_ROOT / "kconfig/sdkconfig.cpu240").read_text()
    assert "CONFIG_DUNEOS_DIAG_MEASURE" not in (REPO_ROOT / "sdkconfig.defaults").read_text()


def test_the_expected_frequency_is_stated_by_the_overlays_not_by_a_default_that_follows_the_build():
    kc = (REPO_ROOT / "kernel/duneos_kernel/Kconfig").read_text()
    block = kc.split("config DUNEOS_MEASURE_EXPECT_MHZ\n")[1].split("\nconfig ")[0]
    assert "default 160" in block and "default 360 if IDF_TARGET_ESP32P4" in block
    for name in ("kconfig/sdkconfig.cpu240", "kconfig/sdkconfig.cpu240-dfs"):
        assert "CONFIG_DUNEOS_MEASURE_EXPECT_MHZ=240" in (REPO_ROOT / name).read_text()
    assert "EXPECT_MHZ" not in (REPO_ROOT / "kconfig/sdkconfig.measure").read_text()


def _function(text, start, end):
    return text.split(start, 1)[1].split(end, 1)[0]


def test_latency_is_timed_on_clocks_the_cpu_frequency_does_not_drive():
    src = (REPO_ROOT / "kernel/duneos_kernel/src/diag/measure.c").read_text()
    paths = [_function(src, "static bool IRAM_ATTR on_timer_alarm", "static void floor_update"),
             _function(src, "static void top_task", "/* ---- GPIO interrupt"),
             _function(src, "static void IRAM_ATTR gpio_isr", "static void gpio_stats_reset"),
             _function(src, "static void gpio_task", "/* A low-priority generator")]
    for body in paths:
        assert "units_from_cycles" not in body and "esp_clk_cpu_freq" not in body and "s_mhz" not in body.replace(
            "floor_update", "")
    assert "auto_reload_on_alarm = true" not in src and "reload_count" not in src.replace(".reload_count = 0", "")
    assert "cycles() - s_gpio" not in src and "s_gpio_t_set" not in src


def test_nothing_counted_in_cpu_cycles_is_printed_when_the_clock_changes():
    src = (REPO_ROOT / "kernel/duneos_kernel/src/diag/measure.c").read_text()
    assert "#ifdef CONFIG_DUNEOS_DIAG_CPU_DFS" in src and "#define FREQ_FIXED 0" in src
    core = _function(src, "static void report_core", "static void report(bool automatic)")
    assert "if (!FREQ_FIXED) return;" in core
    assert core.index("if (!FREQ_FIXED) return;") < core.index("measure_fmt_ownisr(") < core.index("measure_fmt_work(")
    assert "for (int k = 0; k < 2 && FREQ_FIXED; k++)" in core and "if (FREQ_FIXED)\n        add_line" in core
    assert "FREQ_FIXED ? own_us : MEASURE_NO_OWN" in core


# --- the load scripts ------------------------------------------------------------------------

SCRIPTS = sorted((REPO_ROOT / "tests/board").glob("measure-*.yaml"))


def test_one_script_per_role_exists():
    names = {p.stem for p in SCRIPTS}
    assert {"measure-idle", "measure-wifi-send", "measure-wifi-receive", "measure-usb",
            "measure-wifi-usb", "measure-data", "measure-display", "measure-bala"} <= names


@pytest.mark.parametrize("path", SCRIPTS, ids=lambda p: p.stem)
def test_load_scripts_hold_no_secret_no_sound_and_no_motor(path):
    text = path.read_text(encoding="utf-8")
    assert not re.search(r"(?i)psk|passw|passphrase|--key\b|secret|\bsound\b.*\bon\b", text.split("steps:")[1])
    commands = [s.get("command", "") for s in yaml.safe_load(text)["steps"]]
    for cmd in commands:
        for ssid in re.findall(r"connect (\S+)|ap_smoke (\S+)", cmd):
            assert set(ssid) - {""} <= {"net-ram-peer"}
        assert not re.search(r"\b(beep|play|tone|speaker|aplay|dsp|motor)\b", cmd), cmd
        if cmd.startswith("bala"):
            assert re.match(r"bala probe --(timing \d+|watch)\b", cmd), cmd


@pytest.mark.parametrize("path", [p for p in SCRIPTS if "peer" not in p.stem and "current" not in p.stem],
                         ids=lambda p: p.stem)
def test_load_scripts_run_the_same_measurement_steps(path):
    text = path.read_text(encoding="utf-8")
    for token in ("echo reset > /tmp/measure.ctl", "echo dump > /tmp/measure.ctl", "cat /run/measure",
                  "echo census > /tmp/measure.ctl", "cat /run/measure_census", "kind: klog"):
        assert token in text


@pytest.mark.parametrize("path", [p for p in SCRIPTS if "peer" not in p.stem and "current" not in p.stem],
                         ids=lambda p: p.stem)
def test_load_scripts_require_the_cpu_clock_to_be_the_one_expected(path):
    steps = yaml.safe_load(path.read_text(encoding="utf-8"))["steps"]
    report = next(s for s in steps if s.get("command") == "cat /run/measure")
    patterns = [re.compile(x) for x in report["expect"]]
    for core in (0, 1):
        good = (f"measure: clock core={core} expect_mhz=160 cpu_mhz=160 measured_mhz=159.9 window_ms=200 "
                f"stamp_ns=410 ok=1 freq=fixed")
        assert any(rx.search(good) for rx in patterns if "clock" in rx.pattern), core
    bad = ("measure: clock core=0 expect_mhz=240 cpu_mhz=160 measured_mhz=160.0 window_ms=200 "
           "stamp_ns=410 ok=0 freq=fixed")
    assert not any(rx.search(bad) for rx in patterns if "clock" in rx.pattern)
    not_expected = [re.compile(x) for x in report.get("expect_not", [])]
    assert any(rx.search(bad) for rx in not_expected)
    assert not any(rx.search(good) for rx in not_expected)
    assert any(rx.search("measure: end lines=5 dropped=0") for rx in patterns)
    assert any(rx.search("measure: end lines=5 dropped=3") for rx in not_expected)
