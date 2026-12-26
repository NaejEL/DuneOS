"""The M5Stack Core board (M5CORE-01): its facts, what the generators make of them, and
what they refuse.

board.yaml is read from the git index, so the check measures what is committed and not one
machine's working tree.
"""

import copy
import importlib.util
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen  # noqa: E402
import sys as _sys, pathlib as _pl
_sys.path.insert(0, str(_pl.Path(__file__).parent))
from arm_boards import ARM_BOARDS  # noqa: E402

BOARD_PATH = "boards/m5stack-core/board.yaml"

PIN_KEY = re.compile(r"^\s*(?:-\s*)?(\w*_pin|\w*_gpio|pin)\s*:\s*(-?\d+)\b")
SIZE_KEY = re.compile(r"^\s*(flash_size_mb|psram_size_mb|width|height|madctl)\s*:\s*\S")
ADDR_KEY = re.compile(r"^\s*(?:-\s*)?(gauge_addr|addr)\s*:\s*\S")
HOLD_KEY = re.compile(r"^\s*hold_low_pins\s*:")
SOURCE = re.compile(r"#\s*source:\s*\S")


def _git_show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode("utf-8")


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _uncited(lines):
    missing = []
    for i, line in enumerate(lines):
        if not (PIN_KEY.match(line) or SIZE_KEY.match(line) or ADDR_KEY.match(line)
                or HOLD_KEY.match(line)):
            continue
        same = SOURCE.search(line)
        above = i > 0 and SOURCE.search(lines[i - 1])
        if not (same or above):
            missing.append((i + 1, line.strip()))
    return missing


@pytest.fixture(scope="module")
def board_text():
    return _git_show(BOARD_PATH)


@pytest.fixture(scope="module")
def board(board_text):
    return yaml.safe_load(board_text)["board"]


def _board_yaml(name):
    with open(REPO_ROOT / "boards" / name / "board.yaml", encoding="utf-8") as f:
        return yaml.safe_load(f)["board"]


def _bspgen_refuses(board, capsys, *needles):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate(board, Path("boards/x/board.yaml"))
    assert exc.value.code not in (0, None)
    err = capsys.readouterr().err + str(exc.value.code)
    for needle in needles:
        assert needle in err, err


def _boardgen_refuses(board, capsys, *needles):
    with pytest.raises(SystemExit) as exc:
        boardgen.generate({"board": board}, board["name"], [])
    assert exc.value.code not in (0, None)
    err = capsys.readouterr().err + str(exc.value.code)
    for needle in needles:
        assert needle in err, err


def _mutated(**changes):
    b = copy.deepcopy(_board_yaml("m5stack-core"))
    b.update(changes)
    return b


# --- AC1 -------------------------------------------------------------------

def test_every_hardware_fact_of_the_core_names_a_source(board_text):
    assert _uncited(board_text.splitlines()) == []


def test_the_citation_checker_flags_an_uncited_fact_and_accepts_a_cited_one():
    assert _uncited(["  sda_pin: 21"]) == [(1, "sda_pin: 21")]
    assert _uncited(["  # source: bench 2026-12-19", "  sda_pin: 21"]) == []
    assert _uncited(["  hold_low_pins: [25]  # source: schematic"]) == []
    assert _uncited(["  hold_low_pins: [25]"]) != []
    assert _uncited(["  addr: 0x68"]) != []
    assert _uncited(["  # source:", "  madctl: 0x08"]) != []


def test_the_core_declares_the_facts_of_the_spec(board):
    assert (board["arch"], board["sdk"], board["cpu"]) == ("xtensa-esp32", "esp-idf", "esp32")
    assert (board["flash_size_mb"], board["psram_size_mb"]) == (16, 0)
    assert board["console"] == "uart"
    assert board["main_task_stack"] == 5120
    assert board["hold_low_pins"] == [25]
    assert board["uart"] == [{"id": 0, "tx_pin": 1, "rx_pin": 3, "default_baud": 115200}]
    assert board["spi"] == [{"id": 3, "mosi_pin": 23, "miso_pin": 19, "clk_pin": 18,
                             "cs_pin": 4, "role": "raw", "max_freq_hz": 40000000}]
    assert board["sd_card"]["spi_id"] == 3
    assert board["i2c"] == [{"id": 0, "sda_pin": 21, "scl_pin": 22, "freq_hz": 100000}]
    d = board["display"]
    assert (d["driver"], d["width"], d["height"], d["rotation"], d["madctl"]) == (
        "st7789", 320, 240, 0, 0x08)
    assert d["invert"] is False
    assert d["spi_host"] == "SPI3_HOST"
    assert (d["mosi_pin"], d["clk_pin"], d["cs_pin"], d["dc_pin"], d["rst_pin"],
            d["bl_pin"], d["freq_hz"]) == (23, 18, 14, 27, 33, 32, 40000000)
    assert [(b["pin"], b["active_low"], b["pull_up"], b["intent"], b["intent_long"],
             b["long_ms"]) for b in board["buttons"]] == [
        (39, True, False, "PREV", "BACK", 600),
        (38, True, False, "VALIDATE", "MENU", 600),
        (37, True, False, "NEXT", "BACK", 600),
    ]
    assert board["battery"] == {"type": "ip5306", "i2c_id": 0, "gauge_addr": 0x75}
    assert board["imu"] == {"type": "mpu9250", "i2c_id": 0, "addr": 0x68,
                            "axes": {"x": "+x", "y": "+y", "z": "+z"}}
    assert board["wifi"] is True
    for absent in ("recovery_pin", "power", "pwr_enable_pin"):
        assert absent not in board
    # NET-RAM-01 created the capacity file; the NET-RAM-03 board run of 2026-12-21 measured it.
    budget = yaml.safe_load(_git_show("boards/m5stack-core/ram_budget.yaml"))
    assert budget["psram"]["value"] == 0
    assert budget["internal_free_at_kernel_ready"]["value"] == 103236
    assert budget["wifi_baseline"]["internal_free"] == 78968


