"""AUDIO-01 — the `audio:` board section in bspgen (AC8, AC9, AC10).

Every board is a dict built in the test body, or bspgen's output regenerated
into tmp_path (the regenerated_root fixture); no generated file is read (LEG-38).
"""

import importlib.util
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_audio", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()
YAML = Path("board.yaml")


def _speaker(**pins):
    return {"type": "i2s", "bclk_pin": 41, "ws_pin": 43, "dout_pin": 42, **pins}


def _board(**extra):
    return {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8, **extra}


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _refused(board, capsys):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate(board, YAML)
    assert exc.value.code not in (0, None)
    return capsys.readouterr().err


# --- AC8 ---------------------------------------------------------------------

def test_audio_is_a_known_board_key():
    assert "audio" in BSPGEN.KNOWN_BOARD_KEYS


def test_a_speaker_enables_the_driver_and_its_pins():
    board = _board(audio={"speaker": _speaker(bclk_pin=46, ws_pin=40, dout_pin=7)})
    BSPGEN.validate(board, YAML)
    assert "CONFIG_DUNEOS_DRV_I2S=y" in BSPGEN.generate_sdkconfig_board(board)
    hdr = _defines(BSPGEN.generate(board))
    assert hdr["DUNEOS_AUDIO_BCLK_PIN"] == "46"
    assert hdr["DUNEOS_AUDIO_WS_PIN"] == "40"
    assert hdr["DUNEOS_AUDIO_DOUT_PIN"] == "7"


def test_no_audio_means_no_driver_and_no_define():
    board = _board()
    assert "CONFIG_DUNEOS_DRV_I2S" not in BSPGEN.generate_sdkconfig_board(board)
    assert "DUNEOS_AUDIO_" not in BSPGEN.generate(board)


def test_a_mic_alone_enables_nothing():
    board = _board(audio={"mic": {"type": "pdm", "clk_pin": 43, "data_pin": 46}})
    BSPGEN.validate(board, YAML)
    assert "CONFIG_DUNEOS_DRV_I2S" not in BSPGEN.generate_sdkconfig_board(board)
    assert "DUNEOS_AUDIO_" not in BSPGEN.generate(board)


def test_the_chip_note_is_not_emitted():
    board = _board(audio={"speaker": _speaker(chip="NS4168")})
    BSPGEN.validate(board, YAML)
    assert "NS4168" not in BSPGEN.generate(board)


@pytest.mark.parametrize("audio,needle", [
    ({"speaker": _speaker(type="pdm")}, "audio.speaker.type"),
    ({"speaker": {"type": "i2s", "bclk_pin": 41, "ws_pin": 43}}, "audio.speaker.dout_pin"),
    ({"speaker": _speaker(ws_pin=-1)}, "audio.speaker.ws_pin"),
    ({"speaker": _speaker(ws_pin=True)}, "audio.speaker.ws_pin"),
    ({"speaker": _speaker(mclk_pin=3)}, "mclk_pin"),
    ({"mic": {"type": "i2s", "clk_pin": 1, "data_pin": 2}}, "audio.mic.type"),
    ({"headphone": {}}, "headphone"),
    ({}, "audio"),
])
def test_a_malformed_audio_section_is_refused(audio, needle, capsys):
    assert needle in _refused(_board(audio=audio), capsys)


# --- AC9 ---------------------------------------------------------------------

def test_a_speaker_pin_on_the_display_reset_is_refused(capsys):
    board = _board(audio={"speaker": _speaker(bclk_pin=46, ws_pin=40, dout_pin=7)},
                   display={"driver": "st7789", "rst_pin": 40})
    err = _refused(board, capsys)
    assert "GPIO40" in err
    assert "audio.speaker.ws_pin" in err and "display.rst_pin" in err


