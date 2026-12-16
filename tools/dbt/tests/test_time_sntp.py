"""SETTINGS-06 — settimeofday export, TIME permission bit and the SNTP client's
wiring. Everything is read from the git index (LEG-38)."""

import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capability_map, symcheck  # noqa: E402

from .test_symcheck import STB_GLOBAL, make_rel  # noqa: E402

TIME = 1 << 12
BASE_PERMS = 112  # NET | FS_READ | FS_WRITE


def _indexed(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def test_abi_defines_the_time_bit_and_the_v6_history():
    abi = _indexed("kernel/duneos_kernel/include/duneos/abi.h")
    assert re.search(r"#define\s+DUNEOS_PERM_TIME\s+\(1u << 12\)", abi)
    abi_version = int(re.search(r"#define\s+DUNEOS_ABI_VERSION\s+(\d+)\b", abi).group(1))
    assert abi_version >= 6
    assert re.search(r'#define\s+DUNEOS_VERSION_STRING\s+"0\.%d\.\d+"' % abi_version, abi)
    v6 = re.search(r"v6:.*?(?=\n \*\n)", abi, re.S)
    assert v6 and "settimeofday" in v6.group(0)
    assert "DUNEOS_PERM_TIME" in v6.group(0) and "dditive" in v6.group(0)


def test_symbols_has_exactly_one_settimeofday_row_gated_by_time():
    text = _indexed("kernel/duneos_kernel/src/symbols.c")
    assert len(re.findall(r'"settimeofday"', text)) == 1
    assert symcheck.exported_perms(text)["settimeofday"] == "DUNEOS_PERM_TIME"


def test_symcheck_flags_settimeofday_without_the_time_bit():
    text = _indexed("kernel/duneos_kernel/src/symbols.c")
    bits = symcheck.permission_bits(
        _indexed("kernel/duneos_kernel/include/duneos/abi.h"))
    elf = make_rel([("settimeofday", STB_GLOBAL, False)])
    exported = symcheck.exported_perms(text)
    assert symcheck.denied_imports(elf, exported, bits, BASE_PERMS) == [
        ("settimeofday", "DUNEOS_PERM_TIME")]
    assert symcheck.denied_imports(elf, exported, bits, BASE_PERMS | TIME) == []


def test_capability_map_knows_the_time_bit():
    assert capability_map.PERM_NAMES[TIME] == "DUNEOS_PERM_TIME"
    assert capability_map.PERM_TO_CONFIG[TIME] == []


def test_wifi_daemon_declares_time_abi_6_and_links_the_client():
    m = yaml.safe_load(_indexed("apps/system/wifi_daemon/duneos.yaml"))
    assert m["permissions"] == 4208
    assert m["permissions"] & TIME
    assert m["required_abi_version"] == 6
    assert "$SDK/net/sntp.c" in m["sources"]


def test_wifi_daemon_goes_through_the_client_functions():
    src = _indexed("apps/system/wifi_daemon/wifi_daemon.c")
    assert src.count("settimeofday(&") == 1
    assert src.count('"pool.ntp.org"') == 1
    assert "sntp_query(" in src and "sntp_due(" in src
