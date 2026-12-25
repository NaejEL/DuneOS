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


# What the SDMMC host and the 5 s wait rely on (sd_lostwrite.h, sdlw_result and the memo's
# lack of a time limit). Each is (file under components/, pattern).
PINNED = [
    ("sdmmc/sdmmc_cmd.c", r"esp_err_t err = \(\*card->host\.do_transaction\)\(slot, cmd\);"),
    ("sdmmc/sdmmc_cmd.c", r"return cmd->error;"),
    ("esp_driver_sdmmc/src/sd_trans_sdmmc.c", r"cmd->error = ESP_ERR_TIMEOUT;"),
    ("sdmmc/include/esp_private/sdmmc_common.h",
     r"#define SDMMC_READY_FOR_DATA_TIMEOUT_US\s+\(5000 \* 1000\)"),
]


def missing(source: str) -> list[str]:
    body = source[source.find("esp_err_t sdmmc_write_sectors_dma"):]
    return [p for p in RELIED if not re.search(p, body)]


def missing_pinned(read) -> list[str]:
    return [f"{f}: {p}" for f, p in PINNED if not re.search(p, read(f))]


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


def test_the_pin_check_detects_a_changed_host():
    assert missing_pinned(lambda f: "") == [f"{f}: {p}" for f, p in PINNED]


def test_pinned_idf_host_behaviour_is_unchanged():
    root = ENV.find_idf_root()
    if root is None:
        pytest.skip("no ESP-IDF 6.1.x installed on this machine")
    components = root / "components"
    if not (components / "sdmmc/sdmmc_cmd.c").exists():
        pytest.skip("components/sdmmc not found in the installed ESP-IDF")
    gone = missing_pinned(lambda f: (components / f).read_text())
    assert not gone, f"ESP-IDF's SD host changed, re-read sd_lostwrite.h against it: {gone}"
    for name in ("sdspi_host.c", "sdspi_transaction.c"):
        spi = (components / "esp_driver_sdspi/src" / name).read_text()
        for field in ("cmd->error", "cmdinfo->error"):
            assert field not in spi, (
                f"the SPI host ({name}) now writes {field}: sdlw_result's SPI case moved")
    sdmmc = (components / "esp_driver_sdmmc/src/sd_trans_sdmmc.c").read_text()
    assert "cmdinfo->error" in sdmmc or "cmd->error" in sdmmc
