"""NET-RAM-01 AC7 — the side-loaded probe app: its manifest, and what it must never call.

Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
APP = "apps/user/test_netmem"

FS_READ = 32
NET = 16


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _sources() -> dict[str, str]:
    files = [p for p in _git("ls-files", APP).splitlines() if p.endswith((".c", ".h"))]
    return {p: _git("show", f":{p}") for p in files}


def test_the_probe_app_is_tracked_with_its_pure_unit():
    names = {Path(p).name for p in _sources()}
    assert {"test_netmem.c", "probe_core.c", "probe_core.h"} <= names


def test_the_manifest_asks_for_net_and_fs_read_and_a_pool_of_its_own():
    manifest = yaml.safe_load(_git("show", f":{APP}/duneos.yaml"))
    assert manifest["name"] == "test_netmem"
    assert manifest["permissions"] & NET and manifest["permissions"] & FS_READ
    assert manifest["permissions"] == NET | FS_READ
    assert manifest["heap_size"] > 0


FORBIDDEN = re.compile(
    r"duneos_wifi_\w+|\bi2c\w*|\bgpio\w*|/dev/dsp|/dev/i2c|/dev/gpiochip|/dev/spidev")


def test_the_probe_calls_no_wifi_i2c_gpio_or_dsp_api():
    sources = _sources()
    assert sources
    hits = []
    for path, text in sources.items():
        stripped = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
        for number, line in enumerate(stripped.splitlines(), 1):
            if FORBIDDEN.search(line):
                hits.append(f"{path}:{number}: {line.strip()}")
    assert not hits, "\n".join(hits)


def test_the_probe_reads_memory_through_the_exported_meminfo_only():
    text = _sources()[f"{APP}/test_netmem.c"]
    assert "duneos_meminfo(" in text
    assert "duneos_netif_wait_ip" in text
