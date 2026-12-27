"""PORT-P4-03 — where the MIPI-DSI display code may reach the SDK.

The kernel driver reaches ESP-IDF only through duneos/hal_*.h; the HAL and the
driver never abort and return no ESP-IDF error code (ADR 001); the pure units
(lib/fb_xform, lib/st7701) include no SDK header; /dev/fb0's ABI is the one it was.
"""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DISPLAY_DIR = REPO_ROOT / "kernel" / "duneos_kernel" / "src" / "drivers" / "display"
HAL_C = REPO_ROOT / "arch" / "riscv32" / "hal" / "hal_dsi_display.c"
PPA_C = REPO_ROOT / "arch" / "riscv32" / "hal" / "ll_ppa.c"
HAL_H = REPO_ROOT / "kernel" / "duneos_kernel" / "include" / "duneos" / "hal_dsi_display.h"
DRIVER = DISPLAY_DIR / "drv_fb_dsi.c"
UNITS = [REPO_ROOT / "lib" / "fb_xform" / "fb_xform.c",
         REPO_ROOT / "lib" / "fb_xform" / "include" / "duneos" / "fb_xform.h",
         REPO_ROOT / "lib" / "st7701" / "st7701_init.c",
         REPO_ROOT / "lib" / "st7701" / "include" / "duneos" / "st7701.h"]

FORBIDDEN_INCLUDE = re.compile(
    r'#\s*include\s*[<"](driver/|esp_lcd|esp_ldo|esp_cache|hal/|soc/|freertos/|esp_err|esp_)')
FORBIDDEN_CALL = re.compile(r"\b(ESP_ERROR_CHECK|abort)\s*\(")
INCLUDE = re.compile(r'#\s*include\s*[<"]([^>"]+)[>"]')

SDK_FREE = {"stdbool.h", "stddef.h", "stdint.h", "errno.h", "duneos/fb_xform.h",
            "duneos/st7701.h"}


def test_the_dsi_driver_includes_no_esp_idf_header():
    text = DRIVER.read_text(encoding="utf-8")
    assert FORBIDDEN_INCLUDE.findall(text) == []
    assert "duneos/hal_dsi_display.h" in text


def test_the_display_driver_directory_has_no_new_esp_idf_include():
    allowed_legacy = {"drv_fb_st7789.c", "st7789_hw.c", "st7789_hw.h", "drv_fb_st7789.h"}
    for path in DISPLAY_DIR.iterdir():
        if path.name in allowed_legacy or path.suffix not in (".c", ".h"):
            continue
        assert FORBIDDEN_INCLUDE.findall(path.read_text(encoding="utf-8")) == [], path.name


def test_neither_the_driver_nor_the_hal_aborts_or_checks_with_the_idf_macro():
    for path in (DRIVER, HAL_C, PPA_C, HAL_H, *UNITS):
        assert FORBIDDEN_CALL.findall(path.read_text(encoding="utf-8")) == [], path.name


def test_the_hal_header_names_no_esp_idf_type():
    text = HAL_H.read_text(encoding="utf-8")
    assert not re.search(r"\besp_\w+|\bppa_\w+|\blcd_\w+", text)
    assert FORBIDDEN_INCLUDE.findall(text) == []


def test_no_function_of_the_hal_returns_an_esp_error():
    """The values themselves: test_whatever_fails_nothing_is_kept and test_a_rotation in
    tests/host/test_hal_ll_dsi.c refuse each thing the display asks for, one at a time."""
    for path in (HAL_C, PPA_C):
        text = path.read_text(encoding="utf-8")
        assert not re.search(r"return\s+ESP_(OK|FAIL|ERR_\w+)", text), path.name
        assert not re.search(r"\besp_err_t\s+\w+\s*\(", text), path.name


def test_the_pure_units_include_no_sdk_header():
    for path in UNITS:
        for inc in INCLUDE.findall(path.read_text(encoding="utf-8")):
            assert inc in SDK_FREE, f"{path.name} includes {inc}"


def test_a_failed_bring_up_leaves_fb0_unregistered_and_logs_the_step():
    text = DRIVER.read_text(encoding="utf-8")
    init = text[text.index("static int fb_init(void)"):text.index("static void present_software")]
    assert init.count("klog_e(") >= 6
    assert "return -1;" in init
    assert re.search(r"fail_dsi:\s*duneos_hal_dsi_close\(\);", init)


def test_the_fb_ioctl_abi_is_the_one_apps_were_built_against():
    text = (REPO_ROOT / "kernel" / "duneos_kernel" / "include" / "duneos" / "fb_ioctl.h"
            ).read_text(encoding="utf-8")
    for name, value in (("FB_GET_INFO", "0x01"), ("FB_SET_POS", "0x02"),
                        ("FB_FLUSH", "0x03"), ("FB_FLUSH_RECT", "0x04")):
        assert re.search(rf"#define\s+{name}\s+{value}\b", text)
    assert re.search(r"typedef struct \{\s*uint16_t width;\s*uint16_t height;\s*"
                     r"uint8_t\s+bpp;[^\n]*\n\s*uint16_t stride;[^\n]*\n\} fb_info_t;", text)
    assert "the panel is on SPI" not in text


def test_rotation_zero_flips_between_the_controllers_two_buffers_without_tearing():
    """The driver's half. The HAL's, a swap at a frame's end and no copy, runs in
    test_a_swap_is_at_a_frames_edge of tests/host/test_hal_ll_dsi.c."""
    text = DRIVER.read_text(encoding="utf-8")
    init = text[text.index("static int fb_init(void)"):text.index("static void present_software")]
    assert "s_direct = DUNEOS_DISPLAY_ROTATION == 0;" in init
    assert ".num_fbs = s_direct ? 2 : 1," in init
    alloc = init.index("osal_mem_aligned_alloc")
    assert init.rindex("if (!s_direct)", 0, alloc) > init.index("s_direct =")
    settle = text[text.index("static void flip_settle"):text.index("static void present_flip")]
    assert settle.index("duneos_hal_dsi_flip_wait(") < settle.index("memcpy(")
    assert "duneos_hal_dsi_scanout_commit_fb(" in settle
    flip = text[text.index("static void present_flip"):text.index("static void present(uint16_t")]
    assert flip.index("flip_settle(") < flip.index("duneos_hal_dsi_flip_begin(")
    assert "duneos_hal_dsi_flip_wait(" not in flip
    write = text[text.index("static ssize_t fb_write"):text.index("static int fb_ioctl")]
    assert write.index("flip_settle(") < write.index("memcpy(")
    present = text[text.index("static void present(uint16_t"):text.index("static int fb_open")]
    assert present.index("if (s_direct)") < present.index("duneos_hal_dsi_rotate")
