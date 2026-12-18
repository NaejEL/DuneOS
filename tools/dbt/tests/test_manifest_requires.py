"""REQ-01 — manifest `requires:` (ADR 045): shape validation (AC4) and the
warn-never-hide check at deploy, `system check` and image staging (AC5).

Every board.yaml and app is built under tmp_path; nothing reads .duneos_board
or a generated file from the repo (LEG-38), and dbt is entered through its
modules, never tools/dbt.py.
"""

import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, deploy, flashimg, system  # noqa: E402
from dbt import board_record  # noqa: E402
from dbt import manifest as manifest_mod  # noqa: E402
from dbt import requires  # noqa: E402

BASE = {"name": "req_app", "version": "0.1.0", "required_abi_version": 1}


# --- AC4: shape validation ---------------------------------------------------

def _validate(**extra):
    manifest_mod.validate_manifest({**BASE, **extra})


def test_requires_is_a_known_field(capsys):
    _validate(requires={"psram": True, "min_heap": 4096, "display": True})
    err = capsys.readouterr().err
    assert "unrecognised" not in err
    assert "WARNING" not in err


@pytest.mark.parametrize("bad", [["psram"], "psram", True, 3])
def test_requires_not_a_mapping_fails(bad):
    with pytest.raises(SystemExit, match="'requires' must be a mapping"):
        _validate(requires=bad)


@pytest.mark.parametrize("bad", ["yes", 1, 0, []])
def test_requires_psram_not_bool_fails(bad):
    with pytest.raises(SystemExit, match="requires.psram"):
        _validate(requires={"psram": bad})


@pytest.mark.parametrize("bad", [-1, "64k", 1.5, True, 1 << 32])
def test_requires_min_heap_not_non_negative_int_fails(bad):
    with pytest.raises(SystemExit, match="requires.min_heap"):
        _validate(requires={"min_heap": bad})


def test_requires_min_heap_zero_is_valid():
    _validate(requires={"min_heap": 0})


def test_requires_unknown_capability_token_warns(capsys):
    _validate(requires={"radoi": "cc1101"})
    err = capsys.readouterr().err
    assert "WARNING" in err and "'radoi'" in err


def test_requires_token_value_shape(capsys):
    _validate(requires={"display": True, "battery": "bq27220"})
    assert "WARNING" not in capsys.readouterr().err
    with pytest.raises(SystemExit, match="requires.display"):
        _validate(requires={"display": 3})


def test_requires_token_without_board_key_is_noted(capsys):
    """`input` has no board.yaml key: dbt cannot check it and says so."""
    assert not requires.CAPABILITY_MAP["input"].get("board_key")
    _validate(requires={"input": True})
    err = capsys.readouterr().err
    assert "NOTE" in err and "'requires.input' is not checked by dbt" in err
    assert "WARNING" not in err


def test_requires_checked_token_has_no_note(capsys):
    _validate(requires={"display": True, "input": False})
    assert "NOTE" not in capsys.readouterr().err


# --- AC5: the warning --------------------------------------------------------

BOARD = "tb-board"


def _board(root: Path, psram_mb: int, display: bool) -> None:
    cfg = {"board": {"name": BOARD, "cpu": "esp32s3", "psram_size_mb": psram_mb}}
    if display:
        cfg["display"] = {"driver": "st7789"}
    d = root / "boards" / BOARD
    d.mkdir(parents=True, exist_ok=True)
    (d / "board.yaml").write_text(yaml.safe_dump(cfg), encoding="utf-8")
    (d / "sdkconfig.board").write_text("", encoding="utf-8")
    (root / ".duneos_board").write_text(BOARD + "\n", encoding="utf-8")


def _app(root: Path, req: dict) -> Path:
    app_dir = root / "apps" / "req_app"
    (app_dir / "build").mkdir(parents=True, exist_ok=True)
    (app_dir / "build" / "app.elf").write_bytes(b"\x7fELF" + b"\0" * 60)
    board_record.write(app_dir / "build", BOARD)
    (app_dir / "duneos.yaml").write_text(
        yaml.safe_dump({**BASE, "permissions": 0, "requires": req}), encoding="utf-8")
    return app_dir


def _rooted(monkeypatch, root: Path, app_dir: Path) -> None:
    for mod in (cli, deploy, system, flashimg):
        monkeypatch.setattr(mod, "DUNEOS_ROOT", root)
    monkeypatch.setattr(system, "_app_map", lambda: {"req_app": app_dir})
    monkeypatch.setattr(flashimg, "find_apps", lambda: [(app_dir, False)])


