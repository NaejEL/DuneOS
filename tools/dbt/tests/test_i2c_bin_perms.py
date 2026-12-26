"""The i2c-tools bins open /dev/i2c-N (the I2C node bit) and reads its argv through
duneos_bin_args (FS_READ). Missing either, it prints usage on a board or gets
EACCES on every open. Read from the git index, never the working tree.
"""

import subprocess
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

PERM_I2C = 1 << 3
FS_READ = 1 << 5


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


@pytest.mark.parametrize("name", ["i2cget", "i2cset", "i2ctransfer", "i2c_watch"])
def test_i2c_bin_declares_i2c_and_fs_read(name):
    perms = yaml.safe_load(_show(f"apps/system/bin/{name}/duneos.yaml"))["permissions"]
    assert perms & PERM_I2C
    assert perms & FS_READ


def test_i2c_perm_bit_is_the_one_the_kernel_uses():
    abi = _show("kernel/duneos_kernel/include/duneos/abi.h")
    assert "#define DUNEOS_PERM_I2C         (1u << 3)" in abi