def test_a_speaker_pin_on_uart0_tx_is_refused(capsys):
    board = _board(audio={"speaker": _speaker()},
                   uart=[{"id": 0, "tx_pin": 43, "rx_pin": 44}])
    err = _refused(board, capsys)
    assert "GPIO43" in err
    assert "audio.speaker.ws_pin" in err and "uart[0].tx_pin" in err


def test_a_mic_pin_on_another_section_is_refused(capsys):
    board = _board(audio={"mic": {"type": "pdm", "clk_pin": 39, "data_pin": 46}},
                   spi=[{"id": 2, "mosi_pin": 14, "miso_pin": 39, "clk_pin": 40}])
    err = _refused(board, capsys)
    assert "GPIO39" in err and "audio.mic.clk_pin" in err and "spi[0].miso_pin" in err


def test_a_pin_in_a_pin_list_is_seen(capsys):
    board = _board(audio={"speaker": _speaker()},
                   keyboard_matrix={"row_select_pins": [8, 42, 11]})
    err = _refused(board, capsys)
    assert "keyboard_matrix.row_select_pins[1]" in err


@pytest.mark.parametrize("pins, first, second", [
    ({"bclk_pin": 42}, "bclk_pin", "dout_pin"),
    ({"ws_pin": 41}, "bclk_pin", "ws_pin"),
    ({"dout_pin": 43}, "ws_pin", "dout_pin"),
])
def test_two_speaker_pins_on_one_gpio_are_refused(pins, first, second, capsys):
    err = _refused(_board(audio={"speaker": _speaker(**pins)}), capsys)
    assert f"audio.speaker.{first}" in err and f"audio.speaker.{second}" in err


def test_mic_clock_and_data_on_one_gpio_are_refused(capsys):
    board = _board(audio={"mic": {"type": "pdm", "clk_pin": 43, "data_pin": 43}})
    err = _refused(board, capsys)
    assert "audio.mic.clk_pin" in err and "audio.mic.data_pin" in err


def test_a_gpio_key_not_named_pin_is_seen(capsys):
    board = _board(audio={"speaker": _speaker()},
                   battery={"type": "adc_simple", "chrg_gpio": 42})
    err = _refused(board, capsys)
    assert "GPIO42" in err and "battery.chrg_gpio" in err


def test_a_gpio_list_is_seen(capsys):
    board = _board(audio={"speaker": _speaker()},
                   leds={"status_gpios": [5, 41]})
    err = _refused(board, capsys)
    assert "leds.status_gpios[1]" in err


def test_an_expander_pin_count_is_not_a_gpio():
    board = _board(audio={"speaker": _speaker(bclk_pin=8)},
                   gpio_expanders=[{"type": "pcf8574", "i2c_addr": 0x21, "pins": 8}])
    BSPGEN.validate(board, YAML)


def test_mic_and_speaker_may_share_a_pin():
    board = _board(audio={"speaker": _speaker(),
                          "mic": {"type": "pdm", "clk_pin": 43, "data_pin": 46}})
    BSPGEN.validate(board, YAML)


def test_an_unwired_pin_collides_with_nothing():
    board = _board(audio={"speaker": _speaker()},
                   display={"driver": "st7789", "rst_pin": -1},
                   sd_card={"cd_pin": -1})
    BSPGEN.validate(board, YAML)


# --- AC10 --------------------------------------------------------------------

def test_tembed_gives_gpio40_to_the_speaker(regenerated_root):
    hdr = _defines((regenerated_root / "boards" / "lilygo-t-embed-cc1101" /
                    "board_config.h").read_text(encoding="utf-8"))
    assert hdr["DUNEOS_DISPLAY_RST_PIN"] == "-1"
    assert hdr["DUNEOS_AUDIO_WS_PIN"] == "40"


