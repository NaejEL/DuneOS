"""A reset that skips esp_restart() runs no shutdown handler, so it must wait for the SD command in flight itself.

esp_restart() runs the handler that quiesces the card; esp_rom_software_reset_system() and the
USB core reset do not. A reset added anywhere else, or a USB path that drops its quiesce, leaves
a card cut inside a block, which no warm reboot repairs.
"""
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DIRECT = re.compile(r"\b(esp_rom_software_reset_system|esp_restart_noos|duneos_hal_usb_core_reset|duneos_hal_usb_enter_download|esp_deep_sleep_start)\b")
# A panic ends in a reset that runs no shutdown handler either; this one is planned, so it quiesces first.
ABORT = re.compile(r"\besp_system_abort\(")
RESTART = "platform/esp_idf/sched/freertos/system.c"
GUARD = "platform/esp_idf/sched/freertos/boot_guard_s3.c"
# The panic path cannot wait; the HAL functions are reached only from drv_usb.c, which quiesces.
# Deep sleep ends in a reset that runs no shutdown handler: hal_sleep.c is reached only through
# duneos_pm_suspend(), which quiesces right before duneos_hal_sleep_enter() (tested below).
ALLOWED = {"kernel/duneos_kernel/src/supervisor.c", "arch/riscv32/hal/hal_usb.c",
           "arch/xtensa_esp32s3/hal/hal_usb.c",
           "arch/xtensa_esp32s3/hal/hal_sleep.c",
           # On DuneOS's scheduler: esp_restart() itself, and the guard: go_to_download() acts before the first
           # task, with no card mounted yet; settle() resets with the card mounted and quiesces it (both below).
           RESTART, GUARD}
PM = "kernel/duneos_kernel/src/power/pm.c"
USB = "kernel/duneos_kernel/src/drivers/usb/drv_usb.c"


def _tracked(*patterns: str) -> dict[str, str]:
    names = subprocess.run(["git", "-C", str(ROOT), "ls-files", *patterns], capture_output=True,
                           text=True, check=True).stdout.split()
    return {n: subprocess.run(["git", "-C", str(ROOT), "show", f":{n}"], capture_output=True,
                              text=True, check=True).stdout for n in names}


def _functions(src: str) -> list[str]:
    """Top-level function bodies, split at a closing brace in column 0."""
    return re.split(r"\n\}\n", src)


def _unquiesced(src: str) -> list[str]:
    """The resets some function makes before it quiesces, or without ever quiescing."""
    out = []
    for f in _functions(src):
        reset = DIRECT.search(f)
        if not reset:
            continue
        quiesce = f.find("sd_quiesce_before_reset(")
        if quiesce < 0 or quiesce > reset.start():
            out.append(reset[0])
    return out


def test_every_direct_reset_in_the_usb_driver_quiesces_the_card_first():
    src = _tracked(USB)[USB]
    assert set(DIRECT.findall(src)) == {"duneos_hal_usb_core_reset", "duneos_hal_usb_enter_download"}
    assert _unquiesced(src) == []


def test_no_other_file_resets_the_chip_directly():
    sources = _tracked("kernel/*.c", "arch/*.c", "platform/*.c", "main/*.c")
    found = {n for n, s in sources.items() if DIRECT.search(s) and n != USB}
    assert found <= ALLOWED, f"a direct reset without a quiesce: {sorted(found - ALLOWED)}"


def test_the_restart_of_our_scheduler_runs_the_shutdown_handlers_first():
    resets = [f for f in _functions(_tracked(RESTART)[RESTART]) if DIRECT.search(f)]
    assert len(resets) == 1 and "void __wrap_esp_restart(void)" in resets[0]
    assert 0 < resets[0].find("s_shutdown[n]();") < DIRECT.search(resets[0]).start()


def _aborts_unquiesced(src: str) -> list[str]:
    """The functions that end the run in esp_system_abort() without quiescing the card first."""
    out = []
    for f in _functions(src):
        abort = ABORT.search(f)
        if abort and not 0 <= f.find("duneos_vfs_sd_quiesce(") < abort.start():
            out.append(re.findall(r"^(?:static )?\w+ (\w+)\(", f, re.M)[-1])
    return out


