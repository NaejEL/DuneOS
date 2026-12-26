"""PORT-P4-10: a board's `companions:` declaration, what bspgen emits for it and refuses.

Generated into tmp_path (`regenerated_root`, LEG-38: no gitignored file is read).
"""

import copy
import importlib.util
import sys
from pathlib import Path

import pytest
import yaml
import sys as _sys, pathlib as _pl
_sys.path.insert(0, str(_pl.Path(__file__).parent))
from arm_boards import ARM_BOARDS  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[3]
GUITION = "guition-jc4880p443c"


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_companions", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

sys.path.insert(0, str(REPO_ROOT / "tools"))
try:
    from dbt import board_facts, boardgen
finally:
    sys.path.remove(str(REPO_ROOT / "tools"))


def _guition():
    return yaml.safe_load((REPO_ROOT / "boards" / GUITION / "board.yaml").read_text())["board"]


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def here_board():
    return _guition()


def test_guition_declares_the_c6_and_emits_it(regenerated_root):
    text = (regenerated_root / "boards" / GUITION / "board_config.h").read_text()
    d = _defines(text)
    assert d["DUNEOS_HAS_COMPANIONS"] == "1"
    assert d["DUNEOS_COMPANION_COUNT"] == "1"
    assert d["DUNEOS_COMPANION0_ID"] == '"c6"'
    assert d["DUNEOS_COMPANION0_CHIP"] == '"esp32c6"'
    assert d["DUNEOS_COMPANION0_BACKEND"] == '"esp_hosted_ota"'
    assert d["DUNEOS_COMPANION0_IMAGE"] == '"esp_hosted_slave_c6_sdio"'
    assert d["DUNEOS_COMPANION0_VERSION"] == '"2.11.7"'
    assert d["DUNEOS_COMPANION0_RECOVERY"] == "1"   # COMPANION_RECOVERY_PHYSICAL
    assert int(d["DUNEOS_COMPANION0_MAX_SIZE"]) == 1966080
    frag = (regenerated_root / "boards" / GUITION / "sdkconfig.board").read_text()
    assert "CONFIG_DUNEOS_DRV_COMPANION=y" in frag


def test_no_other_board_emits_a_companion(regenerated_root):
    for board in sorted((regenerated_root / "boards").iterdir()):
        if board.name == GUITION:
            continue
        assert "COMPANION" not in (board / "board_config.h").read_text(), board.name
        if board.name not in ARM_BOARDS:
            assert "DRV_COMPANION" not in (board / "sdkconfig.board").read_text(), board.name


def test_the_app_header_carries_the_companion_only_when_declared():
    here = boardgen.generate(_guition(), GUITION, [])
    assert '#define DUNEOS_COMPANION0_VERSION   "2.11.7"' in here
    assert "DUNEOS_HAS_COMPANIONS" in here
    cardputer = yaml.safe_load(
        (REPO_ROOT / "boards" / "m5stack-cardputer" / "board.yaml").read_text())
    assert "COMPANION" not in boardgen.generate(cardputer, "m5stack-cardputer", [])
    assert "COMPANION" in boardgen.generate({"board": here_board()}, GUITION, [])


def _refused(board, capsys, tmp_path):
    with pytest.raises(SystemExit):
        BSPGEN.validate(board, tmp_path / "board.yaml")
    return capsys.readouterr().err


def _mutate(path, value):
    board = copy.deepcopy(_guition())
    entry = board["companions"][0]
    if value is _DELETE:
        del entry[path]
    else:
        entry[path] = value
    return board


_DELETE = object()


@pytest.mark.parametrize("key,value,needle", [
    ("bogus", 1, "bogus"),
    ("id", "C 6", "id"),
    ("role", "gps", "role"),
    ("transport", "uart9", "transport"),
    ("chip", "esp32s3", "chip"),
    ("update", "tftp", "update"),
    ("image", "no_such_image", "firmware/catalogue.yaml"),
    ("image", "stm32wb_ble_stack", "planned"),
    ("version", "2.11.8", "2.11.8"),
    ("max_size", -4, "max_size"),
    ("max_size", "big", "max_size"),
])
def test_bspgen_refuses_a_bad_companion_naming_the_key(key, value, needle, tmp_path, capsys):
    err = _refused(_mutate(key, value), capsys, tmp_path)
    assert needle in err


@pytest.mark.parametrize("key", ["id", "chip", "role", "transport", "update", "image", "version"])
def test_a_missing_key_is_named(key, tmp_path, capsys):
    assert key in _refused(_mutate(key, _DELETE), capsys, tmp_path)


def test_hosted_wifi_without_a_companion_entry_is_refused(tmp_path, capsys):
    board = copy.deepcopy(_guition())
    del board["companions"]
    assert "companions" in _refused(board, capsys, tmp_path)


def test_a_second_companion_on_the_same_link_is_refused(tmp_path, capsys):
    board = copy.deepcopy(_guition())
    board["companions"].append(dict(board["companions"][0], id="c6b"))
    assert "one companion per transport" in _refused(board, capsys, tmp_path)


def test_a_duplicate_id_is_refused(tmp_path, capsys):
    board = copy.deepcopy(_guition())
    board["companions"].append(dict(board["companions"][0]))
    assert "c6" in _refused(board, capsys, tmp_path)


def test_the_board_facts_know_the_companions():
    board = _guition()
    assert board_facts.has_companions(board)
    assert [c["id"] for c in board_facts.companions(board)] == ["c6"]
    assert not board_facts.has_companions({"name": "x"})


def test_a_board_that_carries_a_firmware_image_gets_a_larger_sysbin():
    table = BSPGEN.generate_partitions(_guition())
    assert "sysbin,   data, spiffs,   0x190000,  0x300000" in table
    assert "userdata, data, spiffs,   0x490000,  0xb70000" in table
    plain = copy.deepcopy(_guition())
    del plain["sysbin_size_kb"]
    assert "0x190000,  0x100000" in BSPGEN.generate_partitions(plain)


@pytest.mark.parametrize("value", [512, 1026, "3M", True, 15 * 1024])
def test_a_bad_sysbin_size_is_refused(value, capsys):
    board = copy.deepcopy(_guition())
    board["sysbin_size_kb"] = value
    with pytest.raises(SystemExit):
        BSPGEN.generate_partitions(board)
    assert "sysbin_size_kb" in capsys.readouterr().err
