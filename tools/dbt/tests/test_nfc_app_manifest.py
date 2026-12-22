"""NFC-02 — the `nfc` app's manifest (AC14) and the purity of sdk/nfc (AC1).

Everything is read from the git index (LEG-38: tracked content, never the
working tree of one machine and never a gitignored artefact).
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, requires  # noqa: E402
from dbt.capability_map import PERM_NAMES  # noqa: E402

APP = "apps/user/nfc"
PERM = {name: bit for bit, name in PERM_NAMES.items()}
WANT_PERMISSIONS = (PERM["DUNEOS_PERM_GPIO"] | PERM["DUNEOS_PERM_SPI"]
                    | PERM["DUNEOS_PERM_I2C"] | PERM["DUNEOS_PERM_FS_READ"]
                    | PERM["DUNEOS_PERM_FS_WRITE"] | PERM["DUNEOS_PERM_INPUT"]
                    | PERM["DUNEOS_PERM_FB"] | PERM["DUNEOS_PERM_BATTERY"])


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked(pathspec):
    return [p for p in _git("ls-files", "--", pathspec).splitlines() if p]


def _text(path):
    return _git("show", f":{path}")


@pytest.fixture(scope="module")
def manifest():
    return yaml.safe_load(_text(f"{APP}/duneos.yaml"))


def test_permissions_are_the_nfc_set(manifest):
    assert WANT_PERMISSIONS == 1005
    assert manifest["permissions"] == 1005


def test_requires_a_pn532(manifest):
    assert manifest["requires"] == {"nfc": "pn532"}


def test_heap_is_bounded_and_not_psram(manifest):
    assert 0 < manifest["heap_size"] <= 32768
    assert "heap_size_psram" not in manifest
    assert "stack_size_psram" not in manifest
    assert "psram" not in manifest["requires"]


def test_every_listed_source_is_tracked(manifest):
    tracked = set(_tracked("sdk"))
    assert manifest["sources"]
    for src in manifest["sources"]:
        assert src.startswith("$SDK/"), src
        assert f"sdk/{src[len('$SDK/'):]}" in tracked, src


def test_skipped_by_capability_without_a_pn532(manifest):
    board = yaml.safe_load(_text("boards/m5stack-cardputer/board.yaml"))
    assert requires.unmet(manifest, board)
    with pytest.raises(capabilities.CapabilityMissing, match="nfc"):
        capabilities.resolve(manifest["capabilities"], board, REPO_ROOT / "sdk")


def test_met_on_the_tembed(manifest):
    board = yaml.safe_load(_text("boards/lilygo-t-embed-cc1101/board.yaml"))
    assert requires.unmet(manifest, board) == []


FORBIDDEN_INCLUDE = re.compile(
    r'#\s*include\s*[<"](esp_|freertos/|driver/|duneos/board\.h)')


def test_sdk_nfc_stays_pure():
    files = [p for p in _tracked("sdk/nfc") if p.endswith((".c", ".h"))]
    assert any(p.endswith("nfc_reader.c") for p in files)
    for path in files:
        assert not FORBIDDEN_INCLUDE.search(_text(path)), path
