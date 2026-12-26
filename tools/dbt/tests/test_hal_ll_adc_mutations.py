"""tests/host/test_hal_ll_adc.c must fail on a broken hal_adc.c: a mutation that passes means the model is blind."""
import concurrent.futures
import pathlib
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / "tests" / "host"
HAL = ROOT / "arch" / "xtensa_esp32s3" / "hal"
CHIPS = ("FAKE_ESP32", "FAKE_ESP32S3")

GIVE_UP = "        if (left-- == 0) return -ETIMEDOUT;\n"
IDLE_WAIT = ("    while (unit == ADC_UNIT_1 && HAL_FORCE_READ_U32_REG_FIELD(SENS.sar_slave_addr1, meas_status) != 0) {\n"
             + GIVE_UP + "        esp_rom_delay_us(1);\n    }\n")
DONE_WAIT = "    while (!adc_oneshot_ll_get_event(done)) {\n" + GIVE_UP

# name: (text in hal_adc.c, replacement, the chips whose test must fail)
MUTATIONS = {
    "done_wait_unbounded": (DONE_WAIT, DONE_WAIT.replace(GIVE_UP, ""), CHIPS),
    "idle_wait_unbounded": (IDLE_WAIT, IDLE_WAIT.replace(GIVE_UP, ""), CHIPS),
    "idle_wait_missing": (IDLE_WAIT, "", CHIPS),
    "bound_too_long": ("#define CONVERT_TIMEOUT_US 1000", "#define CONVERT_TIMEOUT_US 100000", CHIPS),
    "bound_too_short": ("#define CONVERT_TIMEOUT_US 1000", "#define CONVERT_TIMEOUT_US 20", CHIPS),
    "timeout_reads_as_success": (DONE_WAIT, DONE_WAIT.replace("return -ETIMEDOUT", "break"), CHIPS),
    "lock_kept_after_a_read": ("    ll_adc_unlock(unit);\n    return rc;", "    return rc;", CHIPS),
    "read_without_the_lock": ("    if (!unit_lock(unit)) return -EIO;\n", "", CHIPS),
    "busy_unit_not_waited_for": ("#define LOCK_WAIT_MS 10", "#define LOCK_WAIT_MS 0", CHIPS),
    "busy_unit_waited_for_ever": ("        if (ms == LOCK_WAIT_MS) return false;\n", "", CHIPS),
    "one_attenuation_for_all": ("atten_map[cfg->atten & 3]", "atten_map[3]", CHIPS),
    "rtc_registers_unlocked": ("    LL_RTC_ENTER();\n", "", CHIPS),
    "clock_left_on": ("    ll_adc_analog_clock(false);\n", "", CHIPS),
    "power_never_taken": ("    ll_adc_power(true);\n", "", CHIPS),
    "power_kept_after_deinit": ("    if (adc->cali) ll_adc_cali_delete(adc->cali);\n    ll_adc_power(false);\n",
                                "    if (adc->cali) ll_adc_cali_delete(adc->cali);\n", CHIPS),
    "controller_not_selected": ("    adc_ll_set_controller(unit, ADC_LL_CTRL_RTC);\n", "", ("FAKE_ESP32",)),
    "adc2_outside_the_arbiter": ("unit == ADC_UNIT_2 ? ADC_LL_CTRL_ARB : ADC_LL_CTRL_RTC", "ADC_LL_CTRL_RTC",
                                 ("FAKE_ESP32S3",)),
    "arbiter_loss_ignored": ("    if (!adc_oneshot_ll_raw_check_valid(unit, raw)) return -EIO;\n", "", CHIPS),
    "init_code_never_loaded": ("    ll_adc_init_code_load((adc_unit_t)unit, (adc_atten_t)adc->atten);\n", "",
                               ("FAKE_ESP32S3",)),
    "init_code_never_applied": ("    ll_adc_init_code_apply(unit, atten);\n", "", ("FAKE_ESP32S3",)),
    "attenuation_not_written": ("    adc_oneshot_ll_set_atten(unit, channel, atten);\n", "    (void)atten;\n", CHIPS),
    "dead_adc_reaches_the_calibration": ("if (convert(adc, &raw) == -ETIMEDOUT) {", "if (convert(adc, &raw) == 1) {", CHIPS),
}


def _run(work: pathlib.Path, text: str, chip: str) -> str:
    work.mkdir(parents=True)
    (work / "hal_adc_under_test.c").write_text(text)
    exe = work / "t"
    subprocess.run(["gcc", "-std=c17", "-O1", "-D_POSIX_C_SOURCE=200809L", f"-D{chip}", f"-I{HOST / 'stubs_adc_ll'}",
                    f"-I{work}", f"-I{HAL}", f"-I{ROOT / 'kernel' / 'duneos_kernel' / 'include'}", f"-I{HOST}",
                    str(HOST / "test_hal_ll_adc.c"), "-o", str(exe)], capture_output=True, text=True, check=True)
    try:
        return "pass" if subprocess.run([str(exe)], capture_output=True, timeout=20).returncode == 0 else "fail"
    except subprocess.TimeoutExpired:
        return "hang"


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    base = tmp_path_factory.mktemp("adc_mut")
    text = (HAL / "hal_adc.c").read_text()
    jobs = {("baseline", chip): text for chip in CHIPS}
    for name, (old, new, chips) in MUTATIONS.items():
        assert text.count(old) == 1, f"{name}: the mutated text is not in hal_adc.c exactly once"
        jobs.update({(name, chip): text.replace(old, new) for chip in chips})
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        futures = {k: pool.submit(_run, base / f"{k[0]}-{k[1]}", t, k[1]) for k, t in jobs.items()}
        return {k: f.result() for k, f in futures.items()}


def test_the_shipped_file_passes_on_both_chips(results):
    assert [results["baseline", chip] for chip in CHIPS] == ["pass", "pass"]


@pytest.mark.parametrize("name", sorted(MUTATIONS))
def test_a_broken_hal_adc_is_caught(results, name):
    assert {chip: results[name, chip] for chip in MUTATIONS[name][2] if results[name, chip] == "pass"} == {}
