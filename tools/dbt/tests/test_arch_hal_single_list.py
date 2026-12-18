"""DUP-03 — one list of Xtensa HAL sources.

arch/xtensa_esp32/arch.cmake used to re-list the S3 HAL under a block no build
ever compiled (nothing sets DUNEOS_ARCH), and the copy drifted from the real
list without anything noticing. The standard HAL now lives only in
arch/xtensa_esp32s3/arch.cmake; every other arch.cmake appends files from its
own directory.

arch.cmake files are read from the git index (LEG-38).
"""

import posixpath
import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

S3_ONLY_REQUIRES = ("esp_driver_uart", "esp_driver_gpio", "esp_driver_i2c",
                    "esp_driver_spi", "esp_driver_sdspi", "esp_driver_pcnt",
                    "esp_adc", "esp_timer", "esp_hw_support")

# The block this spec removed, as it stood before the change.
PRE_CHANGE_XTENSA_ESP32 = """
if(NOT CONFIG_IDF_TARGET_ESP32
   AND NOT DUNEOS_ARCH STREQUAL "xtensa_esp32")
    return()
endif()

if(DUNEOS_ARCH STREQUAL "xtensa_esp32")
    set(_S3_HAL "${CMAKE_CURRENT_LIST_DIR}/../xtensa_esp32s3/hal")
    list(APPEND DUNEOS_KERNEL_SRCS
        "${_S3_HAL}/hal_uart.c"
        "${_S3_HAL}/hal_gpio.c"
        "${_S3_HAL}/hal_time.c"
    )
    if(CONFIG_DUNEOS_DRV_I2C)
        list(APPEND DUNEOS_KERNEL_SRCS "${_S3_HAL}/hal_i2c.c")
    endif()
endif()

if(CONFIG_DUNEOS_DRV_ETH)
    list(APPEND DUNEOS_KERNEL_SRCS
        "${CMAKE_CURRENT_LIST_DIR}/hal/hal_eth.c"
        "${CMAKE_CURRENT_LIST_DIR}/hal/hal_phy.c"
    )
endif()
"""


# ADR 072: the RISC-V module compiles the ESP-IDF-portable files of the S3 HAL directory instead
# of copying them. That directory is the only one it may borrow from, and no other module may.
SHARED_HAL_BORROWERS = {"arch/riscv32/arch.cmake": "arch/xtensa_esp32s3/hal/"}


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def _arch_files():
    paths = [p for p in _git("ls-files", "arch").split()
             if p.endswith("/arch.cmake")]
    return {p: _git("show", f":{p}") for p in paths}


def _strip_comments(text):
    return re.sub(r"#[^\n]*", "", text)


def appended_sources(path, text):
    """Repo-relative, normalised paths appended to DUNEOS_KERNEL_SRCS."""
    arch_dir = posixpath.dirname(path)
    text = _strip_comments(text)
    variables = {"CMAKE_CURRENT_LIST_DIR": arch_dir}
    for name, value in re.findall(r'set\s*\(\s*(\w+)\s+"([^"]*)"\s*\)', text):
        variables[name] = value

    def expand(token):
        for _ in range(4):
            token = re.sub(r"\$\{(\w+)\}",
                           lambda m: variables.get(m.group(1), m.group(0)), token)
        return posixpath.normpath(token)

    out = []
    for body in re.findall(
            r"list\s*\(\s*APPEND\s+DUNEOS_KERNEL_SRCS(.*?)\)", text, re.DOTALL):
        for quoted, bare in re.findall(r'"([^"]+)"|(\S+)', body):
            out.append(expand(quoted or bare))
    return out


def outside_own_directory(path, text):
    own = posixpath.dirname(path) + "/"
    shared = SHARED_HAL_BORROWERS.get(path, own)
    return [s for s in appended_sources(path, text)
            if not (s.startswith(own) or s.startswith(shared))]


def test_no_arch_cmake_appends_a_source_outside_its_own_directory():
    files = _arch_files()
    assert files, "no arch/*/arch.cmake tracked"
    bad = {p: outside_own_directory(p, t) for p, t in files.items()}
    assert {p: v for p, v in bad.items() if v} == {}


def test_every_hal_source_is_appended_by_exactly_one_arch_cmake():
    owners = {}
    for path, text in _arch_files().items():
        for src in set(appended_sources(path, text)):
            if path in SHARED_HAL_BORROWERS and src.startswith(SHARED_HAL_BORROWERS[path]):
                continue
            owners.setdefault(src, []).append(path)
    assert owners, "the scan found no source at all"
    assert {s: o for s, o in owners.items() if len(o) != 1} == {}


def test_the_checker_reports_the_pre_change_xtensa_esp32_file():
    path = "arch/xtensa_esp32/arch.cmake"
    bad = outside_own_directory(path, PRE_CHANGE_XTENSA_ESP32)
    assert "arch/xtensa_esp32s3/hal/hal_uart.c" in bad
    assert "arch/xtensa_esp32s3/hal/hal_i2c.c" in bad
    assert "arch/xtensa_esp32/hal/hal_eth.c" not in bad


def test_xtensa_esp32_declares_none_of_the_s3_hal_requires():
    text = _strip_comments(_arch_files()["arch/xtensa_esp32/arch.cmake"])
    requires = " ".join(re.findall(
        r"list\s*\(\s*APPEND\s+DUNEOS_KERNEL_REQUIRES(.*?)\)", text, re.DOTALL))
    assert [r for r in S3_ONLY_REQUIRES if re.search(rf"\b{r}\b", requires)] == []


def test_the_s3_arch_cmake_also_serves_a_dbt_plain_esp32_build():
    text = _strip_comments(_arch_files()["arch/xtensa_esp32s3/arch.cmake"])
    assert 'DUNEOS_ARCH STREQUAL "xtensa_esp32"' in text
    assert not re.search(r'if\s*\(\s*DUNEOS_ARCH STREQUAL "xtensa_esp32"\s*\)', text)


def test_only_the_riscv_module_borrows_the_s3_hal_directory():
    borrowers = {p for p, t in _arch_files().items()
                 if any(s.startswith("arch/xtensa_esp32s3/hal/")
                        for s in appended_sources(p, t))
                 and not p.startswith("arch/xtensa_esp32s3/")}
    assert borrowers == set(SHARED_HAL_BORROWERS)
