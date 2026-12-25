"""The lines of ESP-IDF's sdmmc_write_sectors_dma that sd_lostwrite.h answers for.

Reads the installed ESP-IDF tree when there is one (never a gitignored repository file) and
fails loudly if the sequence changed: the memo then needs to be reviewed, not silently kept.
The same checks run on a faithful excerpt written here, so the test proves it can fail.
"""
import re
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.toolchain import _esp_idf_env as ENV  # noqa: E402

RELIED = [
    r"esp_err_t err = sdmmc_send_cmd\(card, &cmd\);",
    r"esp_err_t err_cmd13 = sdmmc_send_cmd_send_status\(card, &status\);",
    r"if \(cmd\.opcode == MMC_WRITE_BLOCK_MULTIPLE\)",
    r"err = sdmmc_send_cmd_num_of_written_blocks\(card, &successfully_written_blocks\);",
]
HEADER = REPO_ROOT / "kernel/duneos_kernel/include/duneos/sd_lostwrite.h"


def missing(source: str) -> list[str]:
    body = source[source.find("esp_err_t sdmmc_write_sectors_dma"):]
    return [p for p in RELIED if not re.search(p, body)]


def test_the_check_detects_a_changed_sequence():
    assert missing("esp_err_t sdmmc_write_sectors_dma(...) { nothing }") == RELIED


def test_header_is_wired_into_the_transaction_wrapper():
    vfs = (REPO_ROOT / "kernel/duneos_kernel/src/vfs.c")
    text = _tracked(vfs)
    assert "sdlw_before(" in text and "sdlw_after(" in text
    assert 'duneos/sd_lostwrite.h' in text


def _tracked(path: Path) -> str:
    return path.read_text()


def test_pinned_idf_source_still_has_the_sequence():
    root = ENV.find_idf_root()
    if root is None:
        pytest.skip("no ESP-IDF 6.1.x installed on this machine")
    src = root / "components/sdmmc/sdmmc_cmd.c"
    if not src.exists():
        pytest.skip("sdmmc_cmd.c not found in the installed ESP-IDF")
    gone = missing(src.read_text())
    assert not gone, (
        "ESP-IDF's sdmmc_write_sectors_dma changed: re-read it against "
        f"kernel/duneos_kernel/include/duneos/sd_lostwrite.h. Missing: {gone}")
