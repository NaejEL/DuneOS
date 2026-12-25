"""The ESP32-P4's connector pads survive every pin call (ESP-IDF's gpio_ll writes the wrong controller).

`gpio_ll_func_sel()` and `gpio_ll_pullup_dis()` of ESP-IDF's esp32p4 port write the USB pad and
pull-up bits of the controller their pin number belongs to by default (GPIO24/25: USB-Serial-JTAG,
GPIO26/27: the OTG controller). The Guition keeps the OTG controller on PHY 0, so configuring the
UART on GPIO26/27 switched its pad off in the middle of the enumeration. Every pin path of the
kernel brackets its ESP-IDF pin calls with `duneos_hal_usb_pin_guard_begin/end`. This reads the git
index (never the working tree).
"""

import re
import subprocess
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

PIN_CALL = re.compile(
    r"\b(gpio_config|gpio_reset_pin|gpio_set_direction|gpio_set_pull_mode|gpio_pullup_(?:en|dis)|"
    r"gpio_pulldown_(?:en|dis)|uart_set_pin|gpio_iomux_(?:in|out)|gpio_func_sel|"
    r"gpio_hal_[a-z_]+|gpio_ll_(?:func_sel|pullup_dis|pullup_en|pulldown_en|pulldown_dis))\s*\(")

# A file that calls the pin functions and does not need the guard, with the reason.
EXEMPT = {
    "arch/riscv32/hal/hal_usb.c": "it is the guard, and takes the PHY with the pins left alone",
}


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def _sources() -> list[str]:
    paths = _git("ls-files", "arch", "kernel", "platform", "lib").splitlines()
    return [p for p in paths if p.endswith(".c")]


def test_every_pin_path_brackets_its_calls_with_the_guard():
    forgotten = []
    for path in _sources():
        if path in EXEMPT:
            continue
        code = _strip_c(_git("show", f":{path}"))
        if not PIN_CALL.search(code):
            continue
        if "duneos_hal_usb_pin_guard_begin" not in code or "duneos_hal_usb_pin_guard_end" not in code:
            forgotten.append(path)
    assert not forgotten, ("a file calls ESP-IDF pin functions without the connector guard "
                           f"(hal_usb.h): {forgotten}")


def test_every_pin_call_has_a_guard_before_it_in_its_function():
    """The guard is begun before the first pin call of a function and ended after the last."""
    bad = []
    for path in _sources():
        if path in EXEMPT:
            continue
        code = _strip_c(_git("show", f":{path}"))
        for body in re.findall(r"\n\{.*?\n\}", code, flags=re.S):
            calls = [m.start() for m in PIN_CALL.finditer(body)]
            if not calls:
                continue
            begin = body.find("duneos_hal_usb_pin_guard_begin")
            end = body.rfind("duneos_hal_usb_pin_guard_end")
            if begin < 0 or end < 0 or begin > calls[0] or end < calls[-1]:
                bad.append(f"{path}: {body.strip().splitlines()[1].strip()[:60]}")
    assert not bad, f"pin calls outside their guard: {bad}"


def test_the_guard_restores_through_the_pure_rule_and_only_when_swapped():
    hal = _strip_c(_git("show", ":arch/riscv32/hal/hal_usb.c"))
    assert "duneos_usb_pad_after_pin_call" in hal
    assert "sw_hw_usb_phy_sel && LP_SYS.usb_ctrl.sw_usb_phy_sel" in hal
    header = _strip_c(_git("show", ":kernel/duneos_kernel/include/duneos/usb_boot_mode.h"))
    assert "phys_swapped && duneos_usb_gpio_on_connector(gpio) ? before : after" in header


def test_a_board_with_the_connector_uses_pins_24_to_27_only_where_the_guard_is_known():
    """Roles that configure a pin through ESP-IDF drivers the guard does not bracket (SPI, I2C,
    SDMMC, I2S, LEDC, display, ...) must not land on GPIO24-27 of a board with usb.otg_port."""
    guarded_roles = {"uart"}
    for path in _git("ls-files", "boards").splitlines():
        if not path.endswith("/board.yaml"):
            continue
        cfg = yaml.safe_load(_git("show", f":{path}"))
        if not ((cfg.get("board") or {}).get("usb") or {}).get("otg_port") and \
                not (cfg.get("usb") or {}).get("otg_port"):
            continue

        def walk(node, role):
            if isinstance(node, dict):
                for key, value in node.items():
                    yield from walk(value, key if role is None or isinstance(value, (dict, list)) else role)
                    if isinstance(value, int) and re.search(r"pin|gpio", str(key)) and 24 <= value <= 27:
                        yield role, key, value
            elif isinstance(node, list):
                for item in node:
                    yield from walk(item, role)

        stray = [(r, k, v) for r, k, v in walk(cfg, None) if r not in guarded_roles]
        assert not stray, f"{path}: GPIO24-27 used by a role the guard does not bracket: {stray}"
