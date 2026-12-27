"""HAL-LL-01 AC5 — where ESP-IDF's low-level headers may be included (ADR 085).

Reads the git index, never the working tree (LEG-38). Each rule is a function over
{path: text}, proved on a tree built in tmp_path and then run on the tracked tree.

(a) hal/*_ll.h, soc/*_struct.h and soc/*_reg.h belong to arch/*/hal/; the one exception outside
    it is a list that may only shrink.
(b) A HAL file includes no driver/, esp_adc/ or esp_lcd header unless it is in a second list that
    may only shrink: each stage that converts a file removes its entry.
(c) A file written on an LL header takes the clock gate lock only from ll_gates.c, an interrupt only from
    ll_intr.c and a DMA channel only from ll_gdma.c, which alone know ESP-IDF's names for them.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

SOURCE_SUFFIXES = (".c", ".h", ".cpp", ".cc")
HAL_DIR = re.compile(r"^arch/[^/]+/hal/")
THIN_LAYER = "arch/xtensa_esp32s3/hal/ll_idf.h"
DMA_OWNER = "arch/xtensa_esp32s3/hal/ll_gdma.c"
INTR_OWNER = "arch/xtensa_esp32s3/hal/ll_intr.c"
GATES_OWNER = "arch/xtensa_esp32s3/hal/ll_gates.c"
ANALOG_OWNER = "arch/xtensa_esp32s3/hal/ll_analog.c"
RTC_INTR_OWNER = "arch/xtensa_esp32s3/hal/ll_rtc_intr.c"
DISPLAY = "arch/riscv32/hal/hal_dsi_display.c"

LL_INCLUDE = re.compile(r'#\s*include\s*[<"](hal/\w+_ll\.h|soc/\w+_(?:struct|reg)\.h)[>"]')
LL_HEADER_INCLUDE = re.compile(r'#\s*include\s*[<"]hal/\w+_ll\.h[>"]')
DRIVER_INCLUDE = re.compile(r'#\s*include\s*[<"](driver/[^>"]+|esp_adc/[^>"]+|esp_lcd[^>"]*)[>"]')
# The efuse calibration of the ADC is no driver object: the thin layer alone may take it.
THIN_LAYER_CALIBRATION = re.compile(r'#\s*include\s*[<"]esp_adc/adc_cali(?:_scheme)?\.h[>"]')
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
    "arch/riscv32/hal/hal_dsi_display_idf.c",
    "arch/xtensa_esp32s3/hal/hal_adc_idf.c",
    "arch/xtensa_esp32s3/hal/hal_encoder_idf.c",
    "arch/xtensa_esp32s3/hal/hal_gpio_idf.c",
    "arch/xtensa_esp32s3/hal/hal_i2c_idf.c",
    "arch/xtensa_esp32s3/hal/hal_i2s_idf.c",
    "arch/xtensa_esp32s3/hal/hal_ir_idf.c",
    "arch/xtensa_esp32s3/hal/hal_ledstrip_idf.c",
    "arch/xtensa_esp32s3/hal/hal_spi_idf.c",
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
            if HAL_DIR.match(path) and DRIVER_INCLUDE.search(
                THIN_LAYER_CALIBRATION.sub("", strip_comments(text)) if path == THIN_LAYER
                else strip_comments(text))}


def takes_shared_resource_raw(files: dict[str, str]) -> set[str]:
    return {path for path, text in files.items()
            if path not in (THIN_LAYER, DMA_OWNER)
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


def test_the_thin_layer_may_include_the_adc_calibration_and_no_other_driver_header():
    cali = '#include "esp_adc/adc_cali.h"\n#include "esp_adc/adc_cali_scheme.h"\n'
    assert hal_files_including_drivers({THIN_LAYER: cali}) == set()
    assert hal_files_including_drivers({"arch/x/hal/a.c": cali}) == {"arch/x/hal/a.c"}
    assert hal_files_including_drivers({THIN_LAYER: cali + '#include "esp_adc/adc_oneshot.h"\n'}) == {THIN_LAYER}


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
    assert not found, f"take it through ll_gates.h, ll_intr.h or ll_gdma.h: {sorted(found)}"


# --- one allocator for the general DMA -------------------------------------------------------------

# What esp_driver_dma's gdma.c defines on the ESP32-S3: every public name must be answered or trapped.
GDMA_PUBLIC = {
    "gdma_new_ahb_channel", "gdma_del_channel", "gdma_get_group_channel_id", "gdma_connect",
    "gdma_disconnect", "gdma_get_free_m2m_trig_id_mask", "gdma_config_transfer",
    "gdma_get_channel_alignment_constraints", "gdma_get_buffer_alignment_constraint",
    "gdma_apply_strategy", "gdma_set_priority", "gdma_register_tx_event_callbacks",
    "gdma_register_rx_event_callbacks", "gdma_start", "gdma_stop", "gdma_append", "gdma_reset",
    "gdma_request_link_switch_event",
}


def test_every_gdma_name_of_esp_idf_is_wrapped_on_the_s3_and_ours_are_the_ones_defined():
    cmake = re.sub(r"#[^\n]*", "", git("show", ":arch/xtensa_esp32s3/arch.cmake").decode())
    wrapped = set()
    for args in re.findall(r"list\(APPEND DUNEOS_ARCH_LINK_WRAPS([^)]*)\)", cmake):
        wrapped |= {name for name in args.split() if name.startswith("gdma_")}
    assert wrapped == GDMA_PUBLIC
    answered = set(re.findall(r"^esp_err_t __wrap_(gdma_\w+)\(", read_index()[DMA_OWNER], re.M))
    assert answered and answered < GDMA_PUBLIC


# --- one owner of the interrupt lines --------------------------------------------------------------

# What esp_hw_support's intr_alloc.c defines: one name left out, and its file and its table are back.
INTR_PUBLIC = {
    "esp_intr_alloc", "esp_intr_alloc_bind", "esp_intr_alloc_intrstatus", "esp_intr_alloc_intrstatus_bind",
    "esp_intr_alloc_info", "esp_intr_free", "esp_intr_enable", "esp_intr_disable", "esp_intr_get_cpu",
    "esp_intr_get_intno", "esp_intr_set_in_iram", "esp_intr_mark_shared", "esp_intr_reserve",
    "esp_intr_noniram_disable", "esp_intr_noniram_enable", "esp_intr_enable_source",
    "esp_intr_disable_source", "esp_intr_ptr_in_isr_region", "esp_intr_dump", "ets_isr_mask", "ets_isr_unmask",
}


@pytest.mark.parametrize("arch", ["xtensa_esp32s3", "riscv32"])
def test_every_interrupt_name_of_esp_idf_is_wrapped_and_ours_are_the_ones_defined(arch):
    cmake = re.sub(r"#[^\n]*", "", git("show", f":arch/{arch}/arch.cmake").decode())
    wrapped = set()
    for args in re.findall(r"list\(APPEND DUNEOS_ARCH_LINK_WRAPS([^)]*)\)", cmake):
        wrapped |= {name for name in args.split() if name.startswith(("esp_intr_", "ets_isr_"))}
    assert wrapped == INTR_PUBLIC
    answered = set(re.findall(r"__wrap_(esp_intr_\w+|ets_isr_\w+)\(", read_index()[INTR_OWNER]))
    assert answered and answered < INTR_PUBLIC


# What esp_hw_support's periph_ctrl.c defines, and what its io_mux.c does for the RTC pads' clock.
GATES_PUBLIC = {
    "periph_rcc_enter", "periph_rcc_exit", "periph_rcc_acquire_enter", "periph_rcc_acquire_exit",
    "periph_rcc_release_enter", "periph_rcc_release_exit", "periph_module_enable", "periph_module_disable",
    "periph_module_reset", "wifi_bt_common_module_enable", "wifi_bt_common_module_disable",
    "wifi_module_enable", "wifi_module_disable", "phy_module_enable", "phy_module_disable",
    "phy_module_has_clock_bits", "coex_module_enable", "coex_module_disable",
    "io_mux_enable_lp_io_clock", "io_mux_force_disable_lp_io_clock", "io_mux_is_lp_io_in_use",
}


@pytest.mark.parametrize("arch", ["xtensa_esp32s3", "riscv32"])
def test_every_gate_name_of_esp_idf_is_wrapped_and_ours_are_the_ones_defined(arch):
    cmake = re.sub(r"#[^\n]*", "", git("show", f":arch/{arch}/arch.cmake").decode())
    wrapped = set()
    for args in re.findall(r"list\(APPEND DUNEOS_ARCH_LINK_WRAPS([^)]*)\)", cmake):
        wrapped |= {name for name in args.split() if name.startswith(("periph_", "io_mux_")) or "_module_" in name}
    assert wrapped == GATES_PUBLIC
    answered = set(re.findall(r"__wrap_(\w+)\(", read_index()[GATES_OWNER]))
    assert answered and answered < GATES_PUBLIC


# What each file of ESP-IDF that has an owner here defines (6.1.1): one name left out, and that file is back
# in the image, its tables with it. The GPIO library also holds the glitch filters, the pad bundles and the
# event matrix.
ANALOG_PUBLIC = {
    *(f"regi2c_ctrl_{op}" for op in ("read_reg", "read_reg_mask", "write_reg", "write_reg_mask")),
    "regi2c_enter_critical", "regi2c_exit_critical", "regi2c_saradc_enable", "regi2c_saradc_disable",
    "sar_periph_ctrl_init", "sar_periph_ctrl_power_enable", "sar_periph_ctrl_power_disable",
    *(f"sar_periph_ctrl_{who}_power_{way}" for who in ("pwdet", "adc_oneshot", "adc_continuous")
      for way in ("acquire", "release")),
    "sar_periph_ctrl_adc_reset", "adc_reset_lock_acquire", "adc_reset_lock_release",
    "adc_lock_acquire", "adc_lock_release", "adc_lock_try_acquire", "adc_apb_periph_claim", "adc_apb_periph_free",
    "adc_calc_hw_calibration_code", "adc_set_hw_calibration_code", "adc_load_hw_calibration_chan_compens",
    "adc_get_hw_calibration_chan_compens", "temperature_sensor_power_acquire", "temperature_sensor_power_release",
    "temp_sensor_get_raw_value",
}
RTC_INTR_PUBLIC = {"rtc_isr_register", "rtc_isr_deregister", "rtc_isr_noniram_disable", "rtc_isr_noniram_enable"}
GPIO_PUBLIC = {
    *(f"gpio_{n}" for n in """config config_as_analog deep_sleep_hold_dis deep_sleep_hold_en dump_io_configuration
      force_hold_all force_unhold_all func_sel get_drive_capability get_io_config get_level hold_dis hold_en
      input_enable install_isr_service intr_disable intr_enable iomux_input iomux_output isr_handler_add
      isr_handler_remove isr_register matrix_input matrix_output od_disable od_enable output_disable
      output_enable pulldown_dis pulldown_en pullup_dis pullup_en reset_pin set_direction set_drive_capability
      set_intr_type set_level set_pull_mode sleep_sel_dis sleep_sel_en sleep_set_direction sleep_set_pull_mode
      uninstall_isr_service wakeup_disable wakeup_disable_on_hp_periph_powerdown_sleep wakeup_enable
      wakeup_enable_on_hp_periph_powerdown_sleep del_glitch_filter glitch_filter_disable glitch_filter_enable
      new_pin_glitch_filter new_flex_glitch_filter new_etm_event new_etm_task etm_event_bind_gpio
      etm_task_add_gpio etm_task_rm_gpio""".split()),
    *(f"rtc_gpio_{n}" for n in """deinit force_hold_dis_all force_hold_en_all get_drive_capability get_level
      hold_dis hold_en init iomux_func_sel iomux_input iomux_output isolate is_valid_gpio pulldown_dis pulldown_en
      pullup_dis pullup_en set_direction set_direction_in_sleep set_drive_capability set_level wakeup_disable
      wakeup_enable""".split()),
    *(f"lp_gpio_{n}" for n in "connect_in_signal connect_out_signal matrix_input matrix_output".split()),
    *(f"dedic_gpio_{n}" for n in """bundle_read_in bundle_read_out bundle_write del_bundle get_in_mask get_in_offset
      get_out_mask get_out_offset new_bundle""".split()),
    "rtc_io_number_get",
}
GPIO_OWNERS = ("arch/xtensa_esp32s3/hal/hal_gpio.c", "arch/xtensa_esp32s3/hal/hal_gpio_names.c")


def named_lists() -> dict[str, set[str]]:
    text = re.sub(r"#[^\n]*", "", git("show", ":arch/xtensa_esp32s3/hal/ll_names.cmake").decode())
    return {name: set(body.split()) for name, body in re.findall(r"set\((\w+)([^)]*)\)", text)}


def answered_in(*paths: str) -> set[str]:
    files = read_index()
    return {n for p in paths for n in re.findall(r"^[\w ]*\**\b__wrap_(\w+)\(", strip_comments(files[p]), re.M)}


def test_the_lists_hold_every_name_and_ours_are_the_ones_defined():
    lists = named_lists()
    assert lists["LL_ANALOG_NAMES"] == ANALOG_PUBLIC
    assert lists["LL_RTC_INTR_NAMES"] == RTC_INTR_PUBLIC == answered_in(RTC_INTR_OWNER)
    analog = answered_in(ANALOG_OWNER)
    assert len(analog) > 20 and analog < ANALOG_PUBLIC
    assert lists["LL_LDO_NAMES"] == answered_in("arch/riscv32/hal/ll_ldo.c") | {"esp_ldo_dump"}
    assert lists["LL_GPIO_NAMES"] == answered_in(*GPIO_OWNERS)
    assert not lists["LL_GPIO_NAMES"] & lists["LL_GPIO_TRAPS"]
    assert lists["LL_GPIO_NAMES"] | lists["LL_GPIO_TRAPS"] == GPIO_PUBLIC


@pytest.mark.parametrize("arch", ["xtensa_esp32s3", "riscv32"])
def test_every_chip_wraps_the_lists_and_only_a_comparison_build_leaves_the_traps_out(arch):
    cmake = re.sub(r"#[^\n]*", "", git("show", f":arch/{arch}/arch.cmake").decode())
    chip = cmake[cmake.index("set(_hal_chip_idf OFF)"):cmake.index('if("$ENV{DUNEOS_HAL_CHIP_PROBE}"')]
    assert "DUNEOS_ARCH_LINK_WRAPS ${LL_ANALOG_NAMES} ${LL_RTC_INTR_NAMES})" in chip
    gpio = cmake[cmake.index('if(_hal_gpio_idf)\n'):cmake.index("if(_hal_gpio_probe)")]
    assert "DUNEOS_ARCH_LINK_WRAPS ${LL_GPIO_NAMES})" in gpio[gpio.index("else()"):]
    trap = re.search(r"if\(NOT \(([^)]*)\)\)\n    list\(APPEND DUNEOS_ARCH_LINK_WRAPS \$\{LL_GPIO_TRAPS\}\)", cmake)
    assert trap and all(re.fullmatch(r"_hal_\w+_idf|OR", word) for word in trap.group(1).split())


def test_the_wifi_librarys_weak_names_are_replaced_by_name():
    """The library defines both, weak and empty, in the object that calls them, so a --wrap never sees the call."""
    text = strip_comments(read_index()[ANALOG_OWNER])
    for name in ("adc2_wifi_acquire", "adc2_wifi_release"):
        assert re.search(rf"^esp_err_t {name}\(void\)\n{{", text, re.M)
        assert name not in ANALOG_PUBLIC | set().union(*named_lists().values())


def flash_calls_of_iram_functions(text: str) -> list[str]:
    """Functions of the file marked IRAM_ATTR that call one of the file's that is not."""
    text = strip_comments(text)
    bodies = {m.group(2): (m.group(1), m.group(3)) for m in re.finditer(
        r"^((?:[\w*]+[ \t]+\**)*(?:__attribute__\(\([^\n]*\)\)[ \t]+)?\**)(\w+)\([^;{]*\)\n\{\n(.*?)^\}", text, re.S | re.M)}
    safe = {n for n, (head, _) in bodies.items() if "IRAM_ATTR" in head or "always_inline" in head}
    return sorted(f"{n}() calls {c}()" for n in safe for c in set(re.findall(r"\b(\w+)\(", bodies[n][1]))
                  if c in bodies and c not in safe)


