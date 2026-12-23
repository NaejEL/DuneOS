"""REQ-02 — `requires: {keyboard: true}` (ADR 045): dbt's half of the marker.

Synthetic boards are written under tmp_path. The tracked profile, manifests and
board.yaml files are read from the git index, never the working tree, so the
result does not depend on what this machine has generated (LEG-38).
"""

import subprocess
import sys
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, deploy, flashimg, input_map, system  # noqa: E402
from dbt import board_record  # noqa: E402
from dbt import manifest as manifest_mod  # noqa: E402
from dbt import requires  # noqa: E402

BASE = {"name": "kb_app", "version": "0.1.0", "required_abi_version": 1}
BOARD = "kb-board"
WARNING = "⚠ app 'kb_app' requires keyboard (board has none)"


# --- validation --------------------------------------------------------------

@pytest.mark.parametrize("value", [True, False])
def test_keyboard_bool_is_valid_and_known(capsys, value):
    manifest_mod.validate_manifest({**BASE, "requires": {"keyboard": value}})
    err = capsys.readouterr().err
    assert "WARNING" not in err
    assert "NOTE" not in err


@pytest.mark.parametrize("bad", ["yes", 1, 0, [], {"x": True}])
def test_keyboard_not_bool_fails(bad):
    with pytest.raises(SystemExit, match="requires.keyboard"):
        manifest_mod.validate_manifest({**BASE, "requires": {"keyboard": bad}})


def test_keyboard_is_not_a_capability_token():
    assert "keyboard" not in capabilities.CAPABILITY_MAP
    assert "keyboard" in requires._BUILTIN_KEYS


# --- the verdict -------------------------------------------------------------

def _cfg(**inputs):
    return {"board": {"name": BOARD, "cpu": "esp32s3", "psram_size_mb": 8, **inputs}}


T_EMBED_INPUTS = {
    "buttons": [{"pin": 0, "intent": "validate"}, {"pin": 6, "intent": "back"}],
    "encoder": {"pin_a": 4, "pin_b": 5},
}

VERDICTS = [
    ({}, True),
    (T_EMBED_INPUTS, True),
    ({"keyboard_matrix": {"rows": [1], "cols": [2]}}, False),
    ({"keyboard": {"driver": "tca8418"}}, False),
    ({**T_EMBED_INPUTS, "keyboard_matrix": {"rows": [1], "cols": [2]}}, False),
]


@pytest.mark.parametrize("inputs,flagged", VERDICTS)
def test_unmet_keyboard_follows_input_map_topology(inputs, flagged):
    cfg = _cfg(**inputs)
    got = requires.unmet({"requires": {"keyboard": True}}, cfg)
    assert (got == ["keyboard (board has none)"]) is flagged
    assert flagged is not bool((input_map.topology(cfg["board"]) or {})
                               .get("has_keyboard"))


@pytest.mark.parametrize("req", [{"keyboard": False}, {}, {"psram": False}])
def test_keyboard_not_required_is_never_flagged(req):
    assert requires.unmet({"requires": req}, _cfg()) == []


def test_keyboard_verdict_has_a_single_derivation(monkeypatch):
    """requires.py asks input_map.topology(); flip its answer and the verdict
    follows, so there is no second has_keyboard rule to drift from bspgen's."""
    monkeypatch.setattr(requires, "topology",
                        lambda board: {"has_keyboard": True, "keys": [], "axes": []})
    assert requires.unmet({"requires": {"keyboard": True}}, _cfg()) == []
    monkeypatch.setattr(requires, "topology", lambda board: None)
    cfg = _cfg(keyboard_matrix={"rows": [1], "cols": [2]})
    assert requires.unmet({"requires": {"keyboard": True}}, cfg) == \
        ["keyboard (board has none)"]


def test_underivable_topology_is_not_an_incompatibility():
    """A board whose input topology bspgen would refuse is a fact dbt cannot
    see: no warning rather than a false one (ADR 045)."""
    cfg = _cfg(buttons=[{"pin": 0, "intent": "validate"},
                        {"pin": 1, "intent": "validate"}])
    with pytest.raises(input_map.InputTopologyError):
        input_map.topology(cfg["board"])
    assert requires.unmet({"requires": {"keyboard": True}}, cfg) == []


# --- deploy, system check, flashimg staging ---------------------------------

def _board(root: Path, inputs: dict) -> None:
    d = root / "boards" / BOARD
    d.mkdir(parents=True, exist_ok=True)
    (d / "board.yaml").write_text(yaml.safe_dump(_cfg(**inputs)), encoding="utf-8")
    (d / "sdkconfig.board").write_text("", encoding="utf-8")
    (root / ".duneos_board").write_text(BOARD + "\n", encoding="utf-8")


def _app(root: Path) -> Path:
    app_dir = root / "apps" / "kb_app"
    (app_dir / "build").mkdir(parents=True, exist_ok=True)
    (app_dir / "build" / "app.elf").write_bytes(b"\x7fELF" + b"\0" * 60)
    board_record.write(app_dir / "build", BOARD)
    (app_dir / "duneos.yaml").write_text(
        yaml.safe_dump({**BASE, "permissions": 0, "requires": {"keyboard": True}}),
        encoding="utf-8")
    return app_dir


