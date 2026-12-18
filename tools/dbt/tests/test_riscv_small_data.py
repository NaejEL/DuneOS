"""PORT-P4-01 board run - a RISC-V app has no small-data section.

GCC's RISC-V default puts globals of 8 bytes or less in .sdata/.sbss. The loader
places only .text/.literal/.rodata/.data/.bss (duneos_elf_classify_section), so a
symbol there relocated to address 0: on the Guition, jtag_shell's first
__duneos_api_ptr load faulted at address 0 and the board boot-looped.
"""

import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.toolchain import esp_idf  # noqa: E402

P4 = {"board": {"arch": "riscv32", "cpu": "esp32p4", "name": "fixture"}}
XTENSA = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3", "name": "fixture"}}
FLAG = "-msmall-data-limit=0"

SOURCE = r"""
static int s_small;
int g_small = 3;
const void *__duneos_api_ptr = (const void *)0;
int bump(void) { return ++s_small + g_small + (__duneos_api_ptr != 0); }
"""


def test_riscv_apps_are_compiled_without_small_data():
    assert FLAG in esp_idf.cflags(P4)


def test_xtensa_apps_do_not_get_the_riscv_flag():
    assert FLAG not in esp_idf.cflags(XTENSA)


def test_a_riscv_object_holds_no_small_data_section(tmp_path):
    try:
        tc = esp_idf.find_compiler("riscv32", "esp32p4")
    except SystemExit:
        pytest.skip("riscv32-esp-elf-gcc not found")
    src = tmp_path / "small.c"
    src.write_text(SOURCE)
    obj = tmp_path / "small.o"
    flags = [f for f in esp_idf.cflags(P4) if not f.startswith(("-I", "-isystem"))]
    subprocess.run([str(tc["cc"]), *flags, "-c", str(src), "-o", str(obj)],
                   check=True, capture_output=True)
    out = subprocess.run([str(tc["readelf"]), "-S", "-W", str(obj)],
                         check=True, capture_output=True, text=True).stdout
    for name in (".sdata", ".sbss", ".srodata"):
        assert name not in out, f"{name} in a RISC-V app object:\n{out}"