def test_a_flash_call_of_an_iram_function_is_found():
    text = ("static void far(int x)\n{\n    y();\n}\n\nstatic void IRAM_ATTR near(int x)\n{\n    far(x);\n}\n\n"
            "void IRAM_ATTR top(void)\n{\n    near(1);\n}\n")
    assert flash_calls_of_iram_functions(text) == ["near() calls far()"]


@pytest.mark.parametrize("path, marks", [(INTR_OWNER, 6), (GATES_OWNER, 6), (ANALOG_OWNER, 6), (RTC_INTR_OWNER, 5),
                                         (DISPLAY, 2)])
def test_what_runs_while_the_flash_is_written_calls_nothing_in_the_flash(path, marks):
    text = read_index()[path]
    assert text.count("IRAM_ATTR") >= marks
    assert flash_calls_of_iram_functions(text) == []


def test_only_the_owner_and_its_comparison_backend_call_the_esp_idf_allocator():
    found = {path for path, text in read_index().items()
             if path.startswith(("arch/", "kernel/", "platform/")) and not path.endswith("_idf.c")
             and path != INTR_OWNER and re.search(r"\besp_intr_(?:alloc|free)\w*\s*\(", strip_comments(text))}
    assert found == set()


def test_the_display_of_the_p4_leaves_no_way_in_to_esp_idfs_drivers():
    """Each name is the one every user of that driver calls first."""
    cmake = git("show", ":arch/riscv32/arch.cmake").decode()
    ours = cmake[cmake.index("hal_dsi_display_idf.c"):cmake.index("hal_dsi_probe.c")]
    assert re.search(r"DUNEOS_ARCH_LINK_WRAPS esp_lcd_new_dsi_bus ppa_register_client dma2d_acquire_pool"
                     r" dw_gdma_new_channel\)", ours)


