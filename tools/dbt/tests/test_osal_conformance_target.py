"""The OSAL conformance suite on the target: the opt-in diagnostic kernel and its safeguards.

What is read from the tree is read from the git index (LEG-38): the overlay is applied only by its
own variable and flag, no shipped configuration sets it, the Kconfig default is off, and every
two-core test of the suite has a seeded fault that the fault programs run.
"""

import os
import re
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import kernel, qemu  # noqa: E402
from dbt.builddir import kernel_build_dir  # noqa: E402

OVERLAY = "kconfig/sdkconfig.osal-conformance"
SYMBOL = "CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE"
SUITE = "tests/host/osal_conformance_suite.c"
FAULTS = "tests/host/test_osal_conformance_faults.c"
MARK = "The clauses on two cores"


def blob(path):
    entry = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path],
                           capture_output=True, check=True).stdout.decode().split()
    assert entry, f"{path} is not tracked"
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", entry[1]],
                          capture_output=True, check=True).stdout.decode()


def tracked():
    return subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files"],
                          capture_output=True, check=True).stdout.decode().split("\n")


def seen_by(args):
    seen = {}

    def probe(a):
        seen["env"] = os.environ.get(kernel.CONFORMANCE_ENV)

    kernel._overlay_env(probe)(args)
    return seen["env"]


def test_only_the_flag_turns_the_variable_on(monkeypatch):
    monkeypatch.delenv(kernel.CONFORMANCE_ENV, raising=False)
    assert seen_by(SimpleNamespace(conformance=True)) == "1"
    assert seen_by(SimpleNamespace()) is None
    assert kernel.CONFORMANCE_ENV not in os.environ


def test_a_variable_left_in_the_shell_does_not_turn_the_product_build_into_the_diagnostic_one(monkeypatch):
    monkeypatch.setenv(kernel.CONFORMANCE_ENV, "1")
    assert seen_by(SimpleNamespace()) is None
    assert os.environ[kernel.CONFORMANCE_ENV] == "1"


def test_the_diagnostic_kernel_has_its_own_build_directory():
    assert kernel_build_dir("m5stack-cardputer", kernel.CONFORMANCE_VARIANT).name == \
        "build-m5stack-cardputer.conformance"
    assert kernel_build_dir("m5stack-cardputer").name == "build-m5stack-cardputer"


def test_the_overlay_sets_only_the_one_symbol():
    lines = [ln for ln in blob(OVERLAY).splitlines() if ln.strip() and not ln.startswith("#")]
    assert lines == [f"{SYMBOL}=y"]


def test_the_platform_applies_the_overlay_only_for_the_variable():
    text = blob("platform/esp_idf/setup.cmake")
    assert kernel.CONFORMANCE_ENV in text and OVERLAY in text
    block = text[text.index(kernel.CONFORMANCE_ENV) - 60:]
    assert block.split("endif()")[0].count("list(APPEND SDKCONFIG_DEFAULTS") == 1
    assert kernel.CONFORMANCE_OVERLAY == OVERLAY


def test_the_kconfig_default_is_off_and_nothing_shipped_turns_it_on():
    kconfig = blob("kernel/duneos_kernel/Kconfig")
    entry = kconfig[kconfig.index("config DUNEOS_DIAG_OSAL_CONFORMANCE"):]
    assert re.search(r"default n", entry.split("\nconfig ")[0])
    allowed = {OVERLAY, "kernel/duneos_kernel/Kconfig"}
    for path in tracked():
        if path in allowed or not path or path.startswith(("docs/", "tools/dbt/tests/", "project/")):
            continue
        if path.endswith((".yaml", ".defaults", ".board")) or path.startswith(("sdkconfig", "kconfig/")):
            assert SYMBOL not in blob(path), f"{path} turns the diagnostic build on"


def test_the_sources_are_compiled_only_under_the_symbol():
    text = blob("kernel/duneos_kernel/sources.cmake")
    block = text[text.index("if(CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE)"):].split("endif()")[0]
    assert "osal_conformance_target.c" in block
    assert "tests/host/osal_conformance_suite.c" in block
    assert "tests/host/osal_conformance_runner.c" in block
    for line in blob("kernel/duneos_kernel/CMakeLists.txt").splitlines():
        assert "osal_conformance" not in line


def test_the_backend_counter_exists_only_in_the_diagnostic_build():
    text = blob("kernel/duneos_kernel/src/osal_freertos_esp.c")
    for use in re.finditer(r"s_task_sem_released", text):
        before = text[:use.start()]
        assert before.rfind("#ifdef CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE") > before.rfind("#endif")


def test_the_flag_is_on_flash_kernel_and_on_qemu():
    cli = blob("tools/dbt/cli.py")
    assert cli.count('"--conformance"') == 2


def test_the_target_run_prints_the_line_the_emulator_and_the_script_wait_for():
    target = blob("kernel/duneos_kernel/src/diag/osal_conformance_target.c")
    assert '#define DONE_MARK "OSAL-CONFORMANCE-DONE"' in target
    assert 'DONE_MARK " cores=%d run=%d failed=%d skipped=%d verdict=%s"' in target
    done = "OSAL-CONFORMANCE-DONE cores=2 run=58 failed=0 skipped=0 verdict=PASS"
    pattern = qemu.CONFORMANCE_ASSERTIONS[0][1]
    assert re.search(pattern, done)
    for bad in (done.replace("failed=0", "failed=1"), done.replace("skipped=0", "skipped=1"),
                done.replace("verdict=PASS", "verdict=FAIL")):
        assert not re.search(pattern, bad)
    assert re.search(qemu.CONFORMANCE_FAILURES[0][1], done.replace("verdict=PASS", "verdict=FAIL"))
    script = blob("tests/board/osal-conformance.yaml")
    assert "OSAL-CONFORMANCE-DONE cores=2 run=" in script


def test_the_emulator_run_passes_on_a_good_log_and_not_on_a_failed_one():
    good = "OSAL-CONFORMANCE-BEGIN cores=2\n" + "PASS C1/x (portable)\nOSAL-CONFORMANCE-DONE cores=2 run=58 failed=0 skipped=0 verdict=PASS\n"
    bad = "OSAL-CONFORMANCE-BEGIN cores=2\n" + "FAIL C1/x (portable)\nOSAL-CONFORMANCE-DONE cores=2 run=58 failed=1 skipped=0 verdict=FAIL\n"
    p = qemu.CONFORMANCE_PAYLOAD
    for text, ok in ((good, True), (bad, False)):
        m = qemu.SmokeMatcher(assertions=p.assertions, progress=p.progress,
                              app_failures=p.app_failures)
        m.feed(text)
        assert m.all_matched is ok
        assert m.app_failed is (not ok)
        assert not m.panicked


def test_every_two_core_test_has_a_seeded_fault_the_fault_programs_run():
    suite = blob(SUITE)
    new = suite[suite.index(MARK):]
    tests = re.findall(r"^OSAL_TEST\(\s*(C\d+)\s*,\s*\w+\s*,\s*(\w+)\s*\)", new, re.MULTILINE)
    assert len(tests) >= 8
    faults = blob(FAULTS)
    caught = set(re.findall(r'"(C\d+)",\s*"(\w+)"\s*\}', faults))
    assert set(tests) == caught


def test_the_fault_programs_are_in_the_host_gate():
    make = blob("tests/host/Makefile")
    assert "TESTS += test_osal_conformance_faults test_osal_conformance_faults_freertos" in make
    assert "test_osal_conformance_faults_freertos ]" in make
