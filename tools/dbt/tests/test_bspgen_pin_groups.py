"""PINMUX-01 AC1-AC4, AC6, AC17 — `pin_groups:` and `pin_group:` in bspgen, boardgen and
board_facts, what the CardPuter declares, and the board script.

Every board is a dict or a file written under tmp_path, and bspgen's output is regenerated
into tmp_path: no gitignored file is read (LEG-38).
"""

import importlib.util
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, boardgen  # noqa: E402
from dbt.tests.bspgen_stamp import masked_output  # noqa: E402
import sys as _sys, pathlib as _pl
_sys.path.insert(0, str(_pl.Path(__file__).parent))
from arm_boards import ARM_BOARDS  # noqa: E402

BSPGEN_PATH = REPO_ROOT / "tools" / "duneos-bspgen.py"
BASE_COMMIT = "6d6dd330f49396aa3d7e8a0499a6620aab17e308"
# board: keys added after BASE_COMMIT, with the block each one emits: the base generator never
# sees them, and their block is dropped before the comparison.
POST_BASE_KEYS = {
    "flash_mode": r"# Quad flash: no octal flash driver\n# CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP is not set\n\n",
    "exec_keep_bytes": r"# [^\n]*\(board\.yaml exec_keep_bytes\)\nCONFIG_DUNEOS_EXEC_KEEP_BYTES=\d+\n\n",
    "wifi_static_rx_buffers":
        r"# [^\n]*\(board\.yaml wifi_static_rx_buffers\)\nCONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=\d+\n\n",
    "wifi_min_largest_block": r"/\* The measured largest-block floor [^\n]*\*/\n#define DUNEOS_WIFI_MIN_LARGEST_BLOCK[^\n]*\n\n",
}
POST_BASE_KEYS |= {key: rf"# {key}: [^\n]*\nCONFIG_[A-Z0-9_]+=y\n\n" for key in board_facts.SPEED_CHOICES}
WAKE_PIN_BLOCK = r"/\* -+ Deep-sleep wake pin -+ \*/\n(?:#define DUNEOS_POWER_WAKE[^\n]*\n)+\n"
YAML = Path("board.yaml")


def _load_bspgen():
    spec = importlib.util.spec_from_file_location("duneos_bspgen_pin_groups", BSPGEN_PATH)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()


def _board(**extra):
    board = {
        "name": "grovetest",
        "cpu": "esp32s3",
        "flash_size_mb": 8,
        "pin_groups": {"grove": {"idle_pull": "none"}},
        "uart": [{"id": 1, "tx_pin": 2, "rx_pin": 1, "default_baud": 256000,
                  "pin_group": "grove"}],
        "i2c": [{"id": 0, "sda_pin": 2, "scl_pin": 1, "freq_hz": 400000,
                 "pin_group": "grove"}],
    }
    board.update(extra)
    return board


def _refused(board, capsys):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate(board, YAML)
    assert exc.value.code not in (0, None)
    return capsys.readouterr().err


def _run_bspgen(tool, yml, out):
    return subprocess.run([sys.executable, str(tool), str(yml), "--out", str(out / "board_config.h")],
                          capture_output=True, text=True)


def _defines(text):
    found = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            found[parts[1]] = parts[2].strip()
    return found


def test_bspgen_accepts_a_group_and_describes_it(tmp_path):
    yml = tmp_path / "board.yaml"
    yml.write_text(yaml.safe_dump({"board": _board()}), encoding="utf-8")
    out = tmp_path / "out"
    done = _run_bspgen(BSPGEN_PATH, yml, out)
    assert done.returncode == 0, done.stderr

    header = (out / "board_config.h").read_text(encoding="utf-8")
    defines = _defines(header)
    assert defines["DUNEOS_UART1_TX_PIN"] == "2"
    assert defines["DUNEOS_I2C0_SDA_PIN"] == "2"
    assert defines["DUNEOS_UART1_SHARED_ID"] == "0"
    assert defines["DUNEOS_I2C0_SHARED_ID"] == "0"
    assert defines["DUNEOS_SHARED_COUNT"] == "1"
    assert '{ "grove", "uart1,i2c-0", 0, 2, (const int8_t[]){ 2, 1 } }' in header
    assert "CONFIG_DUNEOS_DRV_I2C=y" in (out / "sdkconfig.board").read_text(encoding="utf-8")


def test_idle_pull_is_emitted_as_its_index():
    for pull, index in (("up", 1), ("down", 2), ("none", 0)):
        board = _board(pin_groups={"grove": {"idle_pull": pull}})
        assert '{ "grove", "uart1,i2c-0", %d, 2,' % index in BSPGEN.generate(board)
    board = _board(pin_groups={"grove": None})
    BSPGEN.validate(board, YAML)
    assert '{ "grove", "uart1,i2c-0", 0, 2,' in BSPGEN.generate(board)