# --- AC2 -------------------------------------------------------------------

def test_bspgen_output_for_the_core(regenerated_root):
    out = regenerated_root / "boards" / "m5stack-core"
    header = (out / "board_config.h").read_text(encoding="utf-8")
    assert re.search(r"^#define DUNEOS_DISPLAY_SPI_HOST\s+2$", header, re.M)
    assert re.search(r"^#define DUNEOS_DISPLAY_INVERT\s+0$", header, re.M)
    assert re.search(r"^#define DUNEOS_DISPLAY_MADCTL\s+0x8$", header, re.M)
    assert re.search(r"^#define DUNEOS_BOARD_HOLD_LOW_PINS\s+\{ 25 \}$", header, re.M)
    keys = re.search(r"^#define DUNEOS_INPUT_KEYS_INIT\s+(.*)$", header, re.M).group(1)
    assert keys == ("{ { KEY_UP, INPUT_INTENT_PREV, INPUT_INTENT_BACK, 600 }, "
                    "{ KEY_ENTER, INPUT_INTENT_VALIDATE, INPUT_INTENT_MENU, 600 }, "
                    "{ KEY_DOWN, INPUT_INTENT_NEXT, INPUT_INTENT_BACK, 600 } }")
    assert "DUNEOS_IMU" not in header
    assert re.search(r"^#define DUNEOS_BTN_GPIO_PULLUP\s+\{ 0, 0, 0 \}$", header, re.M)
    sdkconfig = (out / "sdkconfig.board").read_text(encoding="utf-8")
    assert "CONFIG_DUNEOS_DRV_WIFI=y" in sdkconfig
    assert "CONFIG_SPIRAM=n" in sdkconfig
    assert (out / "idf_target.txt").read_text(encoding="utf-8").strip() == "esp32"


# --- AC3 -------------------------------------------------------------------

def _app_header(board_name, caps):
    return boardgen.generate({"board": _board_yaml(board_name)}, board_name, caps)


def test_boardgen_output_for_the_core():
    header = _app_header("m5stack-core", ["display", "input", "battery", "imu"])
    assert re.search(r"^#define DUNEOS_DISPLAY_INVERT\s+0$", header, re.M)
    assert re.search(r'^#define DUNEOS_BATTERY_DRIVER\s+"ip5306"$', header, re.M)
    assert re.search(r"^#define DUNEOS_BATTERY_GAUGE_ADDR\s+0x75$", header, re.M)
    assert re.search(r'^#define DUNEOS_IMU_DRIVER\s+"mpu9250"$', header, re.M)
    assert re.search(r'^#define DUNEOS_IMU_I2C_DEV\s+"/dev/i2c-0"$', header, re.M)
    assert re.search(r"^#define DUNEOS_IMU_ADDR\s+0x68$", header, re.M)


def test_the_imu_lines_follow_the_imu_capability():
    assert "DUNEOS_IMU_" not in _app_header("m5stack-core", ["battery"])
    assert "DUNEOS_IMU_DRIVER" in _app_header("m5stack-core", ["imu"])


# --- AC4: the other boards carry none of the new output --------------------

OTHER_BOARDS = sorted(p.parent.name for p in (REPO_ROOT / "boards").glob("*/board.yaml")
                      if p.parent.name != "m5stack-core" and p.parent.name not in ARM_BOARDS)


