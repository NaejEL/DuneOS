"""The memory and string functions that run with the flash cache off are not in the flash.

A flash read or write runs from internal RAM with the caches off and copies with memcpy; so do
interrupts that may come meanwhile. A function that lies in the flash still answers there while its
code happens to be cached, and stops the board with a cache error the day it is not: no test shows
it, so each build looks at the image. Section names say where a function is, whatever the chip.
"""

import re
import subprocess
from pathlib import Path

# What ESP-IDF 6.1.1 keeps in ROM or in internal RAM: esp_libc/src/esp_libc.lf (the seven of
# LIBC_OPTIMIZED_MISALIGNED_ACCESS) and libc.lf (SPIRAM_CACHE_WORKAROUND, an ESP32 with PSRAM).
NAMES = ("memcpy", "memmove", "memcmp", "memset", "strcpy", "strncpy", "strcmp", "strcat", "strlen")
# Not kept on an ESP32 with PSRAM, by ESP-IDF either.
RISCV_NAMES = ("strncmp",)

_SYMBOL = re.compile(r"^[0-9a-f]{8} .{7} (\S+)\t[0-9a-f]{8} (?:\.\w+ )?(\S+)$", re.M)


def in_flash(symbol_table: str, names) -> list:
    """The `names` that `objdump -t` places in a section of the flash (.flash.*)."""
    return sorted({m[2] for m in _SYMBOL.finditer(symbol_table)
                   if m[2] in names and m[1].startswith(".flash")})


def refusal(plugin, arch: str, cpu: str, build_dir: Path) -> str:
    """After a build: why the kernel must not be flashed, or "". Only Espressif's chips run from a
    cached flash that they turn off to write."""
    elf = Path(build_dir) / "duneos.elf"
    if plugin.SDK_SLUG != "esp_idf" or not elf.is_file():
        return ""
    objdump = re.sub(r"nm(?=(\.exe)?$)", "objdump", str(plugin.find_compiler(arch, cpu)["nm"]))
    table = subprocess.run([objdump, "-t", str(elf)], capture_output=True, text=True, check=True).stdout
    lost = in_flash(table, NAMES + (RISCV_NAMES if arch.startswith("riscv") else ()))
    return (f"{', '.join(lost)} in the flash, and called while its cache is off: the board would stop "
            "with a cache error now and then (platform/esp_idf/esp_libc/linker.lf)") if lost else ""
