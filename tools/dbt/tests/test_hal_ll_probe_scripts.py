"""The probe scripts fail when the saved klog has no `backend=` line.

A probe build compares two backends; a klog that lost its first lines (a small ring overwrote them)
would compare nothing and still pass. Every klog step of the probe scripts carries
an `expect` for the backend line, and dbt's own klog check reports it missing on a dump without it.
The sample lines are built from the probes' own format strings, so a changed format fails here.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import shell  # noqa: E402

SCRIPTS = {"uart-probe": "uart", "uart-probe-cardputer": "uart", "i2c-probe": "i2c", "gpio-probe": "gpio",
           "periph-probe": "rmt", "periph-probe-tembed": "enc",
           "periph-probe-m5core": "rmt", "periph-probe-guition": "i2s",
           "chip-probe": "chip"}
PROBES = {"uart": "arch/xtensa_esp32s3/hal/hal_uart_probe.c",
          "i2c": "arch/xtensa_esp32s3/hal/hal_i2c_probe.c",
          "gpio": "arch/xtensa_esp32s3/hal/hal_gpio_probe.c",
          "enc": "arch/xtensa_esp32s3/hal/hal_encoder_probe.c",
          "rmt": "arch/xtensa_esp32s3/hal/hal_rmt_probe.c",
          "i2s": "arch/xtensa_esp32s3/hal/hal_i2s_probe.c",
          "chip": "arch/xtensa_esp32s3/hal/hal_chip_probe.c"}


def _blob(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"], text=True,
                          capture_output=True, check=True).stdout


def _steps(name):
    return [s for s in shell.parse_script(REPO_ROOT / "tests" / "board" / f"hal-ll-{name}.yaml")
            if s["kind"] == "klog"]


def _sample_backend_line(kind: str, backend: str) -> str:
    fmt = re.search(r'klog_i\(TAG, "(backend=%s[^"]*)"', _blob(PROBES[kind])).group(1)
    line = fmt.replace("%s", backend)
    return "kern  :info  : [    1.234000] duneos/%s_probe: %s" % (kind, re.sub(r"%[-0-9.]*[a-z]+", "0", line))


@pytest.mark.parametrize("script", sorted(SCRIPTS))
def test_every_klog_step_of_a_probe_script_expects_the_backend_line(script):
    steps = _steps(script)
    assert steps, f"hal-ll-{script}.yaml has no klog step"
    for step in steps:
        assert any("backend=" in rx.pattern for rx in step["expect"]), (script, step)


@pytest.mark.parametrize("script", sorted(SCRIPTS))
@pytest.mark.parametrize("backend", ["ll", "idf"])
def test_a_klog_with_the_backend_line_passes_and_one_without_it_fails(script, backend):
    kind = SCRIPTS[script]
    steps = _steps(script)
    line = _sample_backend_line(kind, backend)
    for step in steps:
        with_line = "boot\n" + line + "\nkern  :info  : [    1.300000] other: x\n"
        without = "boot\nkern  :info  : [    1.300000] other: x\n"
        found = shell.klog_missing(step, with_line)
        assert found is None or "backend=" not in found
        lost = shell.klog_missing(step, without)
        assert lost is not None and "backend=" in lost
        backend_rx = next(rx for rx in step["expect"] if "backend=" in rx.pattern)
        assert backend_rx.search(line), (kind, backend, line)
        old = re.sub(r"^.*(duneos/\w+_probe): ", r"[1.234] [\1] ", line)     # a kernel before dmesg's Linux format
        assert old != line and backend_rx.search(old), (kind, backend, old)
        assert not backend_rx.search(without)
