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
        "    output_disable(g);\n    if (rtc_pad(g)) rtc_deinit(g);\n    gpio_ll_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n    (void)esp_gpio_revoke",
        "    if (rtc_pad(g)) rtc_deinit(g);\n    output_disable(g);\n    gpio_ll_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n    (void)esp_gpio_revoke"),
    "output enabled before the matrix source is set": (
        "    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    gpio_ll_output_enable(GPIO_HW, g);",
        "    gpio_ll_output_enable(GPIO_HW, g);\n    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);"),
    "matrix source not set": (
        "    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);\n    gpio_ll_output_enable(GPIO_HW, g);",
        "    gpio_ll_output_enable(GPIO_HW, g);"),
    "set_dir applies a pull-up": (
        "config_pin(gpio_num, !out, out, false, false, GPIO_INTR_DISABLE)",
        "config_pin(gpio_num, !out, out, true, false, GPIO_INTR_DISABLE)"),
    "release forgets to give the pad back": (
        "    (void)esp_gpio_revoke(PIN_BIT(g));\n", "\n"),
    "release leaves the output signal on the matrix": (
        "    esp_rom_gpio_connect_out_signal((uint32_t)g, SIG_GPIO_OUT_IDX, false, false);\n", "\n"),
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
        "    gpio_ll_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);\n    PIN_UNLOCK();\n    return 0;\n}\n\n/* --- the interrupt service",
        "    PIN_UNLOCK();\n    return 0;\n}\n\n/* --- the interrupt service"),
    "pulls written before the direction": (
        "    if (output) output_enable(g);\n    else        output_disable(g);\n\n    if (pull_up)   pullup_en(g);   else pullup_dis(g);\n    if (pull_down) pulldown_en(g); else pulldown_dis(g);\n",
        "    if (pull_up)   pullup_en(g);   else pullup_dis(g);\n    if (pull_down) pulldown_en(g); else pulldown_dis(g);\n    if (output) output_enable(g);\n    else        output_disable(g);\n"),
    "level interrupt cleared before its handler": (
        "if (PIN_BIT(g) & s_edge_mask) {", "if (1) {"),
    "edge interrupt cleared after its handler": (
        "if (PIN_BIT(g) & s_edge_mask) {", "if (0) {"),
    "a status bit with no handler left set": (
        "        if (!cleared)\n            status_clear(g);\n", "        (void)cleared;\n"),
    "service allocated on every call": [
        ("    if (s_tab)\n        return 0;\n\n    isr_entry_t", "    isr_entry_t"),
        ("    if (!s_tab) {\n        s_tab = tab;", "    {\n        s_tab = tab;")],
    "interrupt source not the GPIO one": (
        "ll_intr_alloc(GPIO_LL_INTR_SOURCE0,", "ll_intr_alloc(GPIO_LL_INTR_SOURCE0 + 1,"),
    "handler installed without the pad lock": (
        "static void handler_set(int g, duneos_gpio_isr_t fn, void *arg)\n{\n    PIN_LOCK();",
        "static void handler_set(int g, duneos_gpio_isr_t fn, void *arg)\n{"),
    "handler installed with the interrupt left on": (
        "    PIN_LOCK();\n    pin_intr_disable(g);\n    s_tab[g].fn = fn;", "    PIN_LOCK();\n    s_tab[g].fn = fn;"),
    "wake mask without the interrupt-safe lock": (
        "    osal_critical_enter_isr(&s_lock);\n    pin_intr_disable(gpio_num);\n    osal_critical_exit_isr(&s_lock);",
        "    pin_intr_disable(gpio_num);"),
    "wake armed before the pad interrupt is masked": (
        "    PIN_LOCK();\n    pin_intr_disable(gpio_num);\n    PIN_UNLOCK();\n    if (hal_gpio_wakeup_enable",
        "    if (hal_gpio_wakeup_enable"),
    "the sleep wake source is armed first": (
        "    if (hal_gpio_wakeup_enable(gpio_num, active_level) != 0)\n        return -1;\n    handler_set(gpio_num, isr, arg);\n    if (esp_sleep_enable_gpio_wakeup() != ESP_OK) { errno = EIO; return -1; }",
        "    if (esp_sleep_enable_gpio_wakeup() != ESP_OK) { errno = EIO; return -1; }\n    if (hal_gpio_wakeup_enable(gpio_num, active_level) != 0)\n        return -1;\n    handler_set(gpio_num, isr, arg);"),
    "pull written without the pad lock": (
        "    PIN_LOCK();\n    switch (pull) {", "    switch (pull) {"),
    "pull down cleared after pull up on set_pull": (
        "case DUNEOS_GPIO_PULL_UP:     pulldown_dis(gpio_num); pullup_en(gpio_num);  break;",
        "case DUNEOS_GPIO_PULL_UP:     pullup_en(gpio_num); pulldown_dis(gpio_num);  break;"),
    "ESP32 RTC pull written without the RTC lock": (
        "        LL_RTC_ENTER();\n        rtcio_ll_pullup_disable(rtc_io_num_map[g]);\n        LL_RTC_EXIT();",
        "        rtcio_ll_pullup_disable(rtc_io_num_map[g]);"),
    "rtc deinit without the RTC lock": (
        "    LL_RTC_ENTER();\n    rtcio_ll_function_select", "    rtcio_ll_function_select"),
    "pad hysteresis left on (P4)": (
        "    gpio_ll_pin_input_hysteresis_disable(GPIO_HW, g);\n", "\n"),
    "ESP-IDF's service install accepted": (
        "return ESP_ERR_INVALID_STATE;", "return ESP_OK;"),
    "output level written through a read-modify-write": (
        "gpio_ll_set_level(GPIO_HW, gpio_num, (uint32_t)value);",
        "gpio_ll_set_level(GPIO_HW, gpio_num, (uint32_t)value); gpio_ll_pullup_dis(GPIO_HW, gpio_num);"),
}


def build_and_run(workdir: Path, chip: str, source: str | None):
    stage = workdir / f"stage_{chip}"
    stage.mkdir()
    shutil.copy(HAL / "hal_gpio_priv.h", stage)
    text = (HAL / "hal_gpio.c").read_text() if source is None else source
    (stage / "hal_gpio.c").write_text(text)
    exe = workdir / f"t_{chip}"
    cc = subprocess.run(["gcc", *CFLAGS, f"-D{chip}", f"-DHAL_GPIO_SRC=\"{stage}/hal_gpio.c\"",
                         f"-I{HOST / 'll_gpio_fake'}", f"-I{KINC}", str(HOST / "test_hal_ll_gpio.c"),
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
