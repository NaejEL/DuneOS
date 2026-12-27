"""HAL-LL-01 LL-7 (AC16) — the host GPIO test catches a changed register sequence.

tests/host/test_hal_ll_gpio.c compiles the shipped arch/xtensa_esp32s3/hal/hal_gpio.c against a
recording fake of the GPIO block on the ESP32, ESP32-S3 and ESP32-P4 layouts. This test builds
the same program from a copy of that file with one write reordered, dropped or unlocked, and
requires the program to fail on at least one layout. A mutation that still passes is a sequence
the test does not pin. It compiles with gcc directly (no dbt, LEG-38) from tracked files only.
"""

import shutil
import subprocess
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[3]
HAL = REPO / "arch/xtensa_esp32s3/hal"
HOST = REPO / "tests/host"
KINC = REPO / "kernel/duneos_kernel/include"
CHIPS = ["FAKE_ESP32", "FAKE_ESP32S3", "FAKE_ESP32P4"]
CFLAGS = ["-std=c17", "-O1", "-Wall", "-Wextra", "-Werror", "-D_POSIX_C_SOURCE=200809L",
          "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=3"]

MUTATIONS = {
    "release rtc deinit before the output is disabled": (
        "    output_disable(g);\n    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    if (rtc_pad(g)) rtc_deinit(g);\n    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n    (void)esp_gpio_revoke",
        "    if (rtc_pad(g)) rtc_deinit(g);\n    output_disable(g);\n    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n    (void)esp_gpio_revoke"),
    "output enabled before the matrix source is set": (
        "    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    gpio_ll_output_enable(GPIO_HW, g);",
        "    gpio_ll_output_enable(GPIO_HW, g);\n    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);"),
    "matrix source not set": (
        "    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    gpio_ll_output_enable(GPIO_HW, g);",
        "    gpio_ll_output_enable(GPIO_HW, g);"),
    "set_dir applies a pull-up": (
        "GPIO_MODE_INPUT, false, false, GPIO_INTR_DISABLE)",
        "GPIO_MODE_INPUT, true, false, GPIO_INTR_DISABLE)"),
    "the ISR reads the published pointer, not its argument": (
        "    svc_t *sv = arg;\n", "    (void)arg;\n    svc_t *sv = svc();\n    if (!sv) return;\n"),
    "the table is not handed to the interrupt": (
        "gpio_isr, sv, NULL)", "gpio_isr, NULL, NULL)"),
    "the service is built without claiming it": (
        "    if (!p) s_svc = SVC_BUSY;\n", "\n"),
    "the wait on a half-built service is far too long": (
        "#define SVC_WAIT_MS 1000", "#define SVC_WAIT_MS 100000"),
    "revoke leaves the pad reserved": (
        "    (void)esp_gpio_revoke(PIN_BIT(gpio_num));\n    return 0;", "    return 0;"),
    "the core is recorded once the line is live": ([
        ("#if defined(CONFIG_IDF_TARGET_ESP32)\n        sv->core = (uint32_t)osal_core_id();\n#endif\n", ""),
        ("        err = ll_intr_alloc(GPIO_LL_INTR_SOURCE0, 0, gpio_isr, sv, NULL);\n",
         "        err = ll_intr_alloc(GPIO_LL_INTR_SOURCE0, 0, gpio_isr, sv, NULL);\n#if defined(CONFIG_IDF_TARGET_ESP32)\n        sv->core = (uint32_t)osal_core_id();\n#endif\n")]),
    "the table is not freed after a failed allocation": (
        "        osal_mem_free(sv);\n", "\n"),
    "an expired wait clears the claim": (
        "                return -ETIMEDOUT;\n", "                s_svc = NULL;\n                return -ETIMEDOUT;\n"),
    "release forgets to give the pad back": (
        "    (void)esp_gpio_revoke(PIN_BIT(g));\n", "\n"),
    "release leaves the output signal on the matrix": (
        "    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    if (rtc_pad(g)) rtc_deinit(g);",
        "    if (rtc_pad(g)) rtc_deinit(g);"),
    "release rewires the matrix through the ROM, which enables the output": (
        "    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    if (rtc_pad(g)) rtc_deinit(g);",
        "    { extern void esp_rom_gpio_connect_out_signal(uint32_t, uint32_t, bool, bool);\n      esp_rom_gpio_connect_out_signal((uint32_t)g, SIG_GPIO_OUT_IDX, false, false); }\n    if (rtc_pad(g)) rtc_deinit(g);"),
    "release keeps the input enabled while resetting": (
        "    pulldown_dis(g);\n    gpio_ll_input_disable(GPIO_HW, g);\n    output_disable(g);",
        "    pulldown_dis(g);\n    output_disable(g);"),
    "rtc pad keeps its RTC mux": (
        "    rtcio_ll_function_select(num, RTCIO_LL_FUNC_DIGITAL);\n", "\n"),
    "output pad not reserved": (
        "        if (esp_gpio_reserve(bit) & bit) conflict = true;\n", "\n"),
    "open drain left as it was": (
        "    gpio_ll_od_disable(GPIO_HW, g);\n\n    if (output)", "    if (output)"),
    "function select not written last": (
        "    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n    return 0;\n}\n\n/* --- the interrupt service",
        "    PIN_UNLOCK();\n    return 0;\n}\n\n/* --- the interrupt service"),
    "wake mask without the interrupt-safe lock": (
        "    osal_critical_enter_isr(&s_lock);\n    pin_intr_disable(gpio_num);\n    osal_critical_exit_isr(&s_lock);",
        "    pin_intr_disable(gpio_num);"),
    "wake armed before the pad interrupt is masked": (
        "    PIN_LOCK();\n    pin_intr_disable(gpio_num);\n    PIN_UNLOCK();\n    if (hal_gpio_wakeup_enable",
        "    if (hal_gpio_wakeup_enable"),
    "the sleep wake source is armed first": (
        "    if (hal_gpio_wakeup_enable(gpio_num, active_level) != 0)\n        return -1;\n    handler_set(gpio_num, isr, arg);\n    if (esp_sleep_enable_gpio_wakeup() != ESP_OK) { errno = EIO; return -1; }",
        "    if (esp_sleep_enable_gpio_wakeup() != ESP_OK) { errno = EIO; return -1; }\n    if (hal_gpio_wakeup_enable(gpio_num, active_level) != 0)\n        return -1;\n    handler_set(gpio_num, isr, arg);"),
    "pulls written before the direction": (
        "    if (output) output_enable(g);\n    else        output_disable(g);\n\n    pulls_config(g, pull_up, pull_down);\n",
        "    pulls_config(g, pull_up, pull_down);\n    if (output) output_enable(g);\n    else        output_disable(g);\n"),
    "level interrupt cleared before its handler": (
        "const bool edge = pad_is_edge(g);", "const bool edge = true;"),
    "edge interrupt cleared after its handler": (
        "const bool edge = pad_is_edge(g);", "const bool edge = false;"),
    "a status bit with no handler left set": (
        "        if (!edge)\n            status_clear(g);\n", "        (void)edge;\n"),
    "a caller that finds the service half-built does not wait": (
        "        while (s_svc == SVC_BUSY) {\n            if (osal_uptime_ms() - t0 > SVC_WAIT_MS) {\n                klog_e(TAG, \"GPIO interrupt: the service was not ready after %d ms\", SVC_WAIT_MS);\n                return -ETIMEDOUT;\n            }\n            osal_delay_ms(SVC_POLL_MS);\n        }\n", "        (void)t0;\n"),
    "the table is published although its interrupt failed": (
        "s_svc = err == ESP_OK ? sv : NULL;", "s_svc = sv;"),
    "interrupt source not the GPIO one": (
        "ll_intr_alloc(GPIO_LL_INTR_SOURCE0,", "ll_intr_alloc(GPIO_LL_INTR_SOURCE0 + 1,"),
    "handler installed without the pad lock": (
        "    svc_t *sv = svc();\n    PIN_LOCK();\n    pin_intr_disable(g);\n    sv->tab[g].fn = fn;",
        "    svc_t *sv = svc();\n    pin_intr_disable(g);\n    sv->tab[g].fn = fn;"),
    "handler installed with the interrupt left on": (
        "    PIN_LOCK();\n    pin_intr_disable(g);\n    sv->tab[g].fn = fn;", "    PIN_LOCK();\n    sv->tab[g].fn = fn;"),
    "ESP-IDF's handler add does not start the service": (
        "    if (service_ensure() != 0) return ESP_ERR_INVALID_STATE;\n", "\n"),
    "ESP-IDF's handler add leaves the pad's interrupt off": (
        "    handler_set(gpio_num, fn, arg);\n    return ESP_OK;", "    (void)arg;\n    return ESP_OK;"),
    "pull written without the pad lock": (
        "    PIN_LOCK();\n    pulls_mode(gpio_num, pull);\n    PIN_UNLOCK();", "    pulls_mode(gpio_num, pull);"),
    "pull down cleared after pull up on set_pull": (
        "case DUNEOS_GPIO_PULL_UP:     pulldown_dis(g); pullup_en(g);  break;",
        "case DUNEOS_GPIO_PULL_UP:     pullup_en(g); pulldown_dis(g);  break;"),
    "wake_disarm leaves the pad's wake bit": (
        "    gpio_ll_wakeup_disable(GPIO_HW, g);\n", "\n"),
    "wake_disarm leaves the RTC wake bit": (
        "        rtcio_ll_wakeup_disable(rtc_io_num_map[g]);\n", "\n"),
    "wake_disarm leaves the LP IO clock on": (
        "        ll_lp_io_clock(g, false);\n", "\n"),
    "rtc deinit does not force the LP IO clock off": (
        "        ll_lp_io_clock_force_off(g);\n", "\n"),
    "the conflict warning is gone": (
        "    if (conflict)\n", "    if (0 && conflict)\n"),
    "a pad of the high register is not cleared": (
        "    else\n        gpio_ll_clear_intr_status_high(GPIO_HW, 1u << (g - 32));", "\n"),
    "a pad of the high register is cleared in the low one": (
        "gpio_ll_clear_intr_status_high(GPIO_HW, 1u << (g - 32));", "gpio_ll_clear_intr_status(GPIO_HW, 1u << (g - 32));"),
    "the high status register is not served": (
        "    isr_loop(sv, status, 32);", "\n"),
    "the high status is read from the low register": (
        "gpio_ll_get_intr_status_high(GPIO_HW, core, &status);", "gpio_ll_get_intr_status(GPIO_HW, core, &status);"),
    "ESP32 RTC pull written without the RTC lock": (
        "        LL_RTC_ENTER();\n        rtcio_ll_pullup_disable(rtc_io_num_map[g]);\n        LL_RTC_EXIT();",
        "        rtcio_ll_pullup_disable(rtc_io_num_map[g]);"),
    "rtc deinit without the RTC lock": (
        "    LL_RTC_ENTER();\n    rtcio_ll_function_select", "    rtcio_ll_function_select"),
    "pad hysteresis left on (P4)": (
        "    gpio_ll_pin_input_hysteresis_disable(GPIO_HW, g);\n", "\n"),
    "an open drain is not set": (
        "    if (mode & GPIO_MODE_DEF_OD) gpio_ll_od_enable(GPIO_HW, g);\n    else                         gpio_ll_od_disable", "    gpio_ll_od_disable"),
    "a parked pad stays reserved": (
        "    if (rtc_pad(g)) rtc_deinit(g);\n    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n    (void)esp_gpio_revoke(PIN_BIT(g));\n}",
        "    if (rtc_pad(g)) rtc_deinit(g);\n    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n}"),
    "ESP-IDF's calls take no lock": (
        "void hal_gpio_lock(void)   { osal_critical_enter_safe(&s_lock); }\nvoid hal_gpio_unlock(void) { osal_critical_exit_safe(&s_lock); }",
        "void hal_gpio_lock(void)   { }\nvoid hal_gpio_unlock(void) { }"),
    "output level written through a read-modify-write": (
        "gpio_ll_set_level(GPIO_HW, gpio_num, (uint32_t)value);",
        "gpio_ll_set_level(GPIO_HW, gpio_num, (uint32_t)value); gpio_ll_pullup_dis(GPIO_HW, gpio_num);"),
}


