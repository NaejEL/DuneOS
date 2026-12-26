"""The pad calls of the HAL files (arch/xtensa_esp32s3/hal/ll_pad.h) against a USB bit written on the
shared connector's pads.

On the Guition the PHYs are swapped, so ESP-IDF's gpio_ll_func_sel() and gpio_ll_pullup_dis() on
GPIO24 to 27 write the pad bits of the OTG controller, and a cut of a few microseconds is a bus reset.
Each mutation breaks one rule of the wrappers; the host tests that fake the P4's behaviour (the pad test,
the GPIO test on the P4 layout, the UART test) must fail on it. A mutation nothing catches means the
fake is blind there.
"""
import concurrent.futures
import pathlib
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / "tests" / "host"
HAL = ROOT / "arch" / "xtensa_esp32s3" / "hal"
KINC = ROOT / "kernel" / "duneos_kernel" / "include"
SHIPPED = HAL / "ll_pad.h"
CFLAGS = ["-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-D_POSIX_C_SOURCE=200809L"]

ALWAYS_LL_FUNC = ("    if (duneos_hal_usb_pin_shared(gpio))\n        ll_pad_mcu_sel_only(gpio, func);\n    else\n        gpio_ll_func_sel(g, gpio, func);",
                  "    gpio_ll_func_sel(g, gpio, func);")

# name: (text in ll_pad.h, replacement, the host tests besides the pad test that must catch it)
MUTATIONS = {
    "func_sel_always_the_ll_call": (*ALWAYS_LL_FUNC, ("gpio", "uart")),
    "func_sel_shared_goes_to_the_ll_call": (
        "    if (duneos_hal_usb_pin_shared(gpio))\n        ll_pad_mcu_sel_only(gpio, func);",
        "    if (duneos_hal_usb_pin_shared(gpio))\n        gpio_ll_func_sel(g, gpio, func);", ("gpio", "uart")),
    "mcu_sel_only_calls_the_ll_call": (
        "    IO_MUX.gpio[gpio].mcu_sel = func;\n#else", "    gpio_ll_func_sel(GPIO_LL_GET_HW(0), (uint8_t)gpio, func);\n#else", ("gpio", "uart")),
    "mcu_sel_only_wrong_field": (
        "    IO_MUX.gpio[gpio].mcu_sel = func;\n#else", "    IO_MUX.gpio[gpio].fun_wpu = func;\n#else", ("gpio", "uart")),
    "predicate_inverted_in_func_sel": (
        "    if (duneos_hal_usb_pin_shared(gpio))\n        ll_pad_mcu_sel_only(gpio, func);",
        "    if (!duneos_hal_usb_pin_shared(gpio))\n        ll_pad_mcu_sel_only(gpio, func);", ("gpio", "uart")),
    "pullup_always_the_ll_call": (
        "    if (duneos_hal_usb_pin_shared(gpio)) {\n#if CONFIG_IDF_TARGET_ESP32P4\n        IO_MUX.gpio[gpio].fun_wpu = 0;\n#endif\n    } else {\n        gpio_ll_pullup_dis(g, gpio);\n    }",
        "    gpio_ll_pullup_dis(g, gpio);", ("gpio",)),
    "pullup_shared_goes_to_the_ll_call": (
        "#if CONFIG_IDF_TARGET_ESP32P4\n        IO_MUX.gpio[gpio].fun_wpu = 0;\n#endif\n    } else {",
        "        gpio_ll_pullup_dis(g, gpio);\n    } else {", ("gpio",)),
    "pullup_shared_leaves_the_pull_up": (
        "        IO_MUX.gpio[gpio].fun_wpu = 0;\n#endif\n    } else {", "        IO_MUX.gpio[gpio].fun_wpu = 1;\n#endif\n    } else {", ("gpio",)),
    "matrix_out_always_the_driver": (
        "    if (duneos_hal_usb_pin_shared(gpio)) {\n        gpio_dev_t *g = GPIO_LL_GET_HW(0);\n        ll_pad_mcu_sel_only(gpio, PIN_FUNC_GPIO);",
        "    if (false) {\n        gpio_dev_t *g = GPIO_LL_GET_HW(0);\n        ll_pad_mcu_sel_only(gpio, PIN_FUNC_GPIO);", ("uart",)),
    "matrix_out_shared_uses_func_sel": (
        "        ll_pad_mcu_sel_only(gpio, PIN_FUNC_GPIO);\n        gpio_ll_set_output_signal_matrix_source",
        "        gpio_ll_func_sel(g, (uint8_t)gpio, PIN_FUNC_GPIO);\n        gpio_ll_set_output_signal_matrix_source", ("uart",)),
    "matrix_out_shared_enables_first": (
        "        gpio_ll_set_output_signal_matrix_source(g, (uint32_t)gpio, signal_idx, false);\n        gpio_ll_set_output_enable_ctrl(g, (uint8_t)gpio, true, false);",
        "        gpio_ll_set_output_enable_ctrl(g, (uint8_t)gpio, true, false);\n        gpio_ll_set_output_signal_matrix_source(g, (uint32_t)gpio, signal_idx, false);", ()),
    "matrix_out_shared_never_enables": (
        "        gpio_ll_set_output_enable_ctrl(g, (uint8_t)gpio, true, false);\n    } else {\n        gpio_matrix_output",
        "    } else {\n        gpio_matrix_output", ()),
    "matrix_out_shared_never_routes": (
        "        gpio_ll_set_output_signal_matrix_source(g, (uint32_t)gpio, signal_idx, false);\n        gpio_ll_set_output_enable_ctrl(g, (uint8_t)gpio, true, false);",
        "        gpio_ll_set_output_enable_ctrl(g, (uint8_t)gpio, true, false);", ()),
    "iomux_out_always_the_driver": (
        "    if (duneos_hal_usb_pin_shared(gpio))\n        ll_pad_mcu_sel_only(gpio, (uint32_t)func);\n    else\n        (void)gpio_iomux_output",
        "    if (false)\n        ll_pad_mcu_sel_only(gpio, (uint32_t)func);\n    else\n        (void)gpio_iomux_output", ("uart",)),
    "iomux_out_shared_leaves_the_function": (
        "        ll_pad_mcu_sel_only(gpio, (uint32_t)func);\n    else\n        (void)gpio_iomux_output",
        "        (void)func;\n    else\n        (void)gpio_iomux_output", ("uart",)),
    "iomux_in_always_the_driver": (
        "    if (duneos_hal_usb_pin_shared(gpio)) {\n        gpio_dev_t *g = GPIO_LL_GET_HW(0);\n        gpio_ll_set_input_signal_from",
        "    if (false) {\n        gpio_dev_t *g = GPIO_LL_GET_HW(0);\n        gpio_ll_set_input_signal_from", ("uart",)),
    "iomux_in_shared_leaves_the_input_off": (
        "        gpio_ll_input_enable(g, (uint32_t)gpio);\n        ll_pad_mcu_sel_only(gpio, (uint32_t)func);",
        "        ll_pad_mcu_sel_only(gpio, (uint32_t)func);", ()),
    "iomux_in_shared_function_first": (
        "        gpio_ll_set_input_signal_from(g, signal_idx, false);\n        gpio_ll_input_enable(g, (uint32_t)gpio);\n        ll_pad_mcu_sel_only(gpio, (uint32_t)func);",
        "        ll_pad_mcu_sel_only(gpio, (uint32_t)func);\n        gpio_ll_set_input_signal_from(g, signal_idx, false);\n        gpio_ll_input_enable(g, (uint32_t)gpio);", ()),
}