@pytest.mark.parametrize("name", OTHER_BOARDS)
def test_another_board_gets_none_of_the_new_keys_or_macros(name, regenerated_root):
    board = _board_yaml(name)
    assert "hold_low_pins" not in board and "imu" not in board
    assert all(b.get("pull_up", True) is True for b in board.get("buttons") or [])
    assert "invert" not in (board.get("display") or {})

    header = (regenerated_root / "boards" / name / "board_config.h").read_text(encoding="utf-8")
    assert "HOLD_LOW" not in header
    assert "DUNEOS_IMU" not in header
    assert "DUNEOS_BTN_GPIO_PULLUP" not in header
    for line in re.findall(r"^#define DUNEOS_DISPLAY_INVERT\s+(\S+)$", header, re.M):
        assert line == "1"

    for fname in ("sdkconfig.board", "partitions.csv", "idf_target.txt"):
        text = (regenerated_root / "boards" / name / fname).read_text(encoding="utf-8")
        for marker in ("m5stack-core", "HOLD_LOW", "IMU", "MPU9250", "IP5306", "ILI9342"):
            assert marker not in text, f"{name}/{fname} carries {marker}"

    app = _app_header(name, [])
    assert "DUNEOS_BTN_GPIO_PULLUP" not in app
    assert "DUNEOS_IMU_" not in app
    for line in re.findall(r"^#define DUNEOS_DISPLAY_INVERT\s+(\S+)$", app, re.M):
        assert line == "1"


# --- AC5: refusals ---------------------------------------------------------

@pytest.mark.parametrize("value", [1, "no", "yes"])
def test_display_invert_must_be_a_bool(value, capsys):
    b = _mutated()
    b["display"]["invert"] = value
    _bspgen_refuses(b, capsys, "display.invert")
    _boardgen_refuses(b, capsys, "display.invert")


def test_display_invert_must_be_a_bool_on_a_psram_board_too(capsys):
    b = _mutated(psram_size_mb=8)
    b["display"]["invert"] = "yes"
    _boardgen_refuses(b, capsys, "display.invert")


def test_invert_is_refused_on_a_mipi_dsi_display(capsys):
    b = _board_yaml("guition-jc4880p443c")
    b["display"]["invert"] = False
    _bspgen_refuses(b, capsys, "display.invert")
    _boardgen_refuses(b, capsys, "display.invert")


@pytest.mark.parametrize("value", [25, [], [True], [25, 25], [14]])
def test_hold_low_pins_refuses_a_bad_list_or_a_claimed_pin(value, capsys):
    _bspgen_refuses(_mutated(hold_low_pins=value), capsys, "hold_low_pins")


def test_a_claimed_pin_names_its_owner(capsys):
    _bspgen_refuses(_mutated(hold_low_pins=[14]), capsys, "hold_low_pins", "display.cs_pin")


@pytest.mark.parametrize("pin,why", [(6, "flash"), (0, "strapping"), (12, "strapping"),
                                     (34, "output"), (40, "output")])
def test_hold_low_pins_refuses_an_unusable_esp32_pin(pin, why, capsys):
    _bspgen_refuses(_mutated(hold_low_pins=[pin]), capsys, "hold_low_pins", why)


def test_hold_low_pins_is_refused_on_another_cpu(capsys):
    b = {"name": "t", "cpu": "esp32s3", "hold_low_pins": [25]}
    _bspgen_refuses(b, capsys, "hold_low_pins")


def test_a_button_pull_up_must_be_a_bool(capsys):
    b = _mutated()
    b["buttons"][0]["pull_up"] = "no"
    with pytest.raises(SystemExit):
        BSPGEN.generate_input_topology(b)
    assert "pull_up" in capsys.readouterr().err


@pytest.mark.parametrize("change,needle", [
    ({"colour": 1}, "imu.colour"),
    ({"type": None}, "imu.type"),
    ({"type": "foo"}, "imu.type"),
    ({"i2c_id": 5}, "imu.i2c_id"),
    ({"addr": 0x80}, "imu.addr"),
])
def test_imu_refuses_what_it_cannot_honour(change, needle, capsys):
    b = _mutated()
    if change.get("type", "") is None:
        del b["imu"]["type"]
    else:
        b["imu"].update(change)
    _bspgen_refuses(b, capsys, needle)
    _boardgen_refuses(b, capsys, needle)


# --- AC16: the headless script ---------------------------------------------

def test_the_headless_script_is_three_boots_and_never_touches_gpio25(tmp_path):
    from dbt import shell

    copy = tmp_path / "m5core-01.yaml"
    copy.write_text(_git_show("tests/board/m5core-01.yaml"), encoding="utf-8")
    steps = shell.parse_script(copy)

    assert steps[0]["kind"] == "wait_prompt"
    assert [s["kind"] for s in steps].count("reboot") == 2
    klogs = [s for s in steps if s["kind"] == "klog"]
    assert len(klogs) == 3
    assert all(k["alerts"] == "none" and k["this_boot"] for k in klogs)
    commands = [s["command"] for s in steps if s["kind"] == "run"]
    for needed in ("ps", "i2cdetect -y 0", "cat /sys/class/power_supply/battery/capacity", "cat /proc/meminfo"):
        assert commands.count(needed) == 3, needed
    assert not [c for c in commands if c.split()[0].startswith("gpio")]
