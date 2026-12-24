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


def _transcript(extra=""):
    g = GOLDEN
    return "\n".join([
        "noise before", "[12.3] \x1b[0mmeasure: task name=old core=0 prio=1 cpu_ms=1 state=R",
        g["BEGIN"], g["HIST"], g["IRQ"], g["TOP"], g["CPU"], g["WORK"], g["FLASH"], g["END"],
        g["TASK"], g["INTR"], extra, "shell> "])


def test_golden_lines_parse_into_typed_fields():
    run = mr.parse_run(_transcript())
    assert run["begin"]["cpu_mhz"] == 160 and run["begin"]["board"] == "m5stack-cardputer"
    assert run["hist"][("timer_task", "0")]["p999_us"] == 39.75
    assert run["irqoff"][(1, 1)]["max_us"] == 200.0 and run["irqoff"][(1, 1)]["gaps"] == 1
    assert run["irqoff"][(1, 1)]["waited_max_us"] == 63.75
    assert run["irqtop"][(1, 1)][0]["pc_first"] == "0x403a0b12"
    assert run["cpu"][0]["idle_pct"] == 90.0 and run["work"][1]["usable_mhz"] == 151.8
    assert run["flash"]["erase"]["stops"] == 9
    assert run["tasks"][0]["name"] == "wifi" and run["intrs"][0]["src"] == "WIFI_MAC,WIFI_BB"


def test_the_last_report_wins_and_a_cut_run_is_refused():
    old = _transcript().replace("run=3", "run=1")
    assert mr.parse_run(old + "\n" + _transcript())["begin"]["run"] == 3
    with pytest.raises(mr.ReportError):
        mr.parse_run("\n".join([GOLDEN["BEGIN"], GOLDEN["HIST"]]))
    with pytest.raises(mr.ReportError):
        mr.parse_run("nothing here")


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


def test_ledger_cells_are_not_measured_until_a_run_exists_and_median_is_taken(tmp_path):
    runs = tmp_path / "runs"
    for i, mhz in enumerate(("100.0", "150.0", "120.0")):
        log = tmp_path / f"{i}.log"
        log.write_text(_transcript().replace("usable_mhz=151.8", f"usable_mhz={mhz}"))
        mr.add_run(log, "measure", "m5stack-cardputer", "idle", runs_dir=runs)
    text = mr.render_tables(mr.load_runs(runs))
    assert "| measure | m5stack-cardputer | idle | 3 |" in text and "120 [100-150]" in text
    assert "| measure | m5stack-cardputer | wifi-send | 0 | not measured" in text
    assert "n/a: RISC-V, no level-5 sampler" in text
    assert "| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | n/a" in text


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
    assert (REPO_ROOT / "sdkconfig.measure").read_text().count("CONFIG_DUNEOS_DIAG_MEASURE=y") == 1
    assert "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y" in (REPO_ROOT / "sdkconfig.cpu240").read_text()
    assert "CONFIG_DUNEOS_DIAG_MEASURE" not in (REPO_ROOT / "sdkconfig.defaults").read_text()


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