def test_the_ahb_dma_of_the_p4_has_no_esp_idf_owner():
    cmake = git("show", ":arch/riscv32/arch.cmake").decode()
    assert re.search(r"list\(APPEND DUNEOS_ARCH_LINK_WRAPS gdma_new_ahb_channel\)", cmake)
    assert "__wrap_gdma_new_ahb_channel" not in "".join(
        text for path, text in read_index().items() if path.startswith("arch/riscv32/"))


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


# --- the pad calls that write a USB controller's bits (the Guition's swapped PHYs) --------------------

PAD_RAW_CALLS = re.compile(
    r"\b(?:gpio_ll_func_sel|gpio_ll_pullup_dis|gpio_matrix_output|gpio_iomux_output|gpio_iomux_input)\s*\(")
PAD_RAW_ALLOWED = {"arch/xtensa_esp32s3/hal/ll_pad.h"}


def files_calling_a_raw_pad_function(files: dict[str, str]) -> set[str]:
    return {path for path, text in files.items()
            if path.startswith(("arch/", "kernel/", "platform/")) and not path.endswith("_idf.c")
            and path not in PAD_RAW_ALLOWED and PAD_RAW_CALLS.search(strip_comments(text))}


def test_a_raw_pad_call_is_found_in_a_tree_built_for_it(tmp_path):
    (tmp_path / "arch").mkdir()
    (tmp_path / "arch" / "a.c").write_text("void f(void){ gpio_ll_func_sel(g, 1, 2); }\n")
    (tmp_path / "arch" / "b.c").write_text("/* gpio_ll_pullup_dis(g, 1) */\nvoid f(void){ ll_pad_pullup_dis(g, 1); }\n")
    (tmp_path / "arch" / "c_idf.c").write_text("void f(void){ gpio_matrix_output(1, 2, 0, 0); }\n")
    assert files_calling_a_raw_pad_function(read_tree(tmp_path)) == {"arch/a.c"}


def test_only_ll_pad_h_calls_the_pad_functions_that_write_a_usb_bit():
    assert files_calling_a_raw_pad_function(read_index()) == set()


def test_the_pad_header_asks_the_connector_predicate_before_every_raw_call():
    text = strip_comments(read_index()["arch/xtensa_esp32s3/hal/ll_pad.h"])
    for fn in ("ll_pad_func_sel", "ll_pad_pullup_dis", "ll_pad_matrix_out_inv"):
        body = re.search(rf"static inline __attribute__\(\(always_inline\)\) \w+ {fn}\(.*?\n}}\n", text, re.S).group(0)
        assert "duneos_hal_usb_pin_shared(gpio)" in body, fn


def test_the_measurement_probe_asks_the_predicate_before_its_driver_call():
    text = strip_comments(read_index()["kernel/duneos_kernel/src/diag/measure.c"])
    assert text.index("duneos_hal_usb_pin_shared(s_gpio_pin)") < text.index("gpio_config(&io)")
