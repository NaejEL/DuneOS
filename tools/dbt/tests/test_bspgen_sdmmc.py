"""PORT-P4-02: an SDMMC SD card in board.yaml, what bspgen emits for it and what it refuses.

Everything is generated into tmp_path (`regenerated_root`, LEG-38: no gitignored file is read).
"""

import importlib.util
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
GUITION = "guition-jc4880p443c"
SDMMC_ONLY = ("DUNEOS_SD_SDMMC", "DUNEOS_SD_LDO_CHAN", "DUNEOS_SD_BUS_WIDTH")
SPI_ONLY = ("DUNEOS_SD_MOSI_PIN", "DUNEOS_SD_MISO_PIN", "DUNEOS_SD_CS_PIN",
            "DUNEOS_SD_SPI_HOST", "DUNEOS_SD_BUS_SHARED")


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_sdmmc", REPO_ROOT / "tools" / "duneos-bspgen.py")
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


def _sd(**over):
    sd = {"interface": "sdmmc", "slot": 0, "width": 4, "clk_pin": 43, "cmd_pin": 44,
          "d0_pin": 39, "d1_pin": 40, "d2_pin": 41, "d3_pin": 42, "cd_pin": -1,
          "ldo_chan": 4, "ldo_mv": 3300}
    sd.update(over)
    return {k: v for k, v in sd.items() if v is not None}


def _board(sd, cpu="esp32p4", **extra):
    return {"name": "x", "cpu": cpu, "flash_size_mb": 16, "sd_card": sd, **extra}


def test_guition_board_config_carries_the_sdmmc_card(regenerated_root):
    text = (regenerated_root / "boards" / GUITION / "board_config.h").read_text()
    d = _defines(text)
    assert d["DUNEOS_HAS_SD"] == "1"
    assert d["DUNEOS_SD_SDMMC"] == "1"
    assert d["DUNEOS_SD_SDMMC_SLOT"] == "0"
    assert d["DUNEOS_SD_BUS_WIDTH"] == "4"
    assert d["DUNEOS_SD_CLK_PIN"] == "43"
    assert d["DUNEOS_SD_CMD_PIN"] == "44"
    assert [d[f"DUNEOS_SD_D{i}_PIN"] for i in range(4)] == ["39", "40", "41", "42"]
    assert d["DUNEOS_SD_CD_PIN"] == "-1"
    assert d["DUNEOS_SD_LDO_CHAN"] == "4"
    assert d["DUNEOS_SD_FREQ_KHZ"] == "20000"
    for name in SPI_ONLY:
        assert name not in d, name


def test_guition_declares_no_has_sd_key():
    text = (REPO_ROOT / "boards" / GUITION / "board.yaml").read_text()
    assert not any(line.strip().startswith("has_sd") for line in text.splitlines())


def test_the_board_facts_say_the_guition_has_sd():
    import sys
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    try:
        from dbt import board_facts
    finally:
        sys.path.remove(str(REPO_ROOT / "tools"))
    import yaml
    board = yaml.safe_load((REPO_ROOT / "boards" / GUITION / "board.yaml").read_text())["board"]
    assert board_facts.has_sd(board)


def test_a_one_bit_card_emits_only_d0():
    hdr = BSPGEN.generate(_board(_sd(width=1, d1_pin=None, d2_pin=None, d3_pin=None)))
    d = _defines(hdr)
    assert d["DUNEOS_SD_BUS_WIDTH"] == "1"
    assert d["DUNEOS_SD_D0_PIN"] == "39"
    assert "DUNEOS_SD_D1_PIN" not in d


def test_a_card_without_interface_is_spi():
    board = {"name": "x", "cpu": "esp32s3", "flash_size_mb": 8,
             "spi": [{"id": 2, "mosi_pin": 1, "miso_pin": 2, "clk_pin": 3, "cs_pin": 4}],
             "sd_card": {"spi_id": 2}}
    d = _defines(BSPGEN.generate(board))
    assert d["DUNEOS_SD_CS_PIN"] == "4"
    for name in SDMMC_ONLY:
        assert name not in d, name


@pytest.mark.parametrize("board, key", [
    (_board(_sd(interface="sdhc")), "interface"),
    (_board(_sd(spi_id=2)), "spi_id"),
    (_board(_sd(ldo_chan=None, ldo_mv=None), cpu="esp32s3"), "interface"),
    (_board(_sd(width=2)), "width"),
    (_board(_sd(d2_pin=None)), "d2_pin"),
    (_board(_sd(clk_pin=None)), "clk_pin"),
    (_board(_sd(d3_pin=39)), "d3_pin"),
    (_board(_sd(ldo_chan=5)), "ldo_chan"),
    (_board(_sd(ldo_chan=0)), "ldo_chan"),
    (_board(_sd(ldo_chan=3), cpu="esp32s3"), "ldo_chan"),
    (_board(_sd(ldo_mv=1800)), "ldo_mv"),
    (_board(_sd(ldo_mv=None)), "ldo_mv"),
    (_board(_sd(freq_khz=26000)), "freq_khz"),
    (_board(_sd(), has_sd=False), "has_sd"),
])
def test_bspgen_refuses_what_cannot_work(board, key, tmp_path, capsys):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate(board, tmp_path / "board.yaml")
    assert exc.value.code != 0
    assert key in capsys.readouterr().err


def test_high_speed_clock_is_accepted(tmp_path):
    BSPGEN.validate(_board(_sd(freq_khz=40000)), tmp_path / "board.yaml")


def test_no_other_board_emits_an_sdmmc_define(regenerated_root):
    boards = [p for p in (regenerated_root / "boards").iterdir() if p.name != GUITION]
    assert len(boards) >= 8
    for board in boards:
        for out in board.iterdir():
            text = out.read_text(errors="replace")
            for name in SDMMC_ONLY:
                assert name not in text, f"{out}: {name}"
