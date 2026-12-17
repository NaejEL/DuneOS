"""PORT-INV-01: project/port-inventory.md and the tree agree.

The scan (`dbt.port_inventory`) and the doc are both read from the git index
(LEG-38), so a new ESP-IDF touchpoint without a row turns this red.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, port_inventory as pi  # noqa: E402

DOC = pi.DOC_PATH
LOADER = "kernel/duneos_loader/src/loader.c"
SUPERVISOR = "kernel/duneos_kernel/src/supervisor.c"


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    return git("cat-file", "blob", git("ls-files", "-s", "--", path).split()[1])


def tracked():
    return git("ls-files").split("\n")


def index_scan():
    return pi.scan(tracked(), blob)


def test_doc_is_tracked_and_not_in_the_published_wiki():
    assert DOC in tracked()
    assert not DOC.startswith("docs/")
    assert "port-inventory" not in blob("mkdocs.yml")


def test_scan_floor():
    found = index_scan()
    assert len(found) >= 80, len(found)
    expect = {
        LOADER: "isa",
        "kernel/duneos_kernel/src/osal_freertos.c": "rtos",
        "arch/xtensa_esp32s3/hal/hal_gpio.c": "inc",
        "tools/dbt/toolchain/esp_idf.py": "tool",
        "tools/duneos-bspgen.py": "cfg",
    }
    for path, kind in expect.items():
        assert kind in found.get(path, {}), (path, kind)


def test_inventory_matches_tree():
    assert pi.check(blob(DOC), index_scan()) == []


DOC_ROWS = ("| File | Kinds | Interface | Phase 28 action | Note |\n"
            "| --- | --- | --- | --- | --- |\n")


def row(path, kinds="inc", iface="none", action="keep", note=""):
    return f"| `{path}` | {kinds} | {iface} | {action} | {note} |\n"


def test_gate_is_red_on_unlisted_file():
    path = "kernel/duneos_kernel/src/drivers/drv_new.c"
    found = pi.scan([path], lambda p: '#include "esp_log.h"\n')
    problems = pi.check(DOC_ROWS, found)
    assert any(p.startswith(f"{path}: missing row") for p in problems), problems


def test_gate_is_red_on_stale_row():
    problems = pi.check(DOC_ROWS + row("kernel/gone.c"), {})
    assert any(p.startswith("kernel/gone.c: stale row") for p in problems), problems


def test_gate_is_red_on_kind_mismatch():
    path = "kernel/duneos_kernel/src/klog.c"
    found = pi.scan([path], lambda p: '#include "esp_log.h"\nxTaskCreate(0);\n')
    assert set(found[path]) == {"inc", "rtos"}
    problems = pi.check(DOC_ROWS + row(path, "inc"), found)
    assert any(p.startswith(path) and "rtos" in p for p in problems), problems


def test_comment_only_mention_is_not_a_touchpoint():
    c_text = ("/* Xtensa esp_err_t esp_restart(void) */\n"
              "// esp_err_t and xTaskCreate\n"
              "int plain(void) { return 0; }\n")
    assert pi.scan_text("kernel/duneos_kernel/src/x.c", c_text) == {}
    py_text = "# ESP-IDF idf.py xtensa\nx = 1\n"
    assert pi.scan_text("tools/dbt/x.py", py_text) == {}
    live = pi.scan_text("kernel/duneos_kernel/src/x.c",
                        'int f(void) { return ESP_OK; } /* ESP_FAIL */\n')
    assert live == {"api": [1]}


def test_own_names_are_not_freertos():
    text = "int port_num = 1; int config_path = 2; int portable;\n"
    assert pi.scan_text("kernel/duneos_kernel/src/x.c", text) == {}


def test_rows_use_known_vocabulary():
    rows = pi.parse_rows(blob(DOC))
    assert rows
    assert pi.vocabulary_problems(rows) == []
    by_path = {r[0]: r for r in rows}
    for path, iface in (("arch/xtensa_esp32s3/hal/hal_gpio.c", "HAL"),
                        ("kernel/duneos_kernel/src/osal_freertos.c", "OSAL"),
                        ("tools/dbt/toolchain/esp_idf.py", "toolchain-plugin"),
                        ("arch/xtensa_esp32s3/arch.cmake", "arch.cmake")):
        assert by_path[path][2] == iface, path


def test_vocabulary_gate_is_red():
    bad = [("a.c", ("inc",), "magic", "yolo", ""),
           ("b.c", ("inc",), "none", "port", ""),
           ("arch/x/hal/hal_a.c", ("inc",), "none", "keep", "")]
    text = " ".join(pi.vocabulary_problems(bad))
    assert "unknown interface 'magic'" in text
    assert "unknown action 'yolo'" in text
    assert "b.c: action 'port' needs a note" in text
    assert "must be 'HAL'" in text


def test_phase28_plan_lists_extract_rows():
    doc = blob(DOC)
    rows = {r[0]: r for r in pi.parse_rows(doc)}
    plan = pi.plan_paths(doc)
    for path in (LOADER, SUPERVISOR):
        assert rows[path][3] == "extract", path
        assert path in plan, path
    for path, _k, _i, action, _n in rows.values():
        if action in ("extract", "port", "retarget"):
            assert path in plan, path


def test_cli_port_inventory(capsys):
    cli.main(["port-inventory", "--check"])
    capsys.readouterr()
    cli.main(["port-inventory"])
    out = capsys.readouterr().out.splitlines()
    assert any(re.fullmatch(r"kernel/duneos_loader/src/loader\.c:\d+:isa", l)
               for l in out)


def test_cli_check_fails_on_drift(monkeypatch, capsys):
    monkeypatch.setattr(pi, "check", lambda doc, found: ["x.c: missing row"])
    with pytest.raises(SystemExit) as exc:
        cli.main(["port-inventory", "--check"])
    assert exc.value.code
    assert "x.c: missing row" in capsys.readouterr().err


def test_function_pointer_member_is_an_api_touchpoint():
    text = "typedef struct { void (*esp_restart)(void); } t;\n"
    assert pi.scan_text("kernel/duneos_kernel/include/duneos/x.h", text) == {
        "api": [1]}


def test_cmake_component_requires_is_cfg():
    comment_only = "list(APPEND K_REQUIRES\n    foo  # esp_timer\n)\n"
    assert pi.scan_text("arch/x/arch.cmake", comment_only) == {}
    kernel = "list(APPEND DUNEOS_KERNEL_REQUIRES\n    esp_timer\n)\n"
    assert pi.scan_text("arch/x/arch.cmake", kernel) == {"cfg": [2]}
    reg = "foo(\n    REQUIRES duneos_kernel esp_driver_gpio\n)\n"
    assert pi.scan_text("platform/esp_idf/duneos_entry/CMakeLists.txt", reg) == {"cfg": [2]}
    plain = "set(X esp_timer)\nfoo(REQUIRES duneos_kernel)\n"
    assert pi.scan_text("platform/esp_idf/duneos_entry/CMakeLists.txt", plain) == {}
