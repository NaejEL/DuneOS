"""PORT-P4-05: a `wifi:` mapping naming a companion chip, what bspgen emits for it and refuses.

Everything is generated into tmp_path (`regenerated_root`, LEG-38: no gitignored file is read).
"""

import importlib.util
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
GUITION = "guition-jc4880p443c"
TRANSPORT_SYMBOL = "CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO"
HOSTED_ONLY = ("DUNEOS_WIFI_HOSTED", TRANSPORT_SYMBOL, "CONFIG_ESP_HOSTED",
               "CONFIG_ESP_WIFI_REMOTE", "CONFIG_SLAVE_IDF_TARGET")


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_wifi_hosted", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

sys.path.insert(0, str(REPO_ROOT / "tools"))
try:
    from dbt import board_facts, symcheck
finally:
    sys.path.remove(str(REPO_ROOT / "tools"))


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _wifi(**over):
    wifi = {"transport": "esp_hosted_sdio", "companion": "esp32c6", "slot": 1, "width": 4,
            "clk_pin": 18, "cmd_pin": 19, "d0_pin": 14, "d1_pin": 15, "d2_pin": 16,
            "d3_pin": 17, "reset_pin": 54, "reset_active_high": True, "freq_khz": 40000}
    wifi.update(over)
    return {k: v for k, v in wifi.items() if v is not None}


C6 = {"id": "c6", "chip": "esp32c6", "role": "radio", "transport": "wifi",
      "update": "esp_hosted_ota", "image": "esp_hosted_slave_c6_sdio", "version": "2.11.7"}


def _board(wifi, cpu="esp32p4", **extra):
    board = {"name": "x", "cpu": cpu, "flash_size_mb": 16, "wifi": wifi, **extra}
    if isinstance(wifi, dict) and wifi.get("transport"):
        board.setdefault("companions", [dict(C6)])
    return board


def _kconfig(path):
    return [ln for ln in path.read_text().splitlines() if ln and not ln.startswith("#")]


def test_guition_sdkconfig_carries_the_hosted_link(regenerated_root):
    lines = _kconfig(regenerated_root / "boards" / GUITION / "sdkconfig.board")
    for want in (
        "CONFIG_DUNEOS_DRV_WIFI=y",
        f"{TRANSPORT_SYMBOL}=y",
        "CONFIG_ESP_WIFI_REMOTE_ENABLED=y",
        "CONFIG_ESP_WIFI_REMOTE_LIBRARY_HOSTED=y",
        "CONFIG_SLAVE_IDF_TARGET_ESP32C6=y",
        "CONFIG_ESP_HOSTED_ENABLED=y",
        "CONFIG_ESP_HOSTED_SDIO_HOST_INTERFACE=y",
        "CONFIG_ESP_HOSTED_SDIO_SLOT_1=y",
        "CONFIG_ESP_HOSTED_SDIO_4_BIT_BUS=y",
        "CONFIG_ESP_HOSTED_SDIO_CLOCK_FREQ_KHZ=40000",
        "CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_CLK_SLOT_1=18",
        "CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_CMD_SLOT_1=19",
        "CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_D0_SLOT_1=14",
        "CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_D1_4BIT_BUS_SLOT_1=15",
        "CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_D2_4BIT_BUS_SLOT_1=16",
        "CONFIG_ESP_HOSTED_PRIV_SDIO_PIN_D3_4BIT_BUS_SLOT_1=17",
        "CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE=54",
        "CONFIG_ESP_HOSTED_SDIO_RESET_ACTIVE_HIGH=y",
    ):
        assert want in lines, want
    assert "CONFIG_DUNEOS_DRV_RAW80211=y" not in lines


def test_guition_does_not_let_the_transport_restart_the_board(regenerated_root):
    text = (regenerated_root / "boards" / GUITION / "sdkconfig.board").read_text()
    assert "# CONFIG_ESP_HOSTED_TRANSPORT_RESTART_ON_FAILURE is not set" in text
    assert "# CONFIG_ESP_HOSTED_WIFI_AUTO_CONNECT_ON_STA_START is not set" in text


def test_guition_board_config_declares_wifi_and_the_link(regenerated_root):
    d = _defines((regenerated_root / "boards" / GUITION / "board_config.h").read_text())
    assert d["DUNEOS_HAS_WIFI"] == "1"
    assert d["DUNEOS_WIFI_HOSTED_SDIO"] == "1"
    assert d["DUNEOS_WIFI_HOSTED_SLOT"] == "1"
    assert d["DUNEOS_WIFI_HOSTED_BUS_WIDTH"] == "4"
    assert d["DUNEOS_WIFI_HOSTED_CLK_PIN"] == "18"
    assert d["DUNEOS_WIFI_HOSTED_CMD_PIN"] == "19"
    assert [d[f"DUNEOS_WIFI_HOSTED_D{i}_PIN"] for i in range(4)] == ["14", "15", "16", "17"]
    assert d["DUNEOS_WIFI_HOSTED_RESET_PIN"] == "54"
    assert d["DUNEOS_WIFI_HOSTED_RESET_ACTIVE_HIGH"] == "1"