def test_a_board_without_groups_emits_none_of_it():
    board = {"name": "plain", "cpu": "esp32s3", "flash_size_mb": 8,
             "uart": [{"id": 1, "tx_pin": 2, "rx_pin": 1}],
             "i2c": [{"id": 0, "sda_pin": 8, "scl_pin": 9}]}
    BSPGEN.validate(board, YAML)
    assert not re.search(r"DUNEOS_SHARED_|_SHARED_ID", BSPGEN.generate(board))


def test_refuses_the_same_pins_for_uart_and_i2c_without_a_group(capsys):
    board = _board()
    del board["pin_groups"]
    del board["uart"][0]["pin_group"]
    del board["i2c"][0]["pin_group"]
    err = _refused(board, capsys)
    assert "GPIO1" in err and "uart[0]" in err and "i2c[0]" in err


def test_refuses_a_pin_shared_with_a_member_of_another_group(capsys):
    board = _board(pin_groups={"grove": {}, "other": {}})
    board["i2c"][0]["pin_group"] = "other"
    err = _refused(board, capsys)
    assert "GPIO1" in err and "uart[0]" in err and "i2c[0]" in err


def test_refuses_an_undeclared_group(capsys):
    board = _board()
    board["uart"][0]["pin_group"] = "nowhere"
    err = _refused(board, capsys)
    assert "nowhere" in err and "uart[0]" in err


def test_refuses_a_group_with_one_member(capsys):
    board = _board()
    del board["i2c"]
    err = _refused(board, capsys)
    assert "grove" in err and "1 member" in err


def test_refuses_a_group_pin_claimed_outside_the_group(capsys):
    board = _board()
    board["ir"] = {"rx_pin": 1}
    err = _refused(board, capsys)
    assert "GPIO1" in err and "ir.rx_pin" in err and "outside the group" in err


def test_refuses_a_group_pin_claimed_by_a_non_member_uart(capsys):
    board = _board()
    board["uart"].append({"id": 2, "tx_pin": 2, "rx_pin": 3})
    err = _refused(board, capsys)
    assert "GPIO2" in err and "uart[0]" in err and "uart[1]" in err


def test_refuses_pin_group_on_another_section(capsys):
    board = _board()
    board["spi"] = [{"id": 2, "mosi_pin": 11, "miso_pin": 13, "clk_pin": 12, "pin_group": "grove"}]
    err = _refused(board, capsys)
    assert "spi[0].pin_group" in err

    board = _board()
    board["ir"] = {"rx_pin": 20, "pin_group": "grove"}
    assert "ir.pin_group" in _refused(board, capsys)


def test_refuses_pin_group_on_the_console_uart(capsys):
    board = _board()
    board["uart"].append({"id": 0, "tx_pin": 43, "rx_pin": 44, "pin_group": "grove"})
    err = _refused(board, capsys)
    assert "console" in err and "uart[1]" in err


def test_refuses_pin_group_on_an_i2c_bus_a_kernel_consumer_uses(capsys):
    board = _board()
    board["audio"] = {
        "speaker": {"type": "i2s", "bclk_pin": 41, "ws_pin": 43, "dout_pin": 42,
                    "mclk_pin": 40, "pa_pin": 15},
        "mic": {"type": "codec", "din_pin": 44},
        "codec": {"chip": "es8311", "i2c_id": 0, "addr": 0x18},
    }
    assert "audio.codec" in _refused(board, capsys)

    board = _board()
    board["gpio_expanders"] = [{"type": "pcf8574", "i2c_addr": 0x20, "i2c_id": 0}]
    assert "gpio_expanders[0]" in _refused(board, capsys)


def test_refuses_an_idle_pull_outside_the_set(capsys):
    board = _board(pin_groups={"grove": {"idle_pull": "float"}})
    err = _refused(board, capsys)
    assert "idle_pull" in err and "float" in err


def test_refuses_unknown_group_properties_and_names(capsys):
    assert "idle_pul" in _refused(_board(pin_groups={"grove": {"idle_pul": "up"}}), capsys)
    assert "Grove" in _refused(_board(pin_groups={"Grove": {}}), capsys)


# --- AC3 ---------------------------------------------------------------------

def _tracked_board_files():
    names = subprocess.run(["git", "ls-files", "--", "boards"], cwd=REPO_ROOT, check=True,
                           capture_output=True, text=True).stdout.split()
    return sorted(n for n in names if re.fullmatch(r"boards/[^/]+/board\.yaml", n))


