"""A reset that skips esp_restart() runs no shutdown handler, so it must wait for the SD command in flight itself.

esp_restart() runs the handler that quiesces the card; esp_rom_software_reset_system() and the
USB core reset do not. A reset added anywhere else, or a USB path that drops its quiesce, leaves
a card cut inside a block, which no warm reboot repairs.
"""
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DIRECT = re.compile(r"\b(esp_rom_software_reset_system|esp_restart_noos|duneos_hal_usb_core_reset)\b")
# The panic path cannot wait; the HAL function is reached only through usb_restart(), which quiesces.
ALLOWED = {"kernel/duneos_kernel/src/supervisor.c", "arch/riscv32/hal/hal_usb.c"}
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
    assert len(DIRECT.findall(src)) >= 4, "the scan no longer finds the resets"
    assert _unquiesced(src) == []


def test_no_other_file_resets_the_chip_directly():
    sources = _tracked("kernel/*.c", "arch/*.c", "platform/*.c", "main/*.c")
    found = {n for n, s in sources.items() if DIRECT.search(s) and n != USB}
    assert found <= ALLOWED, f"a direct reset without a quiesce: {sorted(found - ALLOWED)}"


def test_the_scan_sees_a_reset_without_a_quiesce():
    bad = "void a(void)\n{\n    esp_rom_software_reset_system();\n}\n"
    good = "void a(void)\n{\n    sd_quiesce_before_reset();\n    esp_rom_software_reset_system();\n}\n"
    assert _unquiesced(bad + "\nvoid b(void)\n{\n}\n") == ["esp_rom_software_reset_system"]
    assert _unquiesced(good + "\nvoid b(void)\n{\n}\n") == []
    late = "void a(void)\n{\n    esp_rom_software_reset_system();\n    sd_quiesce_before_reset();\n}\n"
    assert _unquiesced(late) == ["esp_rom_software_reset_system"]
