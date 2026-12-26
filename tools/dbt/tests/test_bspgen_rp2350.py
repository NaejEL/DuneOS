"""SCHED-02 AC2 — bspgen on the RP2350 board: the header only, with the pins of the table.

Everything is generated into tmp_path; no gitignored file is read.
"""
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARD = "waveshare-rp2350-touch-lcd-28"
BSPGEN = REPO_ROOT / "tools" / "duneos-bspgen.py"

# [SCH-1 GPIO table], the board's pin table
PINS = {
    "DUNEOS_UART0_TX_PIN": 0, "DUNEOS_UART0_RX_PIN": 1,
    "DUNEOS_SPI1_CLK_PIN": 10, "DUNEOS_SPI1_MOSI_PIN": 11, "DUNEOS_SPI1_MISO_PIN": 12,
    "DUNEOS_DISPLAY_CS_PIN": 13, "DUNEOS_DISPLAY_DC_PIN": 14,
    "DUNEOS_DISPLAY_RST_PIN": 15, "DUNEOS_DISPLAY_BL_PIN": 16,
    "DUNEOS_BOARD_PWR_EN_PIN": 26,
}


def _run(yaml_path: Path, out: Path):
    return subprocess.run([sys.executable, str(BSPGEN), str(yaml_path), "--out", str(out)],
                          capture_output=True, text=True)


@pytest.fixture(scope="module")
def generated(tmp_path_factory):
    out_dir = tmp_path_factory.mktemp("rp2350")
    proc = _run(REPO_ROOT / "boards" / BOARD / "board.yaml", out_dir / "board_config.h")
    assert proc.returncode == 0, proc.stderr
    return out_dir


def _defines(text: str) -> dict[str, str]:
    return dict(re.findall(r"^#define\s+(\w+)\s+(\S+)", text, re.M))


def test_the_pins_of_the_board_table_are_in_the_header(generated):
    defines = _defines((generated / "board_config.h").read_text())
    for name, pin in PINS.items():
        assert defines.get(name) == str(pin), name
    assert defines["DUNEOS_CPU_RP2350"] == "1"
    assert defines["DUNEOS_ELF_MACHINE"] == "EM_ARM"


def test_no_espressif_file_is_written(generated):
    assert sorted(p.name for p in generated.iterdir()) == ["board_config.h", "partitions.csv", "sdkconfig.board"]
    config = (generated / "sdkconfig.board").read_text()
    lines = [line for line in config.splitlines() if not line.startswith("#")]
    assert lines and all(line.startswith("CONFIG_DUNEOS_") for line in lines)
    for name in ("USB_CDC", "SPI", "I2C", "BACKLIGHT", "INPUT", "TOUCH", "TOUCH_CST3530"):
        assert f"CONFIG_DUNEOS_DRV_{name}=y" in lines
    assert "CONFIG_DUNEOS_SPI_WORDS=y" in lines and "CONFIG_DUNEOS_DRV_FB=y" not in lines


def test_a_bus_keeps_the_number_of_the_datasheet(generated):
    defines = _defines((generated / "board_config.h").read_text())
    assert defines["DUNEOS_SPI1_HOST"] == defines["DUNEOS_DISPLAY_SPI_HOST"] == "1"
    assert (defines["DUNEOS_TOUCH_INT_PIN"], defines["DUNEOS_TOUCH_RST_PIN"]) == ("18", "17")


def test_the_small_board_has_its_boot_key_and_no_other_input(tmp_path):
    out = tmp_path / "board_config.h"
    proc = _run(REPO_ROOT / "boards" / "waveshare-rp2350-lcd-147" / "board.yaml", out)
    assert proc.returncode == 0, proc.stderr
    defines, config = _defines(out.read_text()), (tmp_path / "sdkconfig.board").read_text()
    assert defines["DUNEOS_BOOT_KEY_SHORT"] == "KEY_DOWN" and "DUNEOS_BTN_GPIO_COUNT" not in defines
    assert "CONFIG_DUNEOS_DRV_INPUT_BOOT_KEY=y" in config and "TOUCH" not in config