def build_and_run(workdir: Path, chip: str, source: str | None):
    stage = workdir / f"stage_{chip}"
    stage.mkdir()
    shutil.copy(HAL / "hal_gpio_priv.h", stage)
    shutil.copy(HAL / "hal_gpio_names.c", stage)
    text = (HAL / "hal_gpio.c").read_text() if source is None else source
    (stage / "hal_gpio.c").write_text(text)
    exe = workdir / f"t_{chip}"
    cc = subprocess.run(["gcc", *CFLAGS, f"-D{chip}", f"-DHAL_GPIO_SRC=\"{stage}/hal_gpio.c\"",
                         f"-DHAL_GPIO_NAMES_SRC=\"{stage}/hal_gpio_names.c\"",
                         f"-I{HOST / 'll_gpio_fake'}", f"-I{HAL}", f"-I{KINC}", str(HOST / "test_hal_ll_gpio.c"),
                         "-o", str(exe)], capture_output=True, text=True)
    if cc.returncode != 0:
        return None, cc.stderr
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    return run.returncode, run.stderr


def test_the_unmodified_file_passes_on_every_layout(tmp_path):
    for chip in CHIPS:
        rc, err = build_and_run(tmp_path, chip, None)
        assert rc == 0, f"{chip}: {err}"


@pytest.mark.parametrize("name", sorted(MUTATIONS))
def test_a_changed_register_sequence_is_caught(tmp_path, name):
    steps = MUTATIONS[name]
    mutated = (HAL / "hal_gpio.c").read_text()
    for old, new in steps if isinstance(steps, list) else [steps]:
        assert mutated.count(old) == 1, f"the mutation '{name}' no longer matches hal_gpio.c exactly once"
        mutated = mutated.replace(old, new)
    caught = []
    for chip in CHIPS:
        rc, err = build_and_run(tmp_path, chip, mutated)
        assert rc is not None, f"'{name}' does not compile on {chip}: {err}"
        if rc != 0:
            caught.append(chip)
    assert caught, f"'{name}' passes the host test on every layout: the sequence is not pinned"
