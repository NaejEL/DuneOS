"""DUP-09 — capability_map's permission tables mirror abi.h.

PERM_NAMES and PERM_TO_CONFIG are a hand copy of DUNEOS_PERM_*, under a comment
asking people to keep them in sync. This reads abi.h from the git index and
fails when a bit is missing, extra or renamed.
"""

import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capability_map  # noqa: E402

ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"
_PERM = re.compile(r"^#define\s+(DUNEOS_PERM_\w+)\s+\(1u\s*<<\s*(\d+)\)", re.MULTILINE)


def parse_perm_bits(text):
    return {1 << int(n): name for name, n in _PERM.findall(text)}


def _abi():
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{ABI_H}"],
                          capture_output=True, check=True).stdout.decode()


def test_abi_h_yields_a_non_empty_permission_set():
    assert parse_perm_bits(_abi())


def test_perm_names_equals_the_abi_bits_exactly():
    assert capability_map.PERM_NAMES == parse_perm_bits(_abi())


def test_perm_to_config_has_the_same_bits():
    assert set(capability_map.PERM_TO_CONFIG) == set(parse_perm_bits(_abi()))


def test_the_parser_reports_a_bit_the_tables_lack():
    fragment = _abi() + "\n#define DUNEOS_PERM_EXTRA       (1u << 12)\n"
    parsed = parse_perm_bits(fragment)
    assert parsed != capability_map.PERM_NAMES
    assert parsed[1 << 12] == "DUNEOS_PERM_EXTRA"
