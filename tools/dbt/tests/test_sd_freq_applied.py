"""DUNEOS_SD_FREQ_KHZ is the SD host clock, on SPI as well as SDMMC, and is applied.

It used to be generated (for SPI, as the bus's max_freq_hz) and never read. Now it is
`sd_card.freq_khz` (20000 unless declared) and `sd_card_bring_up` hands it to the host
whatever the interface, so a board's effective clock stays the 20 MHz it always had.
Everything is generated into tmp_path (LEG-38).
"""

import importlib.util
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
VFS_C = REPO_ROOT / "kernel" / "duneos_kernel" / "src" / "vfs.c"


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_sdfreq", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _board_yaml(name):
    cfg = yaml.safe_load((REPO_ROOT / "boards" / name / "board.yaml").read_text())
    return cfg["board"] if isinstance(cfg.get("board"), dict) else cfg


def _sd_boards():
    return sorted(p.parent.name for p in (REPO_ROOT / "boards").glob("*/board.yaml")
                  if (_board_yaml(p.parent.name).get("sd_card") or {}).get("interface", "spi")
                  == "spi" and _board_yaml(p.parent.name).get("sd_card"))


def test_there_are_spi_sd_boards_to_check():
    assert len(_sd_boards()) >= 4


@pytest.mark.parametrize("name", _sd_boards())
def test_a_spi_board_that_declares_nothing_keeps_20_mhz(name, regenerated_root):
    assert "freq_khz" not in _board_yaml(name)["sd_card"]
    d = _defines((regenerated_root / "boards" / name / "board_config.h").read_text())
    assert d["DUNEOS_SD_FREQ_KHZ"] == "20000"


def test_a_declared_spi_clock_is_emitted(tmp_path):
    board = _board_yaml("m5stack-cardputer")
    board["sd_card"] = dict(board["sd_card"], freq_khz=40000)
    BSPGEN.validate(board, tmp_path / "board.yaml")
    assert _defines(BSPGEN.generate(board))["DUNEOS_SD_FREQ_KHZ"] == "40000"


def test_a_spi_clock_outside_the_two_values_is_refused(tmp_path, capsys):
    board = _board_yaml("m5stack-cardputer")
    board["sd_card"] = dict(board["sd_card"], freq_khz=26000)
    with pytest.raises(SystemExit):
        BSPGEN.validate(board, tmp_path / "board.yaml")
    assert "freq_khz" in capsys.readouterr().err


def test_the_host_clock_is_set_for_both_interfaces():
    src = VFS_C.read_text()
    body = src[src.index("static esp_err_t sd_card_bring_up"):]
    body = body[:body.index("\n}\n")]
    line = "host.max_freq_khz = DUNEOS_SD_FREQ_KHZ;"
    assert body.count(line) == 1
    assert body.index(line) > body.index("#endif", body.index("DUNEOS_SD_SPI_HOST"))