def _deploy(root, app_dir):
    sd = root / "sd"
    sd.mkdir(exist_ok=True)
    return deploy.deploy_single(app_dir, sd, False)


def _check(root, app_dir):
    return system.check_profile({"name": "p", "board": BOARD,
                                 "apps_flash": [], "apps_sd": ["req_app"],
                                 "init_flash": [], "init_sd": []})


def _stage(root, app_dir):
    return flashimg._stage(root / "staging", BOARD,
                           {"name": "p", "board": BOARD,
                            "apps_flash": ["req_app"], "init_flash": []})


# (entry point, its result when nothing is unmet) — the warning must not move it.
ENTRY_POINTS = {
    "deploy": (_deploy, True),
    "system_check": (_check, 0),
    "flashimg_stage": (_stage, 1),
}

CASES = [
    # (requires, psram_mb, display, expected phrase or None)
    ({"psram": True}, 0, True, "requires PSRAM"),
    ({"psram": True}, 8, True, None),
    ({"display": True}, 8, False, "requires display"),
    ({"display": True}, 8, True, None),
    ({"display": "ili9341"}, 8, True, "display: ili9341 (board has st7789)"),
]


@pytest.mark.parametrize("entry", sorted(ENTRY_POINTS))
@pytest.mark.parametrize("req,psram_mb,display,phrase", CASES)
def test_unmet_requires_warns_and_keeps_the_result(
        monkeypatch, tmp_path, capsys, entry, req, psram_mb, display, phrase):
    _board(tmp_path, psram_mb, display)
    app_dir = _app(tmp_path, req)
    _rooted(monkeypatch, tmp_path, app_dir)
    fn, expected = ENTRY_POINTS[entry]

    result = fn(tmp_path, app_dir)

    out = capsys.readouterr().out
    assert result == expected
    warnings = [line for line in out.splitlines() if "⚠ app 'req_app' requires" in line]
    if phrase is None:
        assert warnings == []
    else:
        assert len(warnings) == 1
        assert phrase in warnings[0]
        assert f"board '{BOARD}'" in warnings[0]


def test_deploy_still_installs_an_unmet_app(monkeypatch, tmp_path):
    _board(tmp_path, 0, True)
    app_dir = _app(tmp_path, {"psram": True})
    _rooted(monkeypatch, tmp_path, app_dir)
    assert _deploy(tmp_path, app_dir) is True
    assert (tmp_path / "sd" / "apps" / "req_app.dap").is_file()


def test_cmd_deploy_exit_code_unchanged(monkeypatch, tmp_path, capsys):
    """The CLI verb: returns normally (exit 0) with and without the warning."""
    app_dir = _app(tmp_path, {"psram": True})
    _rooted(monkeypatch, tmp_path, app_dir)
    monkeypatch.chdir(app_dir)
    sd = tmp_path / "sd"
    sd.mkdir()

    class _A:
        path = str(sd)
        bin = False
        elf = False

    for mb, warned in ((0, True), (8, False)):
        _board(tmp_path, mb, True)
        assert cli.cmd_deploy(_A()) is None
        assert ("requires PSRAM" in capsys.readouterr().out) is warned


def test_profile_deploy_checks_the_profile_board(monkeypatch, tmp_path, capsys):
    """`dbt system deploy` targets the profile's board, not .duneos_board."""
    _board(tmp_path, 0, True)
    (tmp_path / ".duneos_board").write_text("some-other-board\n", encoding="utf-8")
    app_dir = _app(tmp_path, {"psram": True})
    _rooted(monkeypatch, tmp_path, app_dir)
    sd = tmp_path / "sd"
    sd.mkdir()
    assert deploy.deploy_single(app_dir, sd, False, board=BOARD) is True
    assert "requires PSRAM" in capsys.readouterr().out


def test_min_heap_is_not_checked_by_dbt():
    """No static heap fact exists (Q1): dbt never warns on min_heap."""
    cfg = {"board": {"psram_size_mb": 0}}
    assert requires.unmet({"requires": {"min_heap": 1 << 30}}, cfg) == []


def test_no_board_no_warning(capsys):
    assert requires.warn_unmet({"name": "x", "requires": {"psram": True}},
                               None, {}) == 0
    assert capsys.readouterr().out == ""
