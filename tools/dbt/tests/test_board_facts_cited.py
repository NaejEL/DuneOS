"""Every hardware fact of the Guition JC4880P443C board.yaml names its source.

The file is read as text because the citations are comments the YAML parser drops. A
GPIO number, `flash_size_mb` or `psram_size_mb` with no `# source:` comment on its own line
or the line above is a fact somebody typed from memory (PORT-P4-01 AC1).
"""

import re
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARD = REPO_ROOT / "boards" / "guition-jc4880p443c" / "board.yaml"

PIN_KEY = re.compile(r"^\s*(?:-\s*)?(\w*_pin|\w*_gpio|pin)\s*:\s*(-?\d+)\b")
SIZE_KEY = re.compile(r"^\s*(flash_size_mb|psram_size_mb)\s*:\s*\d+")
SOURCE = re.compile(r"#\s*source:\s*\S")

# Sections the first slice leaves undeclared: a section here is a hardware claim nobody cited.
UNDECLARED = ("display", "touch", "input", "wifi", "ble", "audio", "usb", "battery",
              "lora", "rfid", "network", "recovery_pin", "buttons", "leds")


def _uncited(lines):
    missing = []
    for i, line in enumerate(lines):
        if not (PIN_KEY.match(line) or SIZE_KEY.match(line)):
            continue
        same = SOURCE.search(line)
        above = i > 0 and SOURCE.search(lines[i - 1])
        if not (same or above):
            missing.append((i + 1, line.strip()))
    return missing


def test_every_pin_and_size_names_a_source():
    lines = BOARD.read_text(encoding="utf-8").splitlines()
    assert _uncited(lines) == []


def test_the_checker_flags_an_uncited_pin_and_accepts_a_cited_one():
    assert _uncited(["  sda_pin: 7"]) == [(1, "sda_pin: 7")]
    assert _uncited(["  # source: SCH-1 net ES_I2C_SDA", "  sda_pin: 7"]) == []
    assert _uncited(["  flash_size_mb: 16  # source: GSPEC p.3"]) == []
    assert _uncited(["  # source:", "  psram_size_mb: 32"]) != []


def test_the_facts_the_slice_adopts_are_present():
    board = yaml.safe_load(BOARD.read_text(encoding="utf-8"))["board"]
    assert board["name"] == "guition-jc4880p443c"
    assert (board["arch"], board["sdk"], board["cpu"]) == ("riscv32", "esp-idf", "esp32p4")
    assert board["console"] == "usb_jtag"
    assert board["flash_size_mb"] == 16
    assert board["psram_size_mb"] == 32


def test_the_headless_slice_declares_no_other_hardware():
    board = yaml.safe_load(BOARD.read_text(encoding="utf-8"))["board"]
    assert [k for k in UNDECLARED if k in board] == []
    assert "has_sd" not in board
    assert board["sd_card"]["interface"] == "sdmmc"
