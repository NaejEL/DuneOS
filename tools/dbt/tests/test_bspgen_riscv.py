"""bspgen output for the ESP32-P4 board, and the proof it leaves the Xtensa boards alone.

PORT-P4-01 AC2 and the generated-file half of AC7(a). Everything is generated into tmp_path
through the `regenerated_root` fixture (LEG-38: no gitignored file is read).
"""

import importlib.util
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
GUITION = "guition-jc4880p443c"
XTENSA_BOARDS = ("m5stack-cardputer", "lilygo-t-embed-cc1101", "esp32s3-devkitc", "kincony-A16")

# Keys that exist only on the ESP32-P4 or only on an S3 PSRAM: each must stay on its own side.
P4_ONLY = ("CONFIG_SPIRAM_MODE_HEX", "CONFIG_SPIRAM_SPEED_200M", "CONFIG_ESP32P4")
S3_PSRAM_ONLY = ("CONFIG_SPIRAM_MODE_OCT", "CONFIG_SPIRAM_FETCH_INSTRUCTIONS",
                 "CONFIG_SPIRAM_RODATA")
ABSENT_DRIVERS = ("RAW80211", "INPUT")


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_riscv", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _board(name):
    with open(REPO_ROOT / "boards" / name / "board.yaml", encoding="utf-8") as f:
        return yaml.safe_load(f)["board"]


def _generate(board):
    return BSPGEN.generate_sdkconfig_board(board)


def _gen_in(regenerated_root, name):
    """bspgen's own files for a board, written next to board_config.h."""
    import subprocess
    import sys
    dest = regenerated_root / "boards" / name
    subprocess.run([sys.executable, str(REPO_ROOT / "tools" / "duneos-bspgen.py"),
                    str(REPO_ROOT / "boards" / name / "board.yaml"), "--out",
                    str(dest / "board_config.h")], check=True, capture_output=True)
    return dest


def test_guition_sdkconfig_board(regenerated_root):
    dest = _gen_in(regenerated_root, GUITION)
    text = (dest / "sdkconfig.board").read_text(encoding="utf-8")
    lines = text.splitlines()

    assert "CONFIG_ESP_CONSOLE_NONE=y" in lines
    assert "CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y" not in lines
    assert "CONFIG_SPIRAM=y" in lines
    flash_mb = _board(GUITION)["flash_size_mb"]
    assert f"CONFIG_ESPTOOLPY_FLASHSIZE_{flash_mb}MB=y" in lines
    assert "CONFIG_SPIRAM_MODE_HEX=y" in lines
    assert "CONFIG_SPIRAM_SPEED_200M=y" in lines

    for symbol in S3_PSRAM_ONLY:
        assert symbol not in text
    for driver in ABSENT_DRIVERS:
        assert f"CONFIG_DUNEOS_DRV_{driver}=y" not in lines
    for driver in ("FB", "FB_DSI", "BACKLIGHT", "WIFI", "I2S", "I2S_CODEC"):
        assert f"CONFIG_DUNEOS_DRV_{driver}=y" in lines
    assert (dest / "idf_target.txt").read_text(encoding="utf-8").strip() == "esp32p4"


def test_the_p4_defaults_to_hex_psram_without_the_s3_keys():
    board = {"name": "p4", "cpu": "esp32p4", "flash_size_mb": 16, "psram_size_mb": 32}
    text = _generate(board)
    assert "CONFIG_SPIRAM_MODE_HEX=y" in text
    assert "CONFIG_SPIRAM_SPEED_200M=y" in text
    for symbol in S3_PSRAM_ONLY + ("CONFIG_SPIRAM_SPEED_80M",):
        assert symbol not in text


@pytest.mark.parametrize("rev, less_v3, suffix", [
    ("0.1", True, "1"), ("1.0", True, "100"), ("3.0", False, "300"), ("3.1", False, "301")])
def test_chip_rev_min_selects_the_matching_options(rev, less_v3, suffix):
    board = {"name": "p4", "cpu": "esp32p4", "flash_size_mb": 16, "chip_rev_min": rev}
    lines = _generate(board).splitlines()
    assert f"CONFIG_ESP32P4_REV_MIN_{suffix}=y" in lines
    assert ("CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y" in lines) is less_v3


def test_chip_rev_min_unset_keeps_the_sdk_default():
    board = {"name": "p4", "cpu": "esp32p4", "flash_size_mb": 16}
    assert "REV_MIN" not in _generate(board)


@pytest.mark.parametrize("board, why", [
    ({"cpu": "esp32p4", "chip_rev_min": "2.0"}, "must be one of"),
    ({"cpu": "esp32p4", "chip_rev_min": 1.0}, "quoted string"),
    ({"cpu": "esp32s3", "chip_rev_min": "1.0"}, "only supported on cpu esp32p4"),
])
def test_chip_rev_min_is_refused_when_it_cannot_mean_anything(board, why, capsys):
    with pytest.raises(SystemExit):
        _generate({"name": "x", "flash_size_mb": 16, **board})
    assert why in capsys.readouterr().err


@pytest.mark.parametrize("cpu, ptype", [("esp32s3", "hex"), ("esp32p4", "opi"),
                                        ("esp32p4", "qspi")])
def test_psram_type_must_fit_the_chip(cpu, ptype, tmp_path):
    board = {"name": "x", "cpu": cpu, "flash_size_mb": 16, "psram_size_mb": 8,
             "psram_type": ptype}
    with pytest.raises(SystemExit):
        BSPGEN.validate(board, tmp_path / "board.yaml")


@pytest.mark.parametrize("name", XTENSA_BOARDS)
def test_xtensa_boards_carry_no_p4_key(name, regenerated_root):
    dest = _gen_in(regenerated_root, name)
    text = (dest / "sdkconfig.board").read_text(encoding="utf-8")
    for symbol in P4_ONLY:
        assert symbol not in text
    assert (dest / "idf_target.txt").read_text(encoding="utf-8").strip() != "esp32p4"


def test_the_s3_psram_branch_is_what_it_was():
    board = {"name": "s3", "cpu": "esp32s3", "flash_size_mb": 8, "psram_size_mb": 8}
    lines = _generate(board).splitlines()
    assert lines[lines.index("# PSRAM"):lines.index("# PSRAM") + 6] == [
        "# PSRAM", "CONFIG_SPIRAM=y", "CONFIG_SPIRAM_MODE_OCT=y", "CONFIG_SPIRAM_SPEED_80M=y",
        "CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y", "CONFIG_SPIRAM_RODATA=y"]


def test_guition_has_gpiochip_and_the_tool_to_drive_it():
    """A bench needs `gpioset -c gpiochip0 <pin>=<0|1>` on this board (the backlight pin among them)."""
    import yaml
    from dbt.tests.profile_index import expand_doc
    profile = expand_doc(yaml.safe_load(
        (REPO_ROOT / "profiles" / "guition-jc4880p443c-default"
         / "profile.yaml").read_text(encoding="utf-8")))
    assert {"gpioinfo", "gpioget", "gpioset"} <= set(profile["apps_flash"])
    text = BSPGEN.generate_sdkconfig_board(_board(GUITION))
    assert "CONFIG_DUNEOS_DRV_GPIO=y" in text.splitlines()
