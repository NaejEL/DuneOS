"""The ESP32-P4's connector pads (GPIO24-27) are never touched by an ESP-IDF pin function while
the PHYs are swapped.

`gpio_ll_func_sel()` and `gpio_ll_pullup_dis()` of ESP-IDF's esp32p4 port write the USB pad and
pull-up bits of the controller their pin number belongs to by default (GPIO24/25: USB-Serial-JTAG,
GPIO26/27: the OTG controller). The Guition keeps the OTG controller on PHY 0, so configuring
UART1 on GPIO26/27 switched its pad off, and a microsecond is enough for the receiver to read a bus
reset. Every kernel pin path asks `duneos_hal_usb_pin_shared()` first and configures such a pin
with `duneos_hal_usb_pin_raw_*` (plain IO MUX and GPIO matrix writes). This reads the git index.
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
HAL = "arch/riscv32/hal/hal_usb.c"

PIN_CALL = re.compile(
    r"\b(gpio_config|gpio_reset_pin|gpio_set_direction|gpio_set_pull_mode|gpio_pullup_(?:en|dis)|"
    r"gpio_pulldown_(?:en|dis)|uart_set_pin|gpio_iomux_(?:in|out)|gpio_func_sel|gpio_matrix_(?:in|out)|"
    r"gpio_hal_[a-z_]+|esp_rom_gpio_[a-z_]+|gpio_ll_(?:func_sel|pullup_dis|pullup_en|pulldown_en|pulldown_dis))\s*\(")

# The ESP-IDF names the raw routines must never use, and the whole kernel must not use on these pins.
FORBIDDEN_IN_RAW = ("gpio_ll_func_sel", "gpio_ll_pullup_dis", "gpio_config", "gpio_reset_pin",
                    "uart_set_pin", "gpio_set_pull_mode", "gpio_matrix_", "esp_rom_gpio_",
                    "gpio_hal_")

# A file that calls the pin functions and does not need the predicate, with the reason.
EXEMPT = {
    HAL: "it is the raw routines, and takes the PHY",
}


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def _sources() -> list[str]:
    paths = _git("ls-files", "arch", "kernel", "platform", "lib").splitlines()
    return [p for p in paths if p.endswith(".c")]


def test_every_pin_path_asks_whether_the_pin_is_shared_before_calling_esp_idf():
    bad = []
    for path in _sources():
        if path in EXEMPT:
            continue
        code = _strip_c(_git("show", f":{path}"))
        for body in re.findall(r"\n\{.*?\n\}", code, flags=re.S):
            calls = [m.start() for m in PIN_CALL.finditer(body)]
            if not calls:
                continue
            asked = body.find("duneos_hal_usb_pin_shared")
            if asked < 0 or asked > calls[0]:
                bad.append(f"{path}: {body.strip().splitlines()[1].strip()[:70]}")
    assert not bad, f"ESP-IDF pin calls without a duneos_hal_usb_pin_shared() check first: {bad}"


def test_the_raw_routines_call_no_esp_idf_pin_function():
    hal = _strip_c(_git("show", f":{HAL}"))
    start = hal.index("static bool phys_swapped(void)")
    end = hal.index("bool duneos_hal_usb_efuse_phy_sel(void)")
    raw = hal[start:end]
    assert "duneos_hal_usb_pin_raw_in_signal" in raw
    used = [name for name in FORBIDDEN_IN_RAW if name in raw]
    assert not used, f"the raw pin routines call ESP-IDF pin functions: {used}"
    assert "IO_MUX.gpio[gpio].mcu_sel = PIN_FUNC_GPIO" in raw


def test_the_predicate_is_the_pure_rule_on_the_selector():
    hal = _strip_c(_git("show", f":{HAL}"))
    assert "duneos_usb_pin_needs_raw(phys_swapped(), gpio)" in hal
    assert "sw_hw_usb_phy_sel && LP_SYS.usb_ctrl.sw_usb_phy_sel" in hal


def test_a_board_with_the_connector_gives_gpio24_to_27_only_to_a_uart():
    """Other roles (SPI, I2C, SDMMC, I2S, LEDC, display) are configured inside ESP-IDF drivers
    that this check cannot see: they must not land on the connector's pads."""
    checked = 0
    for path in _git("ls-files", "boards").splitlines():
        if not path.endswith("/board.yaml"):
            continue
        cfg = yaml.safe_load(_git("show", f":{path}"))
        if not ((cfg.get("board") or {}).get("usb") or {}).get("otg_port") and \
                not (cfg.get("usb") or {}).get("otg_port"):
            continue
        checked += 1

        def walk(node, role):
            if isinstance(node, dict):
                for key, value in node.items():
                    if isinstance(value, int) and re.search(r"pin|gpio", str(key)) and 24 <= value <= 27:
                        yield role, key, value
                    yield from walk(value, key if isinstance(value, (dict, list)) else role)
            elif isinstance(node, list):
                for item in node:
                    yield from walk(item, role)

        stray = [(r, k, v) for r, k, v in walk(cfg, None) if r != "uart"]
        assert not stray, f"{path}: GPIO24-27 used by a role other than a uart: {stray}"
    assert checked, "no board declares usb.otg_port: this test would prove nothing"
