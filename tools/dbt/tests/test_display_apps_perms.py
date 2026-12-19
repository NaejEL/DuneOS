"""A display app opens the panel through /dev/spidev on the SPI-display boards,
so it needs GPIO | SPI | FB; without SPI the open is refused and the app exits at
once (infrared and tvbgone shipped that way). Read from the git index.
"""

import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

DISPLAY_PERMS = (1 << 0) | (1 << 2) | (1 << 9)
FB_ONLY = {"apps/user/test_fb/duneos.yaml"}


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def test_every_display_app_declares_gpio_spi_fb():
    missing = []
    for path in _git("ls-files", "apps/*duneos.yaml").split():
        if path in FB_ONLY:
            continue
        man = yaml.safe_load(_git("show", f":{path}")) or {}
        if "display" not in (man.get("capabilities") or []):
            continue
        perms = man.get("permissions", 0)
        if perms & DISPLAY_PERMS != DISPLAY_PERMS:
            missing.append(f"{path}: {perms}")
    assert not missing, missing


def test_the_bits_are_the_kernel_ones():
    abi = _git("show", ":kernel/duneos_kernel/include/duneos/abi.h")
    for name, bit in (("GPIO", 0), ("SPI", 2), ("FB", 9)):
        assert f"(1u << {bit})" in [l.split(name, 1)[1].strip() for l in abi.splitlines()
                                    if l.startswith(f"#define DUNEOS_PERM_{name} ")][0]
