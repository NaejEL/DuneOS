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
SIZE_KEY = re.compile(
    r"^\s*(flash_size_mb|psram_size_mb|width|height|panel_width|panel_height|rotation|lanes|"
    r"lane_rate_mbps|dpi_clock_hz|(?:hsync|vsync)_\w+|phy_ldo_channel|phy_ldo_mv)\s*:\s*\d+")
SOURCE = re.compile(r"#\s*source:\s*\S")

# Sections the slices so far leave undeclared: a section here is a hardware claim nobody cited.
UNDECLARED = ("touch", "input", "ble", "battery",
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
    assert board["console"] == "none"
    assert board["flash_size_mb"] == 16
    assert board["psram_size_mb"] == 32


def test_the_display_facts_are_cited_and_say_what_width_and_height_are():
    text = BOARD.read_text(encoding="utf-8")
    assert "display:" in text
    block = text[text.index("  display:"):text.index("  # Audio:")]
    prose = re.sub(r"\s*\n\s*#\s*", " ", block)
    assert re.search(r"width. and .height. are the size of /dev/fb0 AFTER .rotation.", prose)
    assert "480" in block and "800" in block
    for key in ("width", "height", "panel_width", "panel_height", "rotation", "lanes",
                "lane_rate_mbps", "dpi_clock_hz", "hsync_pulse_width", "vsync_front_porch",
                "phy_ldo_channel", "phy_ldo_mv"):
        lines = block.splitlines()
        line = next(i for i, l in enumerate(lines) if re.match(rf"\s+{key}:", l))
        assert SOURCE.search(lines[line - 1]), key
    sources = re.findall(r"#\s*source:\s*(.+)", block)
    assert sources
    assert all(src.startswith(("EPH", "UMP", "SBS", "SCH-3", "bench", "owner decision"))
               for src in sources), sources


def test_the_headless_slice_declares_no_other_hardware():
    board = yaml.safe_load(BOARD.read_text(encoding="utf-8"))["board"]
    assert [k for k in UNDECLARED if k in board] == []
    assert "has_sd" not in board
    assert board["sd_card"]["interface"] == "sdmmc"


def test_the_display_block_is_the_dsi_panel():
    board = yaml.safe_load(BOARD.read_text(encoding="utf-8"))["board"]
    d = board["display"]
    assert (d["bus"], d["driver"]) == ("mipi_dsi", "st7701s")
    assert (d["width"], d["height"]) == (480, 800)
    assert (d["panel_width"], d["panel_height"]) == (480, 800)
    assert d["rotation"] == 0
    assert (d["rst_pin"], d["bl_pin"]) == (5, 23)
    assert d["backlight"] == {"mode": "pwm"}


def test_the_audio_facts_are_cited_and_match_the_vendor_net_table():
    text = BOARD.read_text(encoding="utf-8")
    block = text[text.index("  audio:"):text.index("\n  # The WiFi and BLE radio")]
    lines = block.splitlines()
    for key in ("bclk_pin", "ws_pin", "dout_pin", "mclk_pin", "pa_pin", "din_pin", "addr"):
        line = next(i for i, l in enumerate(lines) if re.match(rf"\s+{key}:", l))
        src = lines[line - 1]
        assert SOURCE.search(src), key
        if key != "addr":
            assert "VEN3" in src and re.search(r"GBSP|UMP|ALX", src), key
    assert "bench 2026-12-19" in block and "0xFD" in block
    audio = yaml.safe_load(text)["board"]["audio"]
    assert audio["speaker"]["type"] == "i2s"
    assert [audio["speaker"][k] for k in ("bclk_pin", "ws_pin", "dout_pin", "mclk_pin", "pa_pin")] \
        == [12, 10, 9, 13, 11]
    assert audio["speaker"]["pa_active"] == "high"
    assert audio["mic"] == {"type": "codec", "chip": "MSM381A3729H9CP", "din_pin": 48}
    assert audio["codec"] == {"chip": "es8311", "i2c_id": 0, "addr": 0x18}
    left = text[text.index("  # Left undeclared"):]
    assert "audio" not in left.lower()


def test_the_wifi_link_is_cited_and_reserves_gpio6():
    text = BOARD.read_text(encoding="utf-8")
    block = text[text.index("\n  wifi:"):text.index("  # The connector in use")]
    assert "GPIO6" in text[:text.index("\n  wifi:")][-600:]
    lines = block.splitlines()
    for key in ("transport", "companion", "slot", "width", "clk_pin", "cmd_pin", "d0_pin",
                "d1_pin", "d2_pin", "d3_pin", "reset_pin", "reset_active_high", "freq_khz"):
        i = next(n for n, l in enumerate(lines) if re.match(rf"\s+{key}:", l))
        assert SOURCE.search(lines[i - 1]), key
    sources = re.findall(r"#\s*source:\s*(.+)", block)
    assert all(src.startswith(("UMP", "alexex1993", "ESPHome", "kaber420", "esp_hosted", "bench"))
               for src in sources), sources


def test_the_wifi_link_is_the_hosted_c6_on_slot_one():
    board = yaml.safe_load(BOARD.read_text(encoding="utf-8"))["board"]
    wifi = board["wifi"]
    assert (wifi["transport"], wifi["companion"], wifi["slot"], wifi["width"]) == (
        "esp_hosted_sdio", "esp32c6", 1, 4)
    assert (wifi["clk_pin"], wifi["cmd_pin"]) == (18, 19)
    assert [wifi[f"d{i}_pin"] for i in range(4)] == [14, 15, 16, 17]
    assert (wifi["reset_pin"], wifi["reset_active_high"]) == (54, True)
    left = BOARD.read_text(encoding="utf-8")
    left = left[left.index("  # Left undeclared"):]
    left = left.split("\n  # The ESP32-C6 is the one companion")[0]
    assert "wifi" not in left.lower()


def test_the_usb_facts_are_cited_and_name_the_full_speed_port_on_phy_0():
    """PORT-P4-11 AC1: the connector's PHY is a fact of the board, with its source."""
    text = BOARD.read_text(encoding="utf-8")
    block = text[text.index("\n  usb:"):text.index("  # Left undeclared")]
    lines = block.splitlines()
    for key in ("vid", "pid", "speed", "phy"):
        i = next(n for n, l in enumerate(lines) if re.match(rf"\s+{key}:", l))
        assert SOURCE.search(lines[i - 1]), key
    usb = yaml.safe_load(text)["board"]["usb"]
    assert usb["mode"] == "otg"
    assert (usb["vid"], usb["pid"]) == (0x303A, 0x4DAE)
    assert usb["mtp"] == {"backend": "sd"}
    assert usb["cdc"] == {"enabled": True}
    assert usb["otg_port"] == {"speed": "full", "phy": 0}
    left = text[text.index("  # Left undeclared"):]
    assert "the high-speed controller" in left and "unused by decision" in left


RP2350_BOARD = REPO_ROOT / "boards" / "waveshare-rp2350-touch-lcd-28" / "board.yaml"
RP2350_SOURCES = ("SCH-1", "BSP", "ST7789T3", "DS ")


def test_the_rp2350_board_names_a_source_for_every_pin_and_size():
    lines = RP2350_BOARD.read_text(encoding="utf-8").splitlines()
    assert _uncited(lines) == []
    for i, line in enumerate(lines):
        if PIN_KEY.match(line) or SIZE_KEY.match(line):
            above = lines[i - 1] if i else ""
            cited = (line + above).split("source:", 1)[-1]
            assert cited.strip().startswith(RP2350_SOURCES), (i + 1, line.strip())


def test_the_rp2350_board_facts_and_the_audio_pins_left_alone():
    text = RP2350_BOARD.read_text(encoding="utf-8")
    board = yaml.safe_load(text)["board"]
    assert (board["arch"], board["sdk"], board["cpu"]) == ("arm_cortex_m", "pico-sdk", "rp2350")
    assert board["flash_size_mb"] == 16 and board["psram_size_mb"] == 0
    assert board["pwr_enable_pin"] == 26
    assert board["uart"][0]["tx_pin"] == 0 and board["uart"][0]["rx_pin"] == 1
    assert "NEVER DRIVEN" in text
    declared = [int(m) for m in re.findall(r"^\s*(?:-\s*)?\w*_pin\s*:\s*(\d+)", text, re.M)]
    assert not {2, 3, 4} & set(declared)
    for section in ("touch", "imu", "audio", "sd_card", "battery"):
        assert section not in board, section