def test_cardputer_drops_uart0_and_keeps_uart1(regenerated_root):
    out = regenerated_root / "boards" / "m5stack-cardputer"
    hdr = _defines((out / "board_config.h").read_text(encoding="utf-8"))
    assert not [k for k in hdr if k.startswith("DUNEOS_UART0_")]
    assert hdr["DUNEOS_UART1_TX_PIN"] == "2"
    assert hdr["DUNEOS_AUDIO_WS_PIN"] == "43"
    assert "CONFIG_DUNEOS_DRV_I2S=y" in (out / "sdkconfig.board").read_text(encoding="utf-8")


@pytest.mark.parametrize("name", ["esp32s3-qemu", "esp32s3-qemu-psram",
                                  "esp32s3-devkitc", "kincony-A16"])
def test_boards_without_audio_get_no_driver(regenerated_root, name):
    out = regenerated_root / "boards" / name
    assert "DUNEOS_AUDIO_" not in (out / "board_config.h").read_text(encoding="utf-8")
    assert "CONFIG_DUNEOS_DRV_I2S" not in (out / "sdkconfig.board").read_text(encoding="utf-8")


# --- PORT-P4-09: a codec behind the port ---------------------------------------

def _codec_audio(**over):
    audio = {
        "speaker": _speaker(bclk_pin=12, ws_pin=10, dout_pin=9, mclk_pin=13, pa_pin=11,
                            pa_active="high", chip="NS4150"),
        "mic": {"type": "codec", "din_pin": 48},
        "codec": {"chip": "es8311", "i2c_id": 0, "addr": 0x18},
    }
    for key, value in over.items():
        block, _, field = key.partition("__")
        if field:
            audio[block] = {**audio[block], field: value}
        else:
            audio[key] = value
    return audio


def _codec_board(**audio_over):
    return _board(audio=_codec_audio(**audio_over),
                  i2c=[{"id": 0, "sda_pin": 7, "scl_pin": 8, "freq_hz": 100000}])


def test_the_codec_block_is_accepted_and_emits_its_facts():
    board = _codec_board()
    BSPGEN.validate(board, YAML)
    hdr = _defines(BSPGEN.generate(board))
    assert hdr["DUNEOS_AUDIO_MCLK_PIN"] == "13"
    assert hdr["DUNEOS_AUDIO_PA_PIN"] == "11"
    assert hdr["DUNEOS_AUDIO_PA_ACTIVE_HIGH"] == "1"
    assert hdr["DUNEOS_AUDIO_DIN_PIN"] == "48"
    assert hdr["DUNEOS_AUDIO_CODEC_ES8311"] == "1"
    assert hdr["DUNEOS_AUDIO_CODEC_I2C_ID"] == "0"
    assert hdr["DUNEOS_AUDIO_CODEC_ADDR"] == "0x18"
    assert hdr["DUNEOS_AUDIO_BCLK_PIN"] == "12"
    sdk = BSPGEN.generate_sdkconfig_board(board)
    assert "CONFIG_DUNEOS_DRV_I2S=y" in sdk and "CONFIG_DUNEOS_DRV_I2S_CODEC=y" in sdk
    assert "PA_HOLD_OFF" not in sdk


def test_an_active_low_pa_is_emitted_as_such():
    board = _codec_board(speaker__pa_active="low")
    BSPGEN.validate(board, YAML)
    assert _defines(BSPGEN.generate(board))["DUNEOS_AUDIO_PA_ACTIVE_HIGH"] == "0"


@pytest.mark.parametrize("name", ["m5stack-cardputer", "lilygo-t-embed-cc1101"])
def test_the_xtensa_boards_get_none_of_the_codec_facts(regenerated_root, name):
    out = regenerated_root / "boards" / name
    hdr = (out / "board_config.h").read_text(encoding="utf-8")
    sdk = (out / "sdkconfig.board").read_text(encoding="utf-8")
    for needle in ("MCLK", "PA_PIN", "PA_ACTIVE", "DIN_PIN", "CODEC"):
        assert f"DUNEOS_AUDIO_{needle}" not in hdr, needle
    assert "I2S_CODEC" not in sdk


