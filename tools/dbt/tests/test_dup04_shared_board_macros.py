"""DUP-04: the kernel header and the app header must agree on every macro both emit.

The kernel `board_config.h` comes from the regenerated_root fixture; the app
`_board.h` is generated in-process into tmp_path. The synthetic board is built
in the test body, so nothing here reads a generated file from the tree.
"""

import importlib.util
import re
import sys
from pathlib import Path

import pytest
import yaml

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from dbt import boardgen  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[3]

SHARED_DISPLAY = {
    "DUNEOS_DISPLAY_WIDTH", "DUNEOS_DISPLAY_HEIGHT", "DUNEOS_DISPLAY_CS_PIN",
    "DUNEOS_DISPLAY_DC_PIN", "DUNEOS_DISPLAY_RST_PIN", "DUNEOS_DISPLAY_BL_PIN",
    "DUNEOS_DISPLAY_FREQ_HZ", "DUNEOS_DISPLAY_ROTATION", "DUNEOS_DISPLAY_MADCTL",
    "DUNEOS_DISPLAY_SWAP_XY", "DUNEOS_DISPLAY_COL_OFFSET",
    "DUNEOS_DISPLAY_ROW_OFFSET",
}
SHARED_ALL = SHARED_DISPLAY | {"DUNEOS_BOARD_NAME", "DUNEOS_HAS_SD"}

_DEFINE = re.compile(r"^#define\s+(\w+)\s+(.*?)\s*$", re.M)


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_dup04", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _tracked_boards():
    return sorted((REPO_ROOT / "boards").glob("*/board.yaml"))


def parse_defines(text):
    return {m.group(1): m.group(2) for m in _DEFINE.finditer(text)}


def disagreements(kernel_text, app_text):
    kernel, app = parse_defines(kernel_text), parse_defines(app_text)
    return {n: (kernel[n], app[n]) for n in kernel.keys() & app.keys()
            if kernel[n] != app[n]}


def _app_header(board, tmp_path):
    out = boardgen.write_to(tmp_path / "app", {"board": board}, board["name"], [])
    return out.read_text(encoding="utf-8")


def _board(yaml_path):
    return yaml.safe_load(yaml_path.read_text(encoding="utf-8"))["board"]


@pytest.mark.parametrize("yaml_path", _tracked_boards(), ids=lambda p: p.parent.name)
def test_shared_macros_identical(yaml_path, regenerated_root, tmp_path):
    board = _board(yaml_path)
    kernel = (regenerated_root / "boards" / yaml_path.parent.name
              / "board_config.h").read_text(encoding="utf-8")
    assert disagreements(kernel, _app_header(board, tmp_path)) == {}


@pytest.mark.parametrize("yaml_path", _tracked_boards(), ids=lambda p: p.parent.name)
def test_shared_macros_intersection_is_not_empty(yaml_path, regenerated_root, tmp_path):
    board = _board(yaml_path)
    kernel = parse_defines((regenerated_root / "boards" / yaml_path.parent.name
                            / "board_config.h").read_text(encoding="utf-8"))
    app = parse_defines(_app_header(board, tmp_path))
    common = kernel.keys() & app.keys()
    assert {"DUNEOS_BOARD_NAME", "DUNEOS_HAS_SD"} <= common
    if yaml_path.parent.name == "m5stack-cardputer":
        assert SHARED_ALL <= common


def test_synthetic_board_exercises_every_diverged_rule(tmp_path):
    board = {
        "name": "synthetic-dup04", "cpu": "esp32s3", "flash_size_mb": 8,
        "has_sd": False,
        "sd_card": {"spi_id": 2, "cd_pin": -1},
        "spi": [
            {"id": 3, "role": "raw", "mosi_pin": 1, "miso_pin": 2, "clk_pin": 3,
             "cs_pin": 4},
            {"id": 2, "role": "raw", "mosi_pin": 5, "miso_pin": 6, "clk_pin": 7,
             "cs_pin": 8},
        ],
        "display": {
            "driver": "st7789", "width": 240, "height": 135,
            "spi_host": "SPI2_HOST", "mosi_pin": 5, "clk_pin": 7,
            "cs_pin": 9, "dc_pin": 10, "rst_pin": 11,
            "rotation": 1, "madctl": 0xA0,
        },
    }
    kernel = BSPGEN.generate(board)
    app = _app_header(board, tmp_path)
    assert disagreements(kernel, app) == {}
    common = parse_defines(kernel).keys() & parse_defines(app).keys()
    assert {"DUNEOS_HAS_SD", "DUNEOS_DISPLAY_MADCTL"} <= common
    assert parse_defines(app)["DUNEOS_HAS_SD"] == "0"
    assert parse_defines(app)["DUNEOS_DISPLAY_SPI_DEV"] == '"/dev/spidev2.0"'
    assert "DUNEOS_DISPLAY_DEV_INDEX" not in parse_defines(app)
    assert "DUNEOS_DISPLAY_DEV_INDEX" not in parse_defines(kernel)
    assert parse_defines(app)["DUNEOS_DISPLAY_SWAP_XY"] == "1"


def test_comparator_reports_the_macro_that_differs():
    kernel = '#define DUNEOS_A   1\n#define DUNEOS_B   0x60\n#define ONLY_K 3\n'
    app = '#define DUNEOS_A 1\n#define DUNEOS_B 96\n#define ONLY_A 3\n'
    assert disagreements(kernel, app) == {"DUNEOS_B": ("0x60", "96")}
