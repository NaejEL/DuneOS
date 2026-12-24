"""RAM-03: an unquoted `restart: no` is YAML False; no writer may print `False`.

Every fixture is built under tmp_path (the root conftest fails any test that
opens a gitignored path).
"""

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, flashimg, system  # noqa: E402
from dbt import board_record  # noqa: E402
from dbt import manifest as manifest_mod  # noqa: E402

BOARD = "tb-devkit"
ENTRY = {"path": "/bin/syslogd.dap", "restart": False}


def _restart_lines(text: str) -> list[str]:
    return [line for line in text.splitlines() if "restart:" in line]


def test_writers_emit_no_for_yaml_false(monkeypatch, tmp_path):
    profile = {"name": "p", "board": BOARD, "apps_flash": ["syslogd"],
               "init_flash": [dict(ENTRY)], "init_sd": [dict(ENTRY)]}

    out = tmp_path / "flash_init.yaml"
    system.write_flash_init_yaml(profile, out)
    assert _restart_lines(out.read_text()) == ["    restart: no"]

    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    board_dir = tmp_path / "boards" / BOARD
    board_dir.mkdir(parents=True)
    board_dir.joinpath("board.yaml").write_text(
        "board:\n  usb:\n    mode: otg\n    cdc:\n      enabled: true\n")
    entries = []
    for app in ("syslogd", "usb_shell"):
        app_dir = tmp_path / "apps" / app
        (app_dir / "build").mkdir(parents=True)
        (app_dir / "build" / "app.elf").write_bytes(b"\x7fELF" + b"\0" * 124)
        board_record.write(app_dir / "build", BOARD)
        entries.append((app_dir, True))
    monkeypatch.setattr(flashimg, "find_apps", lambda: entries)
    monkeypatch.setattr(manifest_mod, "load_manifest",
                        lambda d: {"name": d.name})
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, profile)
    assert _restart_lines((staging / "init.yaml").read_text()) == ["    restart: no"]

    text = cli.sd_init_yaml_text("p", profile)
    assert _restart_lines(text) == ["    restart: no"]
    assert "False" not in text


def test_load_profile_normalises_unquoted_no(monkeypatch, tmp_path):
    prof = tmp_path / "p"
    prof.mkdir()
    prof.joinpath("profile.yaml").write_text(
        "name: p\n"
        f"board: {BOARD}\n"
        "init_flash:\n"
        "  - path: /bin/syslogd.dap\n"
        "    restart: no\n"
        "  - path: /bin/launcher.dap\n"
        "    restart: always\n"
        "init_sd:\n"
        "  - path: /sd/apps/x.dap\n"
        "    restart: no\n")
    monkeypatch.setattr(system, "PROFILES_DIR", tmp_path)
    cfg = system.load_profile("p")
    assert cfg["init_flash"][0]["restart"] == "no"
    assert cfg["init_flash"][1]["restart"] == "always"
    assert cfg["init_sd"][0]["restart"] == "no"


def test_diff_treats_false_as_no(capsys):
    a = {"name": "a", "board": BOARD, "init_flash": [dict(ENTRY)], "init_sd": []}
    b = {"name": "b", "board": BOARD,
         "init_flash": [{"path": "/bin/syslogd.dap", "restart": "no"}], "init_sd": []}
    system.report_diff(a, b)
    out = capsys.readouterr().out
    assert "init_flash: identical (1 entries)" in out