def _index_bytes(rel):
    return subprocess.run(["git", "show", f":{rel}"], cwd=REPO_ROOT, check=True,
                          capture_output=True).stdout


def _base_tools(tmp_path):
    has = subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "-e", f"{BASE_COMMIT}^{{commit}}"],
                         capture_output=True).returncode == 0
    if not has:
        return None
    dest = tmp_path / "base"
    dest.mkdir()
    tar = subprocess.run(["git", "-C", str(REPO_ROOT), "archive", BASE_COMMIT,
                          "tools/duneos-bspgen.py", "tools/dbt", "firmware", "NOTICE", "sdk", "lib"],
                         capture_output=True)
    assert tar.returncode == 0, tar.stderr
    unpack = subprocess.run(["tar", "-x", "-C", str(dest)], input=tar.stdout, capture_output=True)
    assert unpack.returncode == 0, unpack.stderr
    return dest / "tools" / "duneos-bspgen.py"


# INPUT-ISR-01 moved the GPIO buttons into the kernel's board_config.h; the generators before it emitted only the presence flag.
_KERNEL_BUTTONS = re.compile(r"/\* -+ GPIO buttons \(interrupt-driven, kernel-side\) -+ \*/\n.*?\n\n", re.S)


def _without_kernel_buttons(text: str) -> str:
    return _KERNEL_BUTTONS.sub("#define DUNEOS_HAVE_BTN_GPIO                     1\n\n", text)


def test_every_board_but_the_cardputer_is_byte_identical_to_the_base_generator(tmp_path):
    boards = {}
    for rel in _tracked_board_files():
        name = Path(rel).parent.name
        if name in ARM_BOARDS:
            continue  # an Arm chip: the base generator does not know it
        dest = tmp_path / "boards" / name
        dest.mkdir(parents=True)
        (dest / "board.yaml").write_bytes(_index_bytes(rel))
        boards[name] = dest / "board.yaml"

    base_tool = _base_tools(tmp_path)
    assert base_tool is not None, f"base commit {BASE_COMMIT} is absent: fetch full history"
    compared = 0
    refused_by_base = []
    for name, yml in sorted(boards.items()):
        now = tmp_path / "now" / name
        now.mkdir(parents=True)
        done = _run_bspgen(BSPGEN_PATH, yml, now)
        assert done.returncode == 0, (name, done.stderr)

        grouped = "pin_groups" in yml.read_text(encoding="utf-8")
        assert grouped == (name == "m5stack-cardputer"), name
        if grouped:
            continue
        if name == "lilygo-t-watch-2020-v1":
            continue  # newer than the base, which refuses `pmic:` and `touch:`
        if name == "guition-jc4880p443c":
            continue  # the Guition's usb section is the intended change of PORT-P4-11 (test_bspgen_usb_otg_port.py)
        header = (now / "board_config.h").read_text(encoding="utf-8")
        assert not re.search(r"DUNEOS_SHARED_|_SHARED_ID", header), name

        before = tmp_path / "before" / name
        before.mkdir(parents=True)
        data = yaml.safe_load(yml.read_text(encoding="utf-8"))
        late = [k for k in POST_BASE_KEYS if k in data.get("board", {})]
        wake = "wake_pin" in data.get("board", {}).get("power", {})
        base_yml = yml
        if late or wake:
            base_yml = tmp_path / "before-yaml" / name / "board.yaml"
            base_yml.parent.mkdir(parents=True)
            data["board"] = {k: v for k, v in data["board"].items() if k not in late}
            if wake:
                del data["board"]["power"]["wake_pin"]
            base_yml.write_text(yaml.safe_dump(data, sort_keys=False), encoding="utf-8")
        refused = _run_bspgen(base_tool, base_yml, before)
        if refused.returncode != 0:
            refused_by_base.append((name, refused.stderr[-300:]))
            continue
        for fname in ("board_config.h", "sdkconfig.board"):
            got = masked_output(fname, (now / fname).read_text(encoding="utf-8"))
            for k in late:
                got = re.sub(POST_BASE_KEYS[k], "", got)
            if wake:
                got = re.sub(WAKE_PIN_BLOCK, "", got)
            assert _without_kernel_buttons(got) == masked_output(fname, (before / fname).read_text(encoding="utf-8")), (name, fname)
        compared += 1
    assert "m5stack-cardputer" in boards
    assert not refused_by_base, refused_by_base
    assert compared == len(boards) - 3, (compared, sorted(boards))