def test_the_guition_declares_the_codec_facts(regenerated_root):
    out = regenerated_root / "boards" / "guition-jc4880p443c"
    hdr = _defines((out / "board_config.h").read_text(encoding="utf-8"))
    assert [hdr[f"DUNEOS_AUDIO_{k}"] for k in ("BCLK_PIN", "WS_PIN", "DOUT_PIN", "MCLK_PIN",
                                               "PA_PIN", "DIN_PIN")] == \
        ["12", "10", "9", "13", "11", "48"]
    assert hdr["DUNEOS_AUDIO_CODEC_ADDR"] == "0x18"
    sdk = (out / "sdkconfig.board").read_text(encoding="utf-8")
    assert "CONFIG_DUNEOS_DRV_I2S=y" in sdk and "CONFIG_DUNEOS_DRV_I2S_CODEC=y" in sdk
    assert "PA_HOLD_OFF" not in sdk


@pytest.mark.parametrize("board,needle", [
    (_codec_board(codec__i2c_id=1), "audio.codec.i2c_id"),
    (_board(audio=_codec_audio()), "audio.codec.i2c_id"),
    (_codec_board(codec__addr=0x07), "audio.codec.addr"),
    (_codec_board(codec__addr=0x78), "audio.codec.addr"),
    (_codec_board(codec__addr="0x18"), "audio.codec.addr"),
    (_codec_board(codec__chip="es9999"), "audio.codec.chip"),
    (_codec_board(codec__bogus=1), "audio.codec"),
    (_codec_board(mic__clk_pin=5), "audio.mic.clk_pin"),
    (_codec_board(mic__data_pin=5), "audio.mic.data_pin"),
    (_codec_board(speaker__pa_active="up"), "audio.speaker.pa_active"),
])
def test_a_bad_codec_block_is_refused_naming_the_key(board, needle, capsys):
    assert needle in _refused(board, capsys)


def test_a_codec_mic_without_a_codec_is_refused(capsys):
    audio = _codec_audio()
    del audio["codec"]
    audio["speaker"] = _speaker()
    err = _refused(_board(audio=audio), capsys)
    assert "audio.mic" in err and "audio.codec" in err


def test_a_codec_mic_without_a_speaker_is_refused(capsys):
    audio = _codec_audio()
    del audio["speaker"]
    assert "audio.speaker" in _refused(_board(audio=audio), capsys)


def test_a_pdm_mic_with_din_pin_is_refused(capsys):
    board = _board(audio={"mic": {"type": "pdm", "clk_pin": 43, "data_pin": 46, "din_pin": 7}})
    assert "audio.mic.din_pin" in _refused(board, capsys)


@pytest.mark.parametrize("key,pin", [("mclk_pin", 13), ("pa_pin", 11)])
def test_mclk_and_pa_pins_claimed_elsewhere_are_refused(key, pin, capsys):
    board = _codec_board()
    board["uart"] = [{"id": 1, "tx_pin": pin, "rx_pin": 27}]
    err = _refused(board, capsys)
    assert f"GPIO{pin}" in err and f"audio.speaker.{key}" in err and "uart[0].tx_pin" in err


def test_mclk_and_pa_need_a_codec(capsys):
    assert "mclk_pin" in _refused(_board(audio={"speaker": _speaker(mclk_pin=3)}), capsys)
    assert "pa_pin" in _refused(_board(audio={"speaker": _speaker(pa_pin=3)}), capsys)


def test_the_codec_needs_an_mclk_and_a_codec_mic(capsys):
    i2c = [{"id": 0, "sda_pin": 7, "scl_pin": 8}]
    audio = _codec_audio()
    del audio["speaker"]["mclk_pin"]
    assert "mclk_pin" in _refused(_board(audio=audio, i2c=i2c), capsys)
    audio = _codec_audio()
    del audio["mic"]
    assert "audio.mic" in _refused(_board(audio=audio, i2c=i2c), capsys)
