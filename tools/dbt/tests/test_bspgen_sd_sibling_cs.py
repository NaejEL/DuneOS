"""SD-01: the SD mount holds every other chip-select on its SPI host high.

bspgen emits the sibling list; vfs.c drives it before spi_bus_initialize().
"""

import importlib.util
import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

SPI2 = {"id": 2, "role": "master", "mosi_pin": 9, "miso_pin": 10,
        "clk_pin": 11, "cs_pin": 13}
SD_ON_2 = {"spi_id": 2, "cs_pin": 13}
DISP_MODERN = {"driver": "st7789", "width": 320, "height": 170,
               "spi_id": 2, "cs_pin": 41, "dc_pin": 16, "rst_pin": 40}
DISP_LEGACY = {"driver": "st7789", "width": 320, "height": 170,
               "spi_host": "SPI2_HOST", "mosi_pin": 9, "clk_pin": 11,
               "cs_pin": 41, "dc_pin": 16, "rst_pin": 40}


def _board(**sections):
    b = {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8,
         "spi": [dict(SPI2)], "sd_card": dict(SD_ON_2)}
    b.update(sections)
    return b


def _emitted(board):
    """(count, pins) as generate() emits them, or (None, None) when absent."""
    text = BSPGEN.generate(board)
    count = pins = None
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            if parts[1] == "DUNEOS_SD_SIBLING_CS_COUNT":
                count = int(parts[2])
            elif parts[1] == "DUNEOS_SD_SIBLING_CS_PINS":
                pins = [int(n) for n in re.findall(r"-?\d+", parts[2])]
    return count, pins


def _tracked_board(name):
    path = REPO_ROOT / "boards" / name / "board.yaml"
    return yaml.safe_load(path.read_text(encoding="utf-8"))["board"]


def test_t_embed_lists_display_and_cc1101_cs():
    count, pins = _emitted(_tracked_board("lilygo-t-embed-cc1101"))
    assert count == 2
    assert sorted(pins) == [12, 41]
    assert 13 not in pins


def test_cardputer_lists_no_sibling():
    count, pins = _emitted(_tracked_board("m5stack-cardputer"))
    assert count == 0
    assert pins == []


def test_board_without_sd_emits_nothing():
    board = {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8,
             "has_sd": False, "spi": [dict(SPI2)], "display": dict(DISP_MODERN)}
    text = BSPGEN.generate(board)
    assert "DUNEOS_SD_SIBLING_CS_COUNT" not in text
    assert "DUNEOS_SD_SIBLING_CS_PINS" not in text


def test_display_with_spi_id_on_sd_host_is_listed():
    assert _emitted(_board(display=dict(DISP_MODERN))) == (1, [41])


def test_display_in_legacy_spi_host_form_is_listed():
    assert _emitted(_board(display=dict(DISP_LEGACY))) == (1, [41])


def test_display_on_another_host_is_not_listed():
    disp = dict(DISP_MODERN, spi_id=3)
    board = _board(display=disp)
    board["spi"].append(dict(SPI2, id=3, cs_pin=37))
    assert _emitted(board) == (0, [])


def test_negative_cs_is_not_listed():
    lora = {"spi_id": 2, "cs_pin": -1}
    assert _emitted(_board(lora=lora)) == (0, [])


def test_cs_equal_to_the_sd_cs_is_not_duplicated():
    lora = {"spi_id": 2, "cs_pin": 13}
    assert _emitted(_board(lora=lora, display=dict(DISP_MODERN))) == (1, [41])


def test_repeated_cs_is_listed_once_in_declaration_order():
    lora = {"spi_id": 2, "cs_pin": 12}
    other = {"spi_id": 2, "cs_pin": 12}
    count, pins = _emitted(_board(display=dict(DISP_MODERN), lora=lora,
                                  other=other))
    assert (count, pins) == (2, [41, 12])


def test_vfs_deselects_before_bus_init():
    sha = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--",
         "kernel/duneos_kernel/src/vfs.c"],
        capture_output=True, check=True).stdout.decode().split()[1]
    src = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "cat-file", "blob", sha],
        capture_output=True, check=True).stdout.decode(errors="replace")
    start = src.index("duneos_vfs_mount_sd(void)")
    body = src[start:]
    use = body.index("DUNEOS_SD_SIBLING_CS_PINS")
    init = body.index("spi_bus_initialize(")
    assert use < init
