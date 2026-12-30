"""arch/riscv32/arch.cmake carries the three-signal guard (PORT-P4-01 AC4).

CLAUDE.md: ESP-IDF's requirements phase loads no sdkconfig.cmake, so CONFIG_* is empty there;
IDF_TARGET_ARCH is the only signal in that phase and DUNEOS_ARCH the one of non-IDF plugins.
A guard missing one of the three leaves DUNEOS_KERNEL_REQUIRES unpopulated for some build.
"""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
ARCH_CMAKE = REPO_ROOT / "arch" / "riscv32" / "arch.cmake"


def _guard(text):
    match = re.search(r"if\(NOT CONFIG_IDF_TARGET_ARCH_RISCV(.*?)\)\s*return\(\)", text, re.S)
    assert match, "no guard that returns for another architecture"
    return match.group(0)


def test_the_guard_names_all_three_signals():
    guard = _guard(ARCH_CMAKE.read_text(encoding="utf-8"))
    assert "CONFIG_IDF_TARGET_ARCH_RISCV" in guard
    assert re.search(r'IDF_TARGET_ARCH STREQUAL "riscv"', guard)
    assert re.search(r'DUNEOS_ARCH STREQUAL "riscv32"', guard)


def test_the_guard_comes_before_anything_is_appended():
    text = ARCH_CMAKE.read_text(encoding="utf-8")
    assert text.index("return()") < text.index("list(APPEND")


def test_no_peripheral_hal_is_unconditional_beyond_the_headless_set():
    """The kernel component is WHOLE_ARCHIVE: an unguarded entry links on every board."""
    text = re.sub(r"#[^\n]*", "", ARCH_CMAKE.read_text(encoding="utf-8"))
    unconditional = text[text.index("list(APPEND DUNEOS_KERNEL_SRCS"):text.index("if(CONFIG_")]
    for hal in re.findall(r"hal_(\w+)\.c", unconditional):
        # usj: the console (console_dev.c) calls it on every board, as it does the UART; flash_idf is the LittleFS medium
        # on the chips that keep ESP-IDF's flash driver (the S3 and the ESP32 build hal_flash.c instead)
        assert hal in {"uart", "usj", "gpio", "time", "flash_idf", "random", "heap_map", "sleep"}, hal