def test_the_facts_say_the_real_guition_board_has_wifi():
    import yaml
    board = yaml.safe_load((REPO_ROOT / "boards" / GUITION / "board.yaml").read_text())["board"]
    assert board_facts.has_wifi(board)
    assert board_facts.wifi_hosted(board)["reset_pin"] == 54


def test_a_hosted_board_counts_as_wifi_for_the_facts_and_the_symbol_check():
    board = _board(_wifi())
    assert board_facts.has_wifi(board)
    assert "CONFIG_DUNEOS_DRV_WIFI" in symcheck.board_configs(board)
    assert not board_facts.has_wifi(_board(False))
    assert not board_facts.has_wifi({"cpu": "esp32s3"})
    assert board_facts.has_wifi({"cpu": "esp32s3", "wifi": True})


def test_wifi_true_on_an_s3_and_false_everywhere_stay_valid(tmp_path):
    BSPGEN.validate(_board(True, cpu="esp32s3"), tmp_path / "board.yaml")
    BSPGEN.validate(_board(False, cpu="esp32s3"), tmp_path / "board.yaml")
    BSPGEN.validate({"name": "x", "cpu": "esp32p4", "flash_size_mb": 16}, tmp_path / "board.yaml")


@pytest.mark.parametrize("board, key", [
    (_board(_wifi(transport="sdio")), "transport"),
    (_board(_wifi(transport=None)), "transport"),
    (_board(_wifi(), cpu="esp32s3"), "transport"),
    (_board(True), "wifi.transport"),
    (_board(_wifi(companion="esp32c3")), "companion"),
    (_board(_wifi(slot=0)), "slot"),
    (_board(_wifi(width=2)), "width"),
    (_board(_wifi(width=None)), "width"),
    (_board(_wifi(d3_pin=None)), "d3_pin"),
    (_board(_wifi(clk_pin=None)), "clk_pin"),
    (_board(_wifi(reset_pin=None)), "reset_pin"),
    (_board(_wifi(reset_pin=99)), "reset_pin"),
    (_board(_wifi(reset_active_high=None)), "reset_active_high"),
    (_board(_wifi(freq_khz=26000)), "freq_khz"),
    (_board(_wifi(d1_pin=14)), "d1_pin"),
    (_board(_wifi(reset_pin=18)), "reset_pin"),
    (_board(_wifi(frequency=1)), "frequency"),
    (_board(_wifi(), sd_card={"interface": "sdmmc", "slot": 0, "width": 4, "clk_pin": 18,
                              "cmd_pin": 44, "d0_pin": 39, "d1_pin": 40, "d2_pin": 41,
                              "d3_pin": 42}), "clk_pin"),
    (_board(_wifi(), display={"bus": "mipi_dsi", "rst_pin": 6}), "GPIO6"),
])
def test_bspgen_refuses_what_cannot_work(board, key, tmp_path, capsys):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate(board, tmp_path / "board.yaml")
    assert exc.value.code != 0
    assert key in capsys.readouterr().err


def test_a_one_bit_link_emits_only_d0(tmp_path):
    board = _board(_wifi(width=1, d1_pin=None, d2_pin=None, d3_pin=None))
    d = _defines(BSPGEN.generate(board))
    assert d["DUNEOS_WIFI_HOSTED_BUS_WIDTH"] == "1"
    assert d["DUNEOS_WIFI_HOSTED_D0_PIN"] == "14"
    assert "DUNEOS_WIFI_HOSTED_D1_PIN" not in d
    frag = BSPGEN.generate_sdkconfig_board(board)
    assert "CONFIG_ESP_HOSTED_SDIO_1_BIT_BUS=y" in frag
    assert "CONFIG_ESP_HOSTED_SDIO_4_BIT_BUS=y" not in frag


def test_an_active_low_reset_is_emitted_as_such():
    frag = BSPGEN.generate_sdkconfig_board(_board(_wifi(reset_active_high=False)))
    assert "CONFIG_ESP_HOSTED_SDIO_RESET_ACTIVE_LOW=y" in frag
    assert "CONFIG_ESP_HOSTED_SDIO_RESET_ACTIVE_HIGH=y" not in frag


def test_no_other_board_emits_a_hosted_symbol(regenerated_root):
    boards = [p for p in (regenerated_root / "boards").iterdir() if p.name != GUITION]
    assert len(boards) >= 8
    for board in boards:
        for out in board.iterdir():
            text = out.read_text(errors="replace")
            for name in HOSTED_ONLY:
                assert name not in text, f"{out}: {name}"
