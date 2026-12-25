"""HAL-LL-01 AC5 — where ESP-IDF's low-level headers may be included (ADR 085).

Reads the git index, never the working tree (LEG-38). Each rule is a function over
{path: text}, proved on a tree built in tmp_path and then run on the tracked tree.

(a) hal/*_ll.h, soc/*_struct.h and soc/*_reg.h belong to arch/*/hal/; the one exception outside
    it is a list that may only shrink.
(b) A HAL file includes no driver/, esp_adc/ or esp_lcd header unless it is in a second list that
    may only shrink: each stage that converts a file removes its entry.
(c) A file written on an LL header takes the clock gate lock, an interrupt or a DMA channel only
    through ll_idf.h.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

SOURCE_SUFFIXES = (".c", ".h", ".cpp", ".cc")
HAL_DIR = re.compile(r"^arch/[^/]+/hal/")
THIN_LAYER = "arch/xtensa_esp32s3/hal/ll_idf.h"

LL_INCLUDE = re.compile(r'#\s*include\s*[<"](hal/\w+_ll\.h|soc/\w+_(?:struct|reg)\.h)[>"]')
LL_HEADER_INCLUDE = re.compile(r'#\s*include\s*[<"]hal/\w+_ll\.h[>"]')
DRIVER_INCLUDE = re.compile(r'#\s*include\s*[<"](driver/[^>"]+|esp_adc/[^>"]+|esp_lcd[^>"]*)[>"]')
SHARED_TAKE = re.compile(
    r"\b(PERIPH_RCC_ATOMIC|PERIPH_RCC_ACQUIRE_ATOMIC|PERIPH_RCC_RELEASE_ATOMIC|periph_rcc_\w+"
    r"|periph_module_(?:enable|disable|reset)|esp_intr_alloc\w*|gdma_new_\w+)\b"
    r'|#\s*include\s*[<"](?:esp_private/(?:periph_ctrl|gdma)\.h|esp_intr_alloc\.h)[>"]')

# Both lists may only shrink. A stale entry fails too, so a conversion removes its line, and the
# ceiling is the size on 2026-12-24: raising it is a review decision, not a side effect.
OUTSIDE_HAL_ALLOWED = {
    "kernel/duneos_kernel/src/drivers/usb/drv_usb.c",
}
OUTSIDE_HAL_CEILING = 1

DRIVER_INCLUDE_ALLOWED = {
    "arch/riscv32/hal/hal_dsi_display.c",
    "arch/xtensa_esp32s3/hal/hal_adc.c",
    "arch/xtensa_esp32s3/hal/hal_encoder.c",
    "arch/xtensa_esp32s3/hal/hal_gpio_idf.c",
    "arch/xtensa_esp32s3/hal/hal_i2c_idf.c",
    "arch/xtensa_esp32s3/hal/hal_i2s.c",
    "arch/xtensa_esp32s3/hal/hal_ir.c",
    "arch/xtensa_esp32s3/hal/hal_ledstrip.c",
    "arch/xtensa_esp32s3/hal/hal_spi.c",
    "arch/xtensa_esp32s3/hal/hal_uart_idf.c",
    "arch/xtensa_esp32s3/hal/hal_wifi_hosted.c",
}
DRIVER_INCLUDE_CEILING = 11


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def git(*args: str) -> bytes:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout


def read_index() -> dict[str, str]:
    out = {}
    for line in git("ls-files", "-s").decode().splitlines():
        meta, _, path = line.partition("\t")
        mode, sha, _stage = meta.split()
        if mode == "160000" or not path.endswith(SOURCE_SUFFIXES):
            continue
        out[path] = git("cat-file", "blob", sha).decode(errors="replace")
    return out


def read_tree(root: Path) -> dict[str, str]:
    return {str(p.relative_to(root)): p.read_text()
            for p in sorted(root.rglob("*")) if p.is_file() and p.suffix in SOURCE_SUFFIXES}


def includes_ll_outside_hal(files: dict[str, str]) -> set[str]:
    return {path for path, text in files.items()
            if not HAL_DIR.match(path) and LL_INCLUDE.search(strip_comments(text))}


def hal_files_including_drivers(files: dict[str, str]) -> set[str]:
    return {path for path, text in files.items()
            if HAL_DIR.match(path) and DRIVER_INCLUDE.search(strip_comments(text))}


def takes_shared_resource_raw(files: dict[str, str]) -> set[str]:
    return {path for path, text in files.items()
            if path != THIN_LAYER
            and LL_HEADER_INCLUDE.search(strip_comments(text))
            and SHARED_TAKE.search(strip_comments(text))}


# --- the rules fail on a tree built for them -----------------------------------------------------


def test_rule_a_names_a_file_outside_the_hal_directory_that_includes_an_ll_header(tmp_path):
    (tmp_path / "kernel").mkdir()
    (tmp_path / "kernel" / "k.c").write_text('#include "hal/ledc_ll.h"\n')
    (tmp_path / "kernel" / "r.c").write_text("#include <soc/gpio_reg.h>\n")
    (tmp_path / "kernel" / "s.c").write_text('#include "soc/ledc_struct.h"\n')
    (tmp_path / "kernel" / "ok.c").write_text('#include "hal/gpio_types.h"\n// #include "hal/x_ll.h"\n')
    (tmp_path / "arch" / "x" / "hal").mkdir(parents=True)
    (tmp_path / "arch" / "x" / "hal" / "h.c").write_text('#include "hal/ledc_ll.h"\n')
    assert includes_ll_outside_hal(read_tree(tmp_path)) == \
        {"kernel/k.c", "kernel/r.c", "kernel/s.c"}


def test_rule_b_names_a_hal_file_that_includes_a_driver_header(tmp_path):
    hal = tmp_path / "arch" / "x" / "hal"
    hal.mkdir(parents=True)
    (hal / "a.c").write_text('#include "driver/ledc.h"\n')
    (hal / "b.c").write_text('#include "esp_adc/adc_oneshot.h"\n')
    (hal / "c.c").write_text('#include "esp_lcd_panel_ops.h"\n')
    (hal / "d.c").write_text('#include "hal/ledc_ll.h"\n/* #include "driver/gpio.h" */\n')
    (tmp_path / "kernel").mkdir()
    (tmp_path / "kernel" / "vfs.c").write_text('#include "driver/spi_master.h"\n')
    assert hal_files_including_drivers(read_tree(tmp_path)) == \
        {"arch/x/hal/a.c", "arch/x/hal/b.c", "arch/x/hal/c.c"}


def test_rule_c_names_an_ll_file_that_takes_a_shared_resource_without_the_thin_layer(tmp_path):
    hal = tmp_path / "arch" / "xtensa_esp32s3" / "hal"
    hal.mkdir(parents=True)
    (hal / "gate.c").write_text('#include "hal/ledc_ll.h"\nvoid f(void){ PERIPH_RCC_ATOMIC() {} }\n')
    (hal / "intr.c").write_text('#include "hal/rmt_ll.h"\nint g(void){ return esp_intr_alloc(0,0,0,0,0); }\n')
    (hal / "dma.c").write_text('#include "hal/i2s_ll.h"\nint h(void){ return gdma_new_ahb_channel(0,0); }\n')
    (hal / "inc.c").write_text('#include "hal/i2s_ll.h"\n#include "esp_private/periph_ctrl.h"\n')
    (hal / "thin.c").write_text('#include "hal/ledc_ll.h"\n#include "ll_idf.h"\nvoid t(void){ LL_PERIPH_ATOMIC() {} }\n')
    (hal / "ll_idf.h").write_text('#include "esp_private/periph_ctrl.h"\n#define LL_PERIPH_ATOMIC() PERIPH_RCC_ATOMIC()\n')
    (hal / "driver_only.c").write_text('#include "driver/gpio.h"\nvoid d(void){ esp_intr_alloc(0,0,0,0,0); }\n')
    assert takes_shared_resource_raw(read_tree(tmp_path)) == {
        "arch/xtensa_esp32s3/hal/gate.c", "arch/xtensa_esp32s3/hal/intr.c",
        "arch/xtensa_esp32s3/hal/dma.c", "arch/xtensa_esp32s3/hal/inc.c"}


# --- the tracked tree ----------------------------------------------------------------------------


def test_a_file_outside_the_hal_directory_includes_no_ll_header_but_the_listed_one():
    found = includes_ll_outside_hal(read_index())
    assert found == OUTSIDE_HAL_ALLOWED, (
        "hal/*_ll.h, soc/*_struct.h and soc/*_reg.h are for arch/*/hal/ files; "
        f"outside it found {sorted(found - OUTSIDE_HAL_ALLOWED)}, and the list names "
        f"{sorted(OUTSIDE_HAL_ALLOWED - found)} which no longer does (remove the entry)")
    assert len(OUTSIDE_HAL_ALLOWED) <= OUTSIDE_HAL_CEILING


def test_a_hal_file_includes_no_driver_header_but_the_listed_ones():
    found = hal_files_including_drivers(read_index())
    assert found == DRIVER_INCLUDE_ALLOWED, (
        "a HAL file includes driver/, esp_adc/ or esp_lcd headers only while it is in "
        f"DRIVER_INCLUDE_ALLOWED; new: {sorted(found - DRIVER_INCLUDE_ALLOWED)}; converted, "
        f"remove from the list: {sorted(DRIVER_INCLUDE_ALLOWED - found)}")
    assert len(DRIVER_INCLUDE_ALLOWED) <= DRIVER_INCLUDE_CEILING


def test_no_ll_file_takes_the_clock_lock_an_interrupt_or_dma_without_the_thin_layer():
    found = takes_shared_resource_raw(read_index())
    assert not found, f"take it through arch/xtensa_esp32s3/hal/ll_idf.h: {sorted(found)}"


# --- the GPIO driver (ADR 085, LL-7) -------------------------------------------------------------

GPIO_DRIVER_INCLUDE = re.compile(r'#\s*include\s*[<"]driver/gpio\.h[>"]')
# The measurement build's GPIO latency probe sets its own pad with the driver and reaches the interrupt
# through the three wrapped entry points of hal_gpio.c; the file is compiled only under
# CONFIG_DUNEOS_DIAG_MEASURE (test_the_measurement_probe_is_never_in_a_shipped_image).
GPIO_DRIVER_ALLOWED = {
    "arch/xtensa_esp32s3/hal/hal_gpio_idf.c",
    "kernel/duneos_kernel/src/diag/measure.c",
}


def files_including_the_gpio_driver(files: dict[str, str]) -> set[str]:
    return {path for path, text in files.items() if GPIO_DRIVER_INCLUDE.search(strip_comments(text))}


def test_the_gpio_driver_include_is_found_in_a_tree_built_for_it(tmp_path):
    (tmp_path / "a").mkdir()
    (tmp_path / "a" / "x.c").write_text('#include "driver/gpio.h"\n')
    (tmp_path / "a" / "y.c").write_text('/* #include "driver/gpio.h" */\n#include "hal/gpio_ll.h"\n')
    assert files_including_the_gpio_driver(read_tree(tmp_path)) == {"a/x.c"}


def test_no_file_includes_the_gpio_driver_but_the_comparison_backend():
    found = files_including_the_gpio_driver(read_index())
    assert found == GPIO_DRIVER_ALLOWED, f"driver/gpio.h found in {sorted(found)}"


def test_the_measurement_probe_is_never_in_a_shipped_image():
    text = git("show", ":kernel/duneos_kernel/sources.cmake").decode()
    block = re.search(r"if\(CONFIG_DUNEOS_DIAG_MEASURE\)(.*?)\nendif\(\)", text, re.S)
    assert block and '"src/diag/measure.c"' in block.group(1)
    assert text.count("src/diag/measure.c") == 1