def test_the_boards_that_share_pins_between_sections_are_not_refused(regenerated_root):
    for name, pins in (("lilygo-t-embed-cc1101", (9, 11, 15)), ("m5stack-core", (18, 23))):
        text = (regenerated_root / "boards" / name / "board_config.h").read_text(encoding="utf-8")
        assert not re.search(r"DUNEOS_SHARED_|_SHARED_ID", text)
        board = yaml.safe_load((REPO_ROOT / "boards" / name / "board.yaml").read_text(encoding="utf-8"))["board"]
        claimed = [pin for pin, _ in BSPGEN._declared_pins(board, "")]
        for pin in pins:
            assert claimed.count(pin) >= 2, (name, pin)


# --- AC4 ---------------------------------------------------------------------

def _cardputer():
    path = REPO_ROOT / "boards" / "m5stack-cardputer" / "board.yaml"
    return path, yaml.safe_load(path.read_text(encoding="utf-8"))["board"]


def test_the_cardputer_declares_the_grove_group():
    _, board = _cardputer()
    assert board["pin_groups"]["grove"] == {"idle_pull": "none"}
    uart = {u["id"]: u for u in board["uart"]}[1]
    assert (uart["tx_pin"], uart["rx_pin"], uart["default_baud"]) == (2, 1, 256000)
    assert uart["pin_group"] == "grove"
    i2c = {b["id"]: b for b in board["i2c"]}[0]
    assert (i2c["sda_pin"], i2c["scl_pin"], i2c["freq_hz"]) == (2, 1, 400000)
    assert i2c["pin_group"] == "grove"


def test_the_cardputer_comments_no_longer_call_the_bus_disabled():
    path, _ = _cardputer()
    text = path.read_text(encoding="utf-8").lower()
    assert "disabled" not in text
    assert "reserved for the radar" not in text
    assert "reassigned" not in text


def test_the_cardputer_group_reaches_the_kernel_header(tmp_path):
    path, board = _cardputer()
    header = BSPGEN.generate(board)
    defines = _defines(header)
    assert '{ "grove", "uart1,i2c-0", 0, 2, (const int8_t[]){ 2, 1 } }' in header
    assert defines["DUNEOS_UART1_SHARED_ID"] == defines["DUNEOS_I2C0_SHARED_ID"] == "0"
    BSPGEN.validate(board, path)


def test_board_facts_and_boardgen_accept_the_key():
    _, board = _cardputer()
    groups = board_facts.pin_groups(board)
    assert [g["name"] for g in groups] == ["grove"]
    assert [m["node"] for m in groups[0]["members"]] == ["uart1", "i2c-0"]
    assert groups[0]["pins"] == [2, 1]
    assert board_facts.pin_groups({"name": "x"}) == []

    text = boardgen.generate({"board": board}, "m5stack-cardputer", list(boardgen.CAPABILITY_TO_BLOCKS))
    assert '#define DUNEOS_I2C0_DEV' in text


# --- AC6 ---------------------------------------------------------------------

def test_a_function_outside_any_group_is_initialised_at_boot_as_before():
    kernel = REPO_ROOT / "kernel" / "duneos_kernel" / "src" / "drivers"
    uart = (kernel / "drv_uart.c").read_text(encoding="utf-8")
    assert re.search(r"#ifdef DUNEOS_UART1_SHARED_ID\s+\.open\s+= uart1_open,.*?#else\s+\.init\s+= uart1_init,",
                     uart, re.S)
    assert re.search(r"\.name\s+= \"uart0\",\s+\.init\s+= uart0_init,", uart)
    i2c = (kernel / "drv_i2c.c").read_text(encoding="utf-8")
    assert re.search(r"#ifndef DUNEOS_I2C0_SHARED_ID\s+i2c_bus_init\(\);\s+#endif\s+duneos_dev_register", i2c)
    pins = BSPGEN.generate({"name": "plain", "cpu": "esp32s3", "flash_size_mb": 8,
                            "uart": [{"id": 1, "tx_pin": 2, "rx_pin": 1}]})
    assert "DUNEOS_UART1_SHARED_ID" not in pins


# --- AC17 --------------------------------------------------------------------

def test_the_board_script_parses_and_covers_the_runs():
    script = REPO_ROOT / "tests" / "board" / "pinmux-01.yaml"
    doc = yaml.safe_load(script.read_text(encoding="utf-8"))
    assert doc
    text = script.read_text(encoding="utf-8")
    for needle in ("i2cdetect -y 0", "test_pinmux hold /dev/uart1", "test_pinmux open /dev/i2c-0",
                   "radar > /dev/null 2>&1 &", "i2cscope > /dev/null 2>&1 &", "test_pinmux logic 1 2",
                   "test_pinmux cycle 50", "killall test_pinmux"):
        assert needle in text, needle