def _run(cmd, exe):
    cc = subprocess.run(cmd, capture_output=True, text=True)
    if cc.returncode != 0:
        return "build", cc.stderr[-500:]
    try:
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired:
        return "hang", ""
    return ("pass" if run.returncode == 0 else "fail"), run.stderr[-300:]


def build_pad(work, src_dir):
    exe = work / "t_pad"
    return _run(["gcc", *CFLAGS, f"-I{src_dir}", f"-I{HOST / 'stubs_uart_ll'}", f"-I{HAL}", f"-I{KINC}",
                 str(HOST / "test_hal_ll_pad.c"), "-o", str(exe)], exe)


def build_gpio(work, src_dir):
    stage = work / "stage_gpio"
    stage.mkdir()
    for name in ("hal_gpio.c", "hal_gpio_priv.h"):
        (stage / name).write_text((HAL / name).read_text())
    exe = work / "t_gpio"
    return _run(["gcc", *CFLAGS, "-DFAKE_ESP32P4", f'-DHAL_GPIO_SRC="{stage}/hal_gpio.c"', f"-I{src_dir}",
                 f"-I{HOST / 'll_gpio_fake'}", f"-I{HAL}", f"-I{KINC}", str(HOST / "test_hal_ll_gpio.c"),
                 "-o", str(exe)], exe)


def build_uart(work, src_dir):
    under = work / "uart"
    under.mkdir()
    (under / "hal_uart_under_test.c").write_text((HAL / "hal_uart.c").read_text())
    exe = work / "t_uart"
    return _run(["gcc", *CFLAGS, "-pthread", f"-I{src_dir}", f"-I{HOST / 'stubs_uart_ll'}", f"-I{under}",
                 f"-I{HAL}", f"-I{KINC}", f"-I{HOST}", str(HOST / "test_hal_ll_uart.c"),
                 str(ROOT / "kernel" / "duneos_kernel" / "src" / "osal_pthread.c"), "-o", str(exe)], exe)


BUILDERS = {"pad": build_pad, "gpio": build_gpio, "uart": build_uart}


def run_all(base, name, text, kinds=("pad", "gpio", "uart")):
    src = base / name / "inc"
    src.mkdir(parents=True)
    (src / "ll_pad.h").write_text(text)
    out = {}
    for kind in kinds:
        work = base / name / f"w_{kind}"
        work.mkdir(parents=True)
        out[kind] = BUILDERS[kind](work, src)
    return out


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    base = tmp_path_factory.mktemp("pad_mut")
    text = SHIPPED.read_text()
    jobs = {}
    for name, (old, new, _) in MUTATIONS.items():
        assert text.count(old) == 1, f"{name}: the mutated text is not in ll_pad.h exactly once"
        jobs[name] = text.replace(old, new)
    out = {"baseline": run_all(base, "baseline", text)}
    # The UART test is timed: only the mutations that name it run it, two builds at a time.
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        futures = {n: pool.submit(run_all, base, n, t, ("pad",) + MUTATIONS[n][2]) for n, t in jobs.items()}
        out.update({n: f.result() for n, f in futures.items()})
    return out


@pytest.mark.parametrize("kind", sorted(BUILDERS))
def test_the_shipped_header_passes_every_host_test(results, kind):
    assert results["baseline"][kind][0] == "pass", results["baseline"][kind][1]


@pytest.mark.parametrize("name", sorted(MUTATIONS))
def test_a_broken_pad_wrapper_is_caught(results, name):
    must = ("pad",) + MUTATIONS[name][2]
    missed = [k for k in must if results[name][k][0] not in ("fail", "hang")]
    assert not missed, f"{name} was not caught by {missed}: " + "; ".join(
        f"{k}={results[name][k]}" for k in missed)
