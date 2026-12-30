"""PORT-P4-11 AC2: `usb.otg_port`, the fact naming the connector's PHY on the ESP32-P4.

Everything is generated into tmp_path (the `regenerated_root` fixture) or in memory, never read
from a gitignored file. The other boards' generated files are compared with what the parent of
the commit that added this key generated.
"""

import importlib.util
import io
import re
import subprocess
import sys
import tarfile
from pathlib import Path

import pytest
import yaml
import sys as _sys, pathlib as _pl
_sys.path.insert(0, str(_pl.Path(__file__).parent))
_sys.path.insert(0, str(_pl.Path(__file__).resolve().parents[2]))
from arm_boards import ARM_BOARDS  # noqa: E402
from dbt.tests.bspgen_stamp import MTD_PARTS, without_esp_eth, without_speed_keys  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[3]
GUITION = "guition-jc4880p443c"
BASE = "a032657dff4d2403882c3789ba7d0e6927dacf6c"  # ESP-IDF 6.1.1, before the OTG port
GENERATED = ("board_config.h", "sdkconfig.board", "partitions.csv", "idf_target.txt")


def _bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_otg_port", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _bspgen()


def _guition():
    with open(REPO_ROOT / "boards" / GUITION / "board.yaml", encoding="utf-8") as f:
        return yaml.safe_load(f)["board"]


def _refusal(board, capsys):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate_usb(board, Path("board.yaml"))
    assert exc.value.code != 0
    return capsys.readouterr().err


def test_the_guition_gets_the_tinyusb_files_and_the_phy_define(regenerated_root):
    dest = regenerated_root / "boards" / GUITION
    lines = (dest / "sdkconfig.board").read_text(encoding="utf-8").splitlines()
    for line in ("CONFIG_ESP_CONSOLE_NONE=y", "CONFIG_DUNEOS_DRV_USB_MTP=y",
                 "CONFIG_DUNEOS_DRV_USB_CDC=y"):
        assert line in lines, line
    assert "CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y" not in lines
    header = (dest / "board_config.h").read_text(encoding="utf-8")
    assert "#define DUNEOS_USB_OTG_PHY" in header
    phy = next(l for l in header.splitlines() if "DUNEOS_USB_OTG_PHY" in l)
    assert phy.split()[-1] == "0"


def test_the_committed_guition_board_validates():
    BSPGEN.validate(_guition(), Path("board.yaml"))


def test_the_key_is_refused_on_another_cpu(capsys):
    board = _guition()
    board["cpu"] = "esp32s3"
    err = _refusal(board, capsys)
    assert "otg_port" in err and "esp32p4" in err


def test_otg_on_a_p4_needs_the_key(capsys):
    board = _guition()
    del board["usb"]["otg_port"]
    err = _refusal(board, capsys)
    assert "usb.otg_port" in err and "mode: otg" in err


@pytest.mark.parametrize("change, named", [
    ({"speed": "high"}, "speed"),
    ({"phy": 1}, "phy"),
    ({"phy": True}, "phy"),
    ({"phy": "0"}, "phy"),
])
def test_any_value_but_the_full_speed_port_on_phy_0_is_refused(change, named, capsys):
    board = _guition()
    board["usb"]["otg_port"].update(change)
    err = _refusal(board, capsys)
    assert f"otg_port.{named}" in err


def test_a_missing_or_extra_member_is_refused(capsys):
    board = _guition()
    board["usb"]["otg_port"]["lanes"] = 2
    assert "otg_port" in _refusal(board, capsys)
    board = _guition()
    del board["usb"]["otg_port"]["phy"]
    assert "otg_port" in _refusal(board, capsys)


@pytest.mark.parametrize("pin", (24, 25))
def test_another_section_claiming_the_phy_pins_is_refused(pin, capsys):
    board = _guition()
    board["uart"] = [{"id": 2, "tx_pin": pin, "rx_pin": 2}]
    err = _refusal(board, capsys)
    assert f"GPIO{pin}" in err and "otg_port" in err


def test_otg_port_needs_mode_otg(capsys):
    board = _guition()
    board["usb"]["mode"] = "jtag"
    err = _refusal(board, capsys)
    assert "usb.mode: otg" in err