def _deploy(root, app_dir):
    sd = root / "sd"
    sd.mkdir(exist_ok=True)
    return deploy.deploy_single(app_dir, sd, False)


def _check(root, app_dir):
    return system.check_profile({"name": "p", "board": BOARD,
                                 "apps_flash": [], "apps_sd": ["kb_app"],
                                 "init_flash": [], "init_sd": []})


def _stage(root, app_dir):
    return flashimg._stage(root / "staging", BOARD,
                           {"name": "p", "board": BOARD,
                            "apps_flash": ["kb_app"], "init_flash": []})


ENTRY_POINTS = {
    "deploy": (_deploy, True),
    "system_check": (_check, 0),
    "flashimg_stage": (_stage, 1),
}


@pytest.mark.parametrize("entry", sorted(ENTRY_POINTS))
@pytest.mark.parametrize("inputs,flagged", [
    (T_EMBED_INPUTS, True),
    ({"keyboard_matrix": {"rows": [1], "cols": [2]}}, False),
])
def test_entry_points_warn_and_keep_their_result(
        monkeypatch, tmp_path, capsys, entry, inputs, flagged):
    _board(tmp_path, inputs)
    app_dir = _app(tmp_path)
    for mod in (deploy, system, flashimg):
        monkeypatch.setattr(mod, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(system, "_app_map", lambda: {"kb_app": app_dir})
    monkeypatch.setattr(flashimg, "find_apps", lambda: [(app_dir, False)])
    fn, expected = ENTRY_POINTS[entry]

    assert fn(tmp_path, app_dir) == expected

    lines = [ln for ln in capsys.readouterr().out.splitlines() if WARNING in ln]
    assert len(lines) == (1 if flagged else 0)
    if flagged:
        assert f"board '{BOARD}'" in lines[0]


# --- the tracked manifests and profile (read from the git index) ------------

def _tracked(path: str) -> dict:
    text = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout
    return yaml.safe_load(text)


# INPUT-03c: snake and tetris read intents through sdk/game and play on the
# wheel, so their marker is gone and must not come back.
GAME_APPS = ("snake", "tetris")


@pytest.mark.parametrize("app", GAME_APPS)
def test_game_apps_declare_no_requirement(app):
    assert "requires" not in _tracked(f"apps/user/{app}/duneos.yaml")


def test_t_embed_gfx_ships_the_game_apps():
    profile = expand_doc(_tracked("profiles/t-embed-gfx/profile.yaml"))
    assert profile["board"] == "lilygo-t-embed-cc1101"
    for app in GAME_APPS:
        assert app in profile["apps_flash"] + profile["apps_sd"]


@pytest.mark.parametrize("board", ["lilygo-t-embed-cc1101", "m5stack-cardputer"])
@pytest.mark.parametrize("app", GAME_APPS)
def test_tracked_boards_never_flag_the_game_apps(board, app):
    cfg = _tracked(f"boards/{board}/board.yaml")
    man = _tracked(f"apps/user/{app}/duneos.yaml")
    assert requires.unmet(man, cfg) == []


# --- INPUT-03: g_shell keyboard-only by ruling, bin/input raw without a marker

def test_g_shell_declares_the_requirement():
    assert _tracked("apps/user/g_shell/duneos.yaml")["requires"] == {"keyboard": True}


def test_bin_input_declares_no_requirement():
    assert "requires" not in _tracked("apps/system/bin/evtest/duneos.yaml")


def test_t_embed_default_ships_g_shell():
    profile = expand_doc(_tracked("profiles/t-embed-default/profile.yaml"))
    assert profile["board"] == "lilygo-t-embed-cc1101"
    assert "g_shell" in profile["apps_sd"]


@pytest.mark.parametrize("board,flagged", [
    ("lilygo-t-embed-cc1101", True),
    ("m5stack-cardputer", False),
])
def test_tracked_boards_flag_g_shell(board, flagged):
    cfg = _tracked(f"boards/{board}/board.yaml")
    man = _tracked("apps/user/g_shell/duneos.yaml")
    assert (requires.unmet(man, cfg) == ["keyboard (board has none)"]) is flagged


# --- INPUT-03b: i2cscope reads intents and works on the wheel ---------------

I2CSCOPE = "apps/user/i2cscope"


def test_i2cscope_declares_no_requirement():
    assert "requires" not in _tracked(f"{I2CSCOPE}/duneos.yaml")


@pytest.mark.parametrize("board", ["lilygo-t-embed-cc1101", "m5stack-cardputer"])
def test_tracked_boards_never_flag_i2cscope(board):
    cfg = _tracked(f"boards/{board}/board.yaml")
    man = _tracked(f"{I2CSCOPE}/duneos.yaml")
    assert requires.unmet(man, cfg) == []


def test_i2cscope_sources_read_no_raw_input():
    listed = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "--", I2CSCOPE],
                            capture_output=True, text=True, check=True).stdout.split()
    sources = [p for p in listed if p.endswith((".c", ".h"))]
    assert sources, "no tracked i2cscope sources"
    for path in sources:
        text = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                              capture_output=True, text=True, check=True).stdout
        assert "KEY_" not in text, path
        assert "/dev/input/event0" not in text, path
