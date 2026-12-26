"""The ESP32-P4's connector pads (GPIO24-27) are never touched by an ESP-IDF pin function that writes
a USB bit while the PHYs are swapped.

`gpio_ll_func_sel()` and `gpio_ll_pullup_dis()` of ESP-IDF's esp32p4 port write the USB pad and
pull-up bits of the controller their pin number belongs to by default (GPIO24/25: USB-Serial-JTAG,
GPIO26/27: the OTG controller). The Guition keeps the OTG controller on PHY 0, so configuring
UART1 on GPIO26/27 switched its pad off, and a microsecond is enough for the receiver to read a bus
reset.

The defect is proved by behaviour, not by a scan of the sources: the shipped hal_gpio.c, hal_uart.c
and ll_pad.h are compiled against a register model that counts every write of a USB bit and has the
PHYs swapped (tests/host/test_hal_ll_gpio.c, test_hal_ll_uart.c, test_hal_ll_pad.c), and each must
pass here. test_hal_ll_pad_mutations.py breaks the wrappers one rule at a time and shows these
suites fail on each, so a green run cannot be a blind model. The retired raw routines
(hal_usb_pin.c, hal_usb_pin.h, test_usb_pin_raw.c) stay in the tree until the next clean-up and
must be referenced by nothing (tests/host/fake_p4/ is their register model).
"""

import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).parent))

from test_hal_ll_pad_mutations import HAL, build_gpio, build_pad, build_uart  # noqa: E402

RETIRED = ("arch/riscv32/hal/hal_usb_pin.c", "kernel/duneos_kernel/include/duneos/hal_usb_pin.h",
           "tests/host/test_usb_pin_raw.c")
RETIRED_NOTE = "Lot 4 replaced"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def test_the_shipped_pin_paths_write_no_usb_bit_while_the_phys_are_swapped(tmp_path):
    shipped = tmp_path / "shipped"
    shipped.mkdir()
    (shipped / "ll_pad.h").write_text((HAL / "ll_pad.h").read_text())
    for kind, build in (("pad", build_pad), ("gpio", build_gpio), ("uart", build_uart)):
        work = tmp_path / kind
        work.mkdir()
        verdict, detail = build(work, shipped)
        assert verdict == "pass", f"{kind}: {verdict} {detail}"


def test_the_host_models_count_a_usb_bit_write_on_the_default_wiring():
    for name in ("test_hal_ll_gpio.c", "test_hal_ll_pad.c", "test_hal_ll_uart.c"):
        text = _git("show", f":tests/host/{name}")
        assert re.search(r"usb_bit_writes\s*>\s*0|usb_bit_writes\+\+", text), name


def test_the_retired_raw_routines_are_referenced_by_nothing_and_say_so():
    for path in RETIRED:
        assert RETIRED_NOTE in _git("show", f":{path}")[:400], f"{path} lacks its retirement note"
    names = ("hal_usb_pin.c", "hal_usb_pin.h", "duneos/hal_usb_pin.h", "test_usb_pin_raw",
             "duneos_hal_usb_pin_raw_")
    allowed = set(RETIRED) | {"project/port-inventory.md", "CHANGELOG.md", "tools/dbt/tests/test_usb_pin_guard.py",
                              "docs/adr/072-riscv32-arch-layer.md",
                              "tools/dbt/tests/test_hal_ll_confinement.py"}
    offenders = []
    for path in _git("ls-files").splitlines():
        if path in allowed or path.startswith(("tests/host/fake_p4/", ".knowledge/", "third_party/", "specs/", "project/roadmap/")):
            continue
        text = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                              capture_output=True).stdout.decode("utf-8", "ignore")
        if any(n in text for n in names):
            offenders.append(path)
    assert not offenders, f"referenced retired routines: {offenders}"


def test_a_board_with_the_connector_gives_gpio24_to_27_only_to_a_uart():
    """Other roles (SPI, I2C, SDMMC, I2S, LEDC, display, key matrices) are configured inside
    ESP-IDF drivers this scan cannot see: no pin of any of them, single or in a list, may land on
    the connector's pads."""
    def walk(node, chain):
        if isinstance(node, dict):
            for key, value in node.items():
                yield from walk(value, chain + [str(key)])
        elif isinstance(node, list):
            for item in node:
                yield from walk(item, chain)
        elif isinstance(node, int) and not isinstance(node, bool):
            yield chain, node

    checked = 0
    for path in _git("ls-files", "boards").splitlines():
        if not path.endswith("/board.yaml"):
            continue
        cfg = yaml.safe_load(_git("show", f":{path}"))
        usb = (cfg.get("board") or {}).get("usb") or cfg.get("usb") or {}
        if not usb.get("otg_port"):
            continue
        checked += 1
        stray = [(".".join(chain), pin) for chain, pin in walk(cfg, [])
                 if 24 <= pin <= 27 and re.search(r"pin|gpio|row|col", chain[-1])
                 and not any(k.startswith("uart") for k in chain)]
        assert not stray, f"{path}: GPIO24-27 used by a role other than a uart: {stray}"
    assert checked, "no board declares usb.otg_port: this test would prove nothing"