def test_an_app_with_a_large_pool_gets_what_the_sram_can_give():
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    from dbt.builder import embedded_manifest
    manifest = {"name": "x", "heap_size": 6144, "heap_size_psram": 917504}
    def pool(**board):
        return embedded_manifest(manifest, "a", {"board": board})["heap_size"]
    assert pool(cpu="rp2350", psram_size_mb=0) == 208 * 1024
    assert pool(cpu="esp32s3", psram_size_mb=8) == 917504
    assert pool(cpu="esp32s3", psram_size_mb=0) == 6144


def test_the_flash_zones_follow_each_other_and_leave_the_last_sector(generated):
    rows = [[c.strip() for c in line.split(",")] for line in (generated / "partitions.csv").read_text().splitlines()
            if not line.startswith("#")]
    zones = [(name, int(offset, 0), int(size, 0)) for name, _, _, offset, size in rows]
    assert [z[0] for z in zones] == ["factory", "sysbin", "userdata"]
    at = 0
    for _, offset, size in zones:
        assert offset == at and size % 4096 == 0
        at += size
    assert at == 16 * 1024 * 1024 - 4096
    defines = _defines((generated / "board_config.h").read_text())
    for name, offset, size in zones[1:]:
        assert int(defines[f"DUNEOS_FLASH_{name.upper()}_OFFSET"], 0) == offset
        assert int(defines[f"DUNEOS_FLASH_{name.upper()}_SIZE"], 0) == size


def test_the_audio_pins_are_never_in_the_header(generated):
    text = (generated / "board_config.h").read_text()
    for pin in (2, 3, 4):
        assert not re.search(rf"^#define\s+\w+_PIN\s+{pin}\s*$", text, re.M), pin


def test_dry_run_prints_no_espressif_target():
    proc = subprocess.run([sys.executable, str(BSPGEN), "--dry-run",
                           str(REPO_ROOT / "boards" / BOARD / "board.yaml")],
                          capture_output=True, text=True)
    assert proc.returncode == 0
    assert "=== board_config.h ===" in proc.stdout
    assert "idf_target.txt" not in proc.stdout


def test_an_unknown_cpu_is_still_refused(tmp_path):
    board = yaml.safe_load((REPO_ROOT / "boards" / BOARD / "board.yaml").read_text())
    board["board"]["cpu"] = "rp9999"
    path = tmp_path / "board.yaml"
    path.write_text(yaml.safe_dump(board))
    proc = _run(path, tmp_path / "out" / "board_config.h")
    assert proc.returncode != 0
    assert "Unknown cpu 'rp9999'" in proc.stderr
    assert not (tmp_path / "out").exists()


def test_the_board_uses_existing_keys_only():
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    import importlib.util
    spec = importlib.util.spec_from_file_location("bspgen_keys", BSPGEN)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    board = yaml.safe_load((REPO_ROOT / "boards" / BOARD / "board.yaml").read_text())["board"]
    assert set(board) <= mod.KNOWN_BOARD_KEYS
    assert (board["cpu"], board["arch"], board["sdk"]) == ("rp2350", "arm_cortex_m", "pico-sdk")


def test_the_corner_radius_reaches_the_apps_and_is_checked():
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    from dbt import board_facts, boardgen
    board = yaml.safe_load((REPO_ROOT / "boards" / "waveshare-rp2350-lcd-147" / "board.yaml").read_text())
    assert "#define DUNEOS_DISPLAY_CORNER_RADIUS 23" in boardgen.generate(board, "x", ["display"])
    other = yaml.safe_load((REPO_ROOT / "boards" / BOARD / "board.yaml").read_text())
    assert "CORNER_RADIUS" not in boardgen.generate(other, "x", ["display"])
    for wrong in (-1, 87, True, "23"):
        with pytest.raises(SystemExit):
            board_facts.display_corner_radius({"width": 320, "height": 172, "corner_radius": wrong})
