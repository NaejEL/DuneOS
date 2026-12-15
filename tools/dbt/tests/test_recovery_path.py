"""BRICK-01 — a profile must leave a TinyUSB board a software path to ROM
download mode, and `system build` / `system flash` refuse one that does not.

Every board and profile is constructed under tmp_path.
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, flashimg, system  # noqa: E402

OTG_CDC = "board:\n  usb:\n    mode: otg\n    cdc:\n      enabled: true\n"
OTG_NO_CDC = "board:\n  usb:\n    mode: otg\n"
LEGACY_DEVICE = "board:\n  usb:\n    mode: device\n    cdc:\n      enabled: true\n"
JTAG_CONSOLE = "board:\n  console: usb_jtag\n"
UART_CONSOLE = "board:\n  console: uart\n"
NO_USB = "board:\n  name: plain\n"

SHELL = {"path": "/bin/usb_shell.dap", "restart": "always"}


class _Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


def _board(monkeypatch, tmp_path: Path, yaml_text: str, name: str = "tb") -> str:
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    d = tmp_path / "boards" / name
    d.mkdir(parents=True)
    d.joinpath("board.yaml").write_text(yaml_text)
    return name


def _profile(board: str, init_flash=None, apps_flash=None) -> dict:
    return {"name": "p-under-test", "board": board,
            "apps_flash": (["usb_shell", "reboot", *system.PROCESS_TOOLS]
                           if apps_flash is None else apps_flash),
            "init_flash": [SHELL] if init_flash is None else init_flash}


def _check_env(monkeypatch, tmp_path):
    monkeypatch.setattr(system, "_read_sdkconfig", lambda board: [])
    apps = {n: tmp_path for n in ("usb_shell", "reboot", "jtag_shell",
                                  *system.PROCESS_TOOLS)}
    monkeypatch.setattr(system, "_app_map", lambda: apps)
    monkeypatch.setattr(system, "load_manifest", lambda p: {"permissions": 0})
    monkeypatch.setattr(system, "validate_manifest", lambda m: None)
    monkeypatch.setattr(system, "check_app", lambda *a: [])


def test_the_complete_otg_profile_passes(monkeypatch, tmp_path, capsys):
    board = _board(monkeypatch, tmp_path, OTG_CDC)
    _check_env(monkeypatch, tmp_path)
    assert system.check_profile(_profile(board)) == 0


def test_the_legacy_device_spelling_is_treated_as_otg(monkeypatch, tmp_path):
    board = _board(monkeypatch, tmp_path, LEGACY_DEVICE)
    assert system.recovery_path_error(_profile(board, init_flash=[])) is not None


def test_no_usb_shell_in_init_flash_is_refused_with_the_fix(monkeypatch, tmp_path, capsys):
    board = _board(monkeypatch, tmp_path, OTG_CDC)
    _check_env(monkeypatch, tmp_path)
    assert system.check_profile(_profile(board, init_flash=[])) == 1
    out = capsys.readouterr().out
    for word in ("p-under-test", board, "usb_shell", "init_flash", "reboot download"):
        assert word in out, word
    assert "no software path to ROM download mode" in out


def test_usb_shell_that_does_not_restart_is_refused(monkeypatch, tmp_path):
    board = _board(monkeypatch, tmp_path, OTG_CDC)
    _check_env(monkeypatch, tmp_path)
    no_restart = [{"path": "/bin/usb_shell.dap", "restart": False}]
    assert system.check_profile(_profile(board, init_flash=no_restart)) == 1


def test_missing_reboot_in_apps_flash_is_refused(monkeypatch, tmp_path, capsys):
    board = _board(monkeypatch, tmp_path, OTG_CDC)
    _check_env(monkeypatch, tmp_path)
    assert system.check_profile(_profile(board, apps_flash=["usb_shell"])) == 1
    assert "reboot" in capsys.readouterr().out


@pytest.mark.parametrize("yaml_text,shell", [
    (JTAG_CONSOLE, "jtag_shell"), (UART_CONSOLE, "usb_shell"), (NO_USB, "usb_shell")])
def test_boards_with_a_hardware_path_pass_with_an_empty_init(
        monkeypatch, tmp_path, yaml_text, shell):
    board = _board(monkeypatch, tmp_path, yaml_text)
    profile = _profile(board, init_flash=[], apps_flash=[])
    assert system.recovery_path_error(profile) is None


def test_usb_jtag_board_passes_check_profile_with_an_empty_init(monkeypatch, tmp_path):
    board = _board(monkeypatch, tmp_path, JTAG_CONSOLE)
    _check_env(monkeypatch, tmp_path)
    assert system.check_profile(_profile(board, init_flash=[], apps_flash=[])) == 0


def test_tinyusb_without_cdc_is_refused(monkeypatch, tmp_path, capsys):
    board = _board(monkeypatch, tmp_path, OTG_NO_CDC)
    _check_env(monkeypatch, tmp_path)
    assert system.check_profile(_profile(board)) == 1
    assert "usb.cdc" in capsys.readouterr().out


@pytest.mark.parametrize("verb", ["cmd_system_build", "cmd_system_flash"])
def test_system_build_and_flash_refuse_before_doing_anything(
        verb, monkeypatch, tmp_path):
    board = _board(monkeypatch, tmp_path, OTG_CDC)
    profile = _profile(board, init_flash=[])

    def reached(*a, **kw):
        raise AssertionError("the recovery rule must refuse before this runs")

    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", profile))
    monkeypatch.setattr(system, "build_profile", reached)
    monkeypatch.setattr(flashimg, "cmd_flashimg", reached)
    monkeypatch.setattr(cli, "get_board_plugin", reached)
    with pytest.raises(SystemExit) as exc:
        getattr(cli, verb)(_Args(profile="p", board=None, no_build=False))
    assert exc.value.code not in (0, None)
    assert "reboot download" in str(exc.value.code)


def test_every_tracked_tinyusb_profile_satisfies_the_rule():
    import yaml
    for path in sorted((REPO_ROOT / "profiles").glob("*/profile.yaml")):
        profile = yaml.safe_load(path.read_text(encoding="utf-8"))
        board_cfg = yaml.safe_load(
            (REPO_ROOT / "boards" / profile["board"] / "board.yaml")
            .read_text(encoding="utf-8"))
        assert system.recovery_path_error(profile, board_cfg) is None, path.parent.name
