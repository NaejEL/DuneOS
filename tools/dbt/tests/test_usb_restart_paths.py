"""PORT-P4-11 AC4: every USB restart goes through one function.

On the ESP32-P4 the connector's PHY selector lives in the low-power domain and survives every
software reset, so a restart that does not give PHY 0 back leaves the PC with a dead device; on
both chips a restart somebody asked for clears the crash guard. This reads the git index (never
the working tree) and proves that each way the driver restarts the chip reaches
`drv_usb_restart()`, and that nothing else under drivers/usb resets the chip but the ESP32-S3's
way into the ROM's download mode.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
USB_DIR = "kernel/duneos_kernel/src/drivers/usb/"
DRV_USB = USB_DIR + "drv_usb.c"
HAL = "arch/riscv32/hal/hal_usb.c"
ARCH = "arch/riscv32/arch.cmake"

RESET_CALL = re.compile(r"\b(esp_restart|esp_restart_noos|esp_rom_software_reset_\w+|"
                        r"duneos_hal_usb_core_reset|duneos_hal_usb_enter_download|esp_system_abort|abort)\s*\(")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def _blob(path: str) -> str:
    return _strip_c(_git("show", f":{path}"))


def _body(text: str, signature: str) -> str:
    i = text.index(signature)
    j = text.index("{", i)
    depth, k = 0, j
    while True:
        depth += text[k] == "{"
        depth -= text[k] == "}"
        k += 1
        if depth == 0:
            return text[j:k]


@pytest.fixture(scope="module")
def driver():
    return _strip_c(_git("show", f":{DRV_USB}"))


def test_the_scan_is_not_vacuous(driver):
    assert "drv_usb_restart" in driver
    assert _git("ls-files", USB_DIR).count(".c") >= 8


def test_only_the_common_function_resets_the_chip_in_the_usb_driver(driver):
    hits = {}
    for path in _git("ls-files", USB_DIR).split():
        if not path.endswith((".c", ".h")):
            continue
        text = driver if path == DRV_USB else _blob(path)
        found = RESET_CALL.findall(text)
        if found:
            hits[path] = found
    assert hits == {DRV_USB: ["duneos_hal_usb_core_reset", "duneos_hal_usb_enter_download"]}


def test_the_common_function_detaches_then_gives_the_phy_back_then_resets(driver):
    body = _body(driver, "static void usb_restart(bool deliberate)")
    order = [body.index(n) for n in ("guard_clear", "tud_disconnect",
                                     "duneos_hal_usb_phy_release", "duneos_hal_usb_core_reset")]
    assert order == sorted(order)


@pytest.mark.parametrize("entry", [
    "void duneos_reboot_download(void)",
    "void drv_usb_touch_perform(duneos_usb_touch_action_t action)",
    "void duneos_usb_set_boot_mode(int mode)",
    "static void restart_in_mode_b(int reason)",
    "static void commission_cb(void *arg)",
])
def test_each_restart_entry_reaches_the_common_function(driver, entry):
    body = _body(driver, entry)
    assert re.search(r"\b(drv_usb_restart|restart_in_mode_b)\s*\(", body), entry


def test_the_two_sets_of_entries_end_in_the_one_function(driver):
    assert _body(driver, "static void restart_in_mode_b(int reason)").count("drv_usb_restart(") == 1
    assert len(re.findall(r"\bdrv_usb_restart\s*\(", driver)) >= 3


def test_the_download_mode_of_the_s3_quiesces_and_clears_the_guard_first(driver):
    body = _body(driver, "void duneos_reboot_download(void)")
    order = [body.index(n) for n in ("sd_quiesce_before_reset", "guard_clear", "duneos_hal_usb_enter_download")]
    assert order == sorted(order)


def test_every_other_caller_of_esp_restart_is_routed_to_it(driver):
    boot = _body(driver, "bool drv_usb_boot_wants_tinyusb(void)")
    assert "esp_register_shutdown_handler(usb_shutdown_cb)" in boot
    cb = _body(driver, "static void usb_shutdown_cb(void)")
    assert "usb_restart(" in cb
    arch = _git("show", f":{ARCH}")
    assert not re.search(r"DUNEOS_ARCH_LINK_WRAPS\s+esp_restart\b", arch)


def test_a_fault_reboot_keeps_the_crash_guard_armed(driver):
    body = _body(driver, "static void usb_restart(bool deliberate)")
    assert re.search(r"if \(deliberate\)\s*guard_clear\(\);", body)
    assert "retained_write(DUNEOS_HAL_USB_RET_GUARD, duneos_usb_guard_clear())" in _body(driver, "static void guard_clear(void)")
    cb = _body(driver, "static void usb_shutdown_cb(void)")
    assert "duneos_hal_usb_restart_is_fault" in cb
    assert "duneos_hal_usb_restart_is_fault" in _blob(HAL)
    # A stop stuck in a kernel section reboots from the timer's or the app's own task, whose name says nothing.
    p4, s3 = cb.split("#else")
    assert "!duneos_liveness_guard_rebooting()" in p4
    assert re.search(r"if \(!duneos_liveness_guard_rebooting\(\)\)\s*guard_clear\(\);", s3)
    guard = _blob("kernel/duneos_kernel/src/liveness_guard.c")
    assert len(re.findall(r"s_rebooting = true;\s*duneos_sys_restart\(\);", guard)) == guard.count("duneos_sys_restart();") == 2
    assert re.search(r"#define duneos_sys_restart\s+esp_restart\b", _blob(
        "kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/sys_backend.h"))
    assert "\"duneos_live\"" in _git("show", f":{HAL}") and "\"duneos_live\"" in _git(
        "show", ":kernel/duneos_kernel/src/liveness_guard.c")


def test_the_commissioning_fallback_is_told_apart_from_esptool_watchdog_reset(driver):
    body = _body(driver, "bool drv_usb_boot_wants_tinyusb(void)")
    assert re.search(r"fallback_armed\s*&&\s*esp_reset_reason\(\)\s*==\s*ESP_RST_WDT", body)
    arm = _body(driver, "static void before_the_phy(void)")
    assert arm.index("s_commission_armed = COMMISSION_ARMED_MAGIC") < arm.index("duneos_hal_usb_lpwdt_arm")


def test_the_boot_gives_the_mapping_back_before_any_other_usb_action(driver):
    body = _body(driver, "bool drv_usb_boot_wants_tinyusb(void)")
    assert body.lstrip("{ \n").startswith("duneos_hal_usb_phy_release();")


def test_both_guards_arm_before_the_first_phy_switch(driver):
    body = _body(driver, "static void before_the_phy(void)")
    take = body.index("duneos_hal_usb_phy_take")
    for armed in ("duneos_usb_guard_arm", "duneos_tusb_timer_start", "duneos_hal_usb_lpwdt_arm"):
        assert body.index(armed) < take, armed
    assert body.count("duneos_hal_usb_phy_take") == 1


def test_the_guards_arm_before_the_device_starts_and_a_failed_start_gives_the_phy_back(driver):
    body = _body(driver, "void drv_usb_preinit(void)")
    assert body.index("before_the_phy()") < body.index("device_start()") < body.index("start_failed()")
    failed = _body(driver, "static void start_failed(void)")
    assert failed.index("duneos_hal_usb_phy_release") < failed.index("drv_usb_cdc_disable")


def test_only_a_fault_counts_on_the_s3_and_never_the_reset_button():
    hal = _blob("arch/xtensa_esp32s3/hal/hal_usb.c")
    body = _body(hal, "static bool ended_on_a_fault(void)")
    counted = set(re.findall(r"case (ESP_RST_\w+):", body))
    assert counted == {"ESP_RST_SW", "ESP_RST_PANIC", "ESP_RST_INT_WDT", "ESP_RST_TASK_WDT", "ESP_RST_WDT",
                       "ESP_RST_CPU_LOCKUP"}
    assert re.search(r"default:\s*return false;", body)
    assert re.search(r"return ended_on_a_fault\(\) \? s_guard : 0;", hal)