def test_go_to_download_resets_only_before_the_first_task():
    functions = _functions(_tracked(GUARD)[GUARD])
    assert [f.count("static void go_to_download(void)") for f in functions if DIRECT.search(f)] == [1]
    callers = [re.findall(r"^(?:static )?void (\w+)\(", f, re.M)[-1] for f in functions if "go_to_download();" in f]
    assert callers == ["boot_guard_first_lines", "boot_guard_start"]


def test_the_boot_guard_quiesces_the_card_before_its_abort_with_a_card_mounted():
    # settle() runs 60 s in, with the card mounted; the abort skips the shutdown handlers. The trial fault is a probe
    # build that no image ships.
    assert _aborts_unquiesced(_tracked(GUARD)[GUARD]) == ["fault"]


def test_the_scan_sees_an_abort_without_a_quiesce():
    bad = "static void settle(void *arg)\n{\n    esp_system_abort(\"x\");\n}\n"
    good = "static void settle(void *arg)\n{\n    duneos_vfs_sd_quiesce();\n    esp_system_abort(\"x\");\n}\n"
    late = "static void settle(void *arg)\n{\n    esp_system_abort(\"x\");\n    duneos_vfs_sd_quiesce();\n}\n"
    assert _aborts_unquiesced(bad + "\nint z;\n") == ["settle"]
    assert _aborts_unquiesced(late) == ["settle"]
    assert _aborts_unquiesced(good + "\nint z;\n") == []


def test_the_scan_sees_a_reset_without_a_quiesce():
    bad = "void a(void)\n{\n    esp_rom_software_reset_system();\n}\n"
    good = "void a(void)\n{\n    sd_quiesce_before_reset();\n    esp_rom_software_reset_system();\n}\n"
    assert _unquiesced(bad + "\nvoid b(void)\n{\n}\n") == ["esp_rom_software_reset_system"]
    assert _unquiesced(good + "\nvoid b(void)\n{\n}\n") == []
    late = "void a(void)\n{\n    esp_rom_software_reset_system();\n    sd_quiesce_before_reset();\n}\n"
    assert _unquiesced(late) == ["esp_rom_software_reset_system"]


def _enters_sleep_unquiesced(src: str) -> list[str]:
    out = []
    for f in _functions(src):
        enter = f.find("duneos_hal_sleep_enter(")
        if enter < 0:
            continue
        quiesce = f.find("duneos_vfs_sd_quiesce(")
        if quiesce < 0 or quiesce > enter:
            out.append("duneos_hal_sleep_enter")
    return out


def test_the_way_into_deep_sleep_quiesces_the_card_first_forced_or_not():
    src = _tracked(PM)[PM]
    assert "duneos_hal_sleep_enter(" in src, "the scan no longer finds the sleep"
    assert _enters_sleep_unquiesced(src) == []
    assert len(_tracked("kernel/*.c")) > 0
    callers = [n for n, s in _tracked("kernel/*.c", "platform/*.c").items()
               if "duneos_hal_sleep_enter(" in s and n != PM]
    assert callers == [], f"another path into deep sleep: {callers}"


def test_the_scan_sees_a_sleep_without_a_quiesce():
    bad = "void a(void)\n{\n    duneos_hal_sleep_enter();\n}\n"
    good = "void a(void)\n{\n    duneos_vfs_sd_quiesce();\n    duneos_hal_sleep_enter();\n}\n"
    late = "void a(void)\n{\n    duneos_hal_sleep_enter();\n    duneos_vfs_sd_quiesce();\n}\n"
    assert _enters_sleep_unquiesced(bad + "\nvoid b(void)\n{\n}\n") == ["duneos_hal_sleep_enter"]
    assert _enters_sleep_unquiesced(late) == ["duneos_hal_sleep_enter"]
    assert _enters_sleep_unquiesced(good + "\nvoid b(void)\n{\n}\n") == []
