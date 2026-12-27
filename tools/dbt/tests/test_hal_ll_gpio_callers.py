"""HAL-LL-01 LL-7 — what the callers of hal_gpio.h do with a chip select they release.

On the T-Embed the CC1101's chip select shares the SD card's bus. gpio_reset_pin() left its
pull-up on and gpio_set_direction() kept it; hal_gpio's set_dir clears the pulls, so the
sibling must get its pull-up back, or ESP-IDF's SPI driver disabling the output at the last
close of the node leaves the line floating (ADR 085, LL-7). The register-level half is in
tests/host/test_hal_ll_gpio.c (test_a_released_chip_select_is_driven_high_with_its_pull_up_kept).
"""

import re
import subprocess
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]


def tracked(path: str) -> str:
    out = subprocess.run(["git", "-C", str(REPO), "ls-files", "-s", "--", path],
                         capture_output=True, text=True, check=True).stdout.split()
    return subprocess.run(["git", "-C", str(REPO), "cat-file", "blob", out[1]],
                          capture_output=True, text=True, check=True).stdout


def test_a_sibling_chip_select_gets_its_pull_up_back_after_it_is_driven():
    block = re.search(r"sibling_cs\[i\];.*?sibling_cs\[i\], strerror", tracked(
        "kernel/duneos_kernel/src/vfs.c"), re.S)
    assert block, "the sibling chip-select loop of vfs.c moved: update this test"
    calls = re.findall(r"duneos_hal_gpio_(\w+)\(pin", block.group(0))
    assert calls == ["release", "set_level", "set_dir", "set_pull", "revoke"], calls
    assert "DUNEOS_GPIO_PULL_UP" in block.group(0).split("set_pull")[1]


def test_hal_gpio_h_comes_first_where_a_board_defines_the_direction_macros():
    for path in ("kernel/duneos_kernel/src/vfs.c",
                 "kernel/duneos_kernel/src/drivers/storage/sd_slot_spi.c",
                 "kernel/duneos_kernel/src/drivers/display/st7789_hw.c"):
        lines = [ln for ln in tracked(path).splitlines() if ln.startswith("#include")]
        assert lines[0] == '#include "duneos/hal_gpio.h"', path


def test_a_chip_select_is_high_before_it_drives_and_stays_so_when_its_device_closes():
    text = tracked("arch/xtensa_esp32s3/hal/hal_spi.c")
    add = text[text.index("duneos_hal_spi_dev_add("):text.index("int duneos_hal_spi_dev_reconfig(")]
    assert re.findall(r"duneos_hal_gpio_(\w+)\(dev->cs", add) == ["set_level", "set_dir", "revoke"]
    gone = text[text.index("void duneos_hal_spi_dev_remove("):text.index("int duneos_hal_spi_acquire(")]
    assert "gpio" not in gone