def _base_tools(tmp_path):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), "archive", BASE, "tools", "sdk/ui/include", "lib/ledfx"],
                          capture_output=True, check=True)
    with tarfile.open(fileobj=io.BytesIO(proc.stdout)) as tar:
        tar.extractall(tmp_path, filter="data")
    return tmp_path / "tools" / "duneos-bspgen.py"


@pytest.mark.parametrize("cdc", [None, {"enabled": False}])
def test_otg_port_needs_the_cdc_shell(cdc, capsys):
    board = _guition()
    board["usb"]["cdc"] = cdc
    assert "usb.cdc.enabled" in _refusal(board, capsys)


def _undated(path: Path) -> list[bytes]:
    """The file without its generation time: the two generators run a second apart."""
    lines = without_esp_eth(path.read_text(encoding="utf-8")).encode().splitlines()
    kept = [line for line in lines if not re.search(rb"\d{4}-\d\d-\d\d[ T]\d\d:\d\d", line)]
    assert len(lines) - len(kept) <= 1, "more than one dated line"
    return kept


def _as_the_base(lines: list[bytes]) -> list[bytes]:
    """Without what is newer than the base generator: the ADC channels (test_bspgen_iio.py), the
    partition list, and a UART's name in /dev."""
    text = MTD_PARTS.sub(b"", b"\n".join(lines)).replace(b'"ttyS1,i2c-0"', b'"uart1,i2c-0"')
    text = re.sub(rb"/\* -+ ADC channels under /sys/bus/iio -+ \*/\n.*?\n\n", b"", text, flags=re.S)
    return text.replace(b"CONFIG_DUNEOS_DRV_IIO_ADC=y\n\n", b"").split(b"\n")


def _without_esp_tinyusb(lines: list[bytes]) -> list[bytes]:
    """The base generator also configured esp_tinyusb and ESP-IDF's FatFs, components no kernel
    builds any more."""
    lines = [line for line in lines
             if not line.startswith((b"CONFIG_FATFS_", b"# Keeps FatFs buffers in PSRAM"))]
    return [line.replace(b"TinyUSB \xe2\x80\x94 esp_tinyusb managed component", b"TinyUSB") for line in lines
            if not line.startswith(b"CONFIG_TINYUSB_")]


def _without_enterprise(lines: list[bytes]) -> list[bytes]:
    """The kernel's WiFi supplicant has no WPA-Enterprise since the base generator: sdkconfig.defaults says it for a
    chip with a radio, this line for the remote radio of an ESP32-P4 (test_idf_611_toolchain.py tests it)."""
    return [line for line in lines if line != b"# CONFIG_WIFI_RMT_ENTERPRISE_SUPPORT is not set"]


def test_every_other_boards_generated_files_are_byte_identical_to_the_base(tmp_path):
    base_bspgen = _base_tools(tmp_path / "base")
    checked = 0
    for yaml_path in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        name = yaml_path.parent.name
        if name == GUITION or name in ARM_BOARDS:
            continue
        if name == "lilygo-t-watch-2020-v1":
            continue  # newer than the base, which refuses `pmic:` and `touch:`
        now, then = tmp_path / "now" / name, tmp_path / "then" / name
        # wake_pin is a key newer than the base generator, which refuses it; what it emits is
        # tested in test_bspgen_power.py.
        source = tmp_path / "boards" / name / "board.yaml"
        source.parent.mkdir(parents=True)
        source.write_bytes(re.sub(rb"^[ \t]+wake_pin:\n(?:[ \t]+(?:pin|active_low):.*\n)+", b"",
                                  without_speed_keys(yaml_path.read_bytes()), flags=re.M))
        for gen, dest in ((REPO_ROOT / "tools" / "duneos-bspgen.py", now), (base_bspgen, then)):
            dest.mkdir(parents=True)
            subprocess.run([sys.executable, str(gen), str(source), "--out",
                            str(dest / "board_config.h")], check=True, capture_output=True)
        for fname in GENERATED:
            a, b = now / fname, then / fname
            assert a.exists() == b.exists(), (name, fname)
            if a.exists():
                assert _without_enterprise(_as_the_base(_undated(a))) == _without_esp_tinyusb(_undated(b)), (name, fname)
        checked += 1
    assert checked >= 8
