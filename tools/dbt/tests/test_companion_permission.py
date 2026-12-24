"""PORT-P4-10: DUNEOS_PERM_FIRMWARE is a permission the whole toolchain knows, and fwupd holds it.

Reads the git index (LEG-38).
"""

import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
try:
    from dbt import capability_map, symcheck
finally:
    sys.path.remove(str(REPO_ROOT / "tools"))


def blob(path):
    sha = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path],
                         capture_output=True, check=True).stdout.decode().split()[1]
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", sha],
                          capture_output=True, check=True).stdout.decode()


def test_the_bit_is_defined_and_distinct():
    bits = symcheck.permission_bits(blob("kernel/duneos_kernel/include/duneos/abi.h"))
    assert bits["DUNEOS_PERM_FIRMWARE"] == 1 << 13
    assert len(set(bits.values())) == len(bits)


def test_the_capability_map_names_it_and_ties_it_to_the_driver():
    assert "DUNEOS_PERM_FIRMWARE" in capability_map.decode_perms(1 << 13)
    assert capability_map.required_configs(1 << 13) == {"CONFIG_DUNEOS_DRV_COMPANION"}


def test_the_manifest_accepts_the_permission_mask_of_fwupd():
    manifest = yaml.safe_load(blob("apps/system/bin/companion/duneos.yaml"))
    mask = int(manifest["permissions"])
    assert mask & (1 << 13)
    assert mask == (1 << 13) | 32 | 64
    assert re.fullmatch(r"[a-z0-9_]+", manifest["name"])


def test_no_other_system_bin_holds_it():
    for path in subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "apps"],
                               capture_output=True, check=True).stdout.decode().split():
        if not path.endswith("duneos.yaml") or path.startswith("apps/system/bin/companion/"):
            continue
        mask = int(yaml.safe_load(blob(path)).get("permissions", 0))
        # 255 and similar "everything" masks of older apps are below bit 13
        assert not mask & (1 << 13), path
