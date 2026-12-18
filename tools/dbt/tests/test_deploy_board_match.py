"""25.7 — an app built for one board is never deployed or staged for another.

App build directories are shared across boards. `build_single` records the board
beside `app.elf` (bound to its digest); the SD deploy, the single-app deploy and
the sysbin staging refuse any ELF not recorded for the target board. No compiler
runs here: the builder's steps are replaced, the apps are fake directories.
"""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_record, builder, cli, deploy, flashimg, requires, system  # noqa: E402

BOARD_A, BOARD_B = "board-a", "board-b"
_BUILDS = [0]


def _app(root: Path, name: str, board: str | None, elf=b"\x7fELF-body") -> Path:
    app = root / "apps" / name
    (app / "build").mkdir(parents=True)
    (app / "build" / "app.elf").write_bytes(elf)
    if board:
        board_record.write(app / "build", board)
    return app


class _Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


# --- AC12 --------------------------------------------------------------------

def _fake_toolchain(monkeypatch, tmp_path, fail_at_link=False):
    app = tmp_path / "app"
    app.mkdir(exist_ok=True)
    (app / "main.c").write_text("int app_main(void){return 0;}\n")
    monkeypatch.setattr(builder, "load_manifest", lambda d: {"name": "demo"})
    monkeypatch.setattr(builder, "validate_manifest", lambda m: None)
    monkeypatch.setattr(builder, "build_libdune", lambda *a: tmp_path / "libdune.a")
    monkeypatch.setattr(builder, "link_pure_libc", lambda *a, **k: None)
    monkeypatch.setattr(builder, "check_app_tls", lambda *a: True)
    monkeypatch.setattr(builder, "check_app_imports", lambda *a, **k: True)
    monkeypatch.setattr(builder, "strip_app_elf", lambda *a: True)
    monkeypatch.setattr(builder, "check_app_relocs", lambda *a: True)
    import dbt.boardgen as boardgen
    import dbt.capabilities as capabilities
    import dbt.stackusage as stackusage
    monkeypatch.setattr(boardgen, "write_to", lambda *a, **k: None)
    monkeypatch.setattr(capabilities, "resolve", lambda *a, **k: [])
    monkeypatch.setattr(stackusage, "analyze", lambda d: {"worst": 0})
    monkeypatch.setattr(stackusage, "recommend", lambda a, fpu_save=0: (1024, ""))

    def run(cmd, capture=False):
        cmd = [str(c) for c in cmd]
        if "-o" in cmd:
            out = Path(cmd[cmd.index("-o") + 1])
            _BUILDS[0] += 1
            out.write_bytes(b"linked-%d" % _BUILDS[0])
            if fail_at_link and out.name == "app.elf":
                sys.exit("ERROR: command failed: link")
        return ""
    monkeypatch.setattr(builder, "run", run)

    class Plugin:
        def cflags(self, cfg, tc):
            return []

        def ldflags(self, cfg):
            return []
    return app, Plugin(), {"cc": "cc", "objcopy": "objcopy"}


def _build(app, plugin, tc, board):
    return builder.build_single(app, plugin, "xtensa", "esp32s3",
                                {"board": {"name": board}}, tc)


def test_record_written_with_elf(monkeypatch, tmp_path):
    app, plugin, tc = _fake_toolchain(monkeypatch, tmp_path)
    assert _build(app, plugin, tc, BOARD_B).built
    assert board_record.read(app) == BOARD_B
    assert (app / "build" / "app.elf").is_file()


def test_failed_build_not_recorded(monkeypatch, tmp_path):
    app, plugin, tc = _fake_toolchain(monkeypatch, tmp_path)
    assert _build(app, plugin, tc, BOARD_A).built
    assert board_record.read(app) == BOARD_A

    app, plugin, tc = _fake_toolchain(monkeypatch, tmp_path, fail_at_link=True)
    assert _build(app, plugin, tc, BOARD_B).failed
    assert board_record.read(app) != BOARD_B


def test_a_record_follows_its_elf_only(tmp_path):
    app = _app(tmp_path, "x", BOARD_A)
    assert board_record.read(app) == BOARD_A
    (app / "build" / "app.elf").write_bytes(b"another build")
    assert board_record.read(app) is None
    assert board_record.mismatches([("x", app)], BOARD_A) == [("x", None)]


def test_a_malformed_record_is_no_record(tmp_path):
    app = _app(tmp_path, "x", BOARD_A)
    (app / "build" / board_record.RECORD_NAME).write_text("not json")
    assert board_record.read(app) is None


# --- AC13 --------------------------------------------------------------------

def _deploy_setup(monkeypatch, tmp_path, apps):
    profile = {"name": "p", "board": BOARD_B, "apps_sd": [n for n in apps],
               "apps_flash": [], "init_flash": [], "init_sd": []}
    dirs = {n: _app(tmp_path, n, b) for n, b in apps.items()}
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", profile))
    monkeypatch.setattr(system, "_app_map", lambda: dirs)
    monkeypatch.setattr(deploy, "load_manifest", lambda d: {"name": d.name})
    monkeypatch.setattr(requires, "warn_unmet", lambda *a: None)
    monkeypatch.setattr(requires, "load_board_cfg", lambda *a: {})
    monkeypatch.setattr(flashimg, "stage_sd_tree",
                        lambda prof, stage, put: (put(stage), 0)[1])
    return dirs


def _sd_deploy(tmp_path, sd):
    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "deploy", "--profile", "p", "--to", str(sd)])
    return exc.value.code


def test_system_deploy_refuses_foreign(monkeypatch, tmp_path):
    _deploy_setup(monkeypatch, tmp_path, {"good": BOARD_B, "foreign": BOARD_A,
                                          "legacy": None})
    sd = tmp_path / "sd"
    sd.mkdir()
    code = _sd_deploy(tmp_path, sd)
    assert isinstance(code, str) and code
    assert "foreign" in code and "'board-a'" in code
    assert "legacy" in code and "unknown board" in code
    assert "good" not in code.split("Rebuild")[0].replace("1 app(s)", "")
    assert "board-b" in code and "dbt system build --profile p" in code
    assert list(sd.iterdir()) == []


def test_system_deploy_matching_ok(monkeypatch, tmp_path):
    _deploy_setup(monkeypatch, tmp_path, {"one": BOARD_B, "two": BOARD_B})
    sd = tmp_path / "sd"
    sd.mkdir()
    assert _sd_deploy(tmp_path, sd) == 0
    assert (sd / "apps" / "one.dap").is_file()
    assert (sd / "init.yaml").is_file()


# --- AC14 --------------------------------------------------------------------

def test_single_deploy_refuses_foreign(monkeypatch, tmp_path):
    app = _app(tmp_path, "solo", BOARD_A)
    (tmp_path / ".duneos_board").write_text(BOARD_B + "\n")
    monkeypatch.setattr(cli, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(deploy, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(requires, "active_board",
                        lambda root: (Path(root) / ".duneos_board").read_text().strip())
    monkeypatch.chdir(app)
    sd = tmp_path / "sd"
    sd.mkdir()
    with pytest.raises(SystemExit) as exc:
        cli.main(["deploy", "--to", str(sd)])
    assert exc.value.code
    assert "board-a" in str(exc.value.code) and "board-b" in str(exc.value.code)
    assert list(sd.iterdir()) == []


def test_deploy_single_refuses_even_when_called_directly(monkeypatch, tmp_path, capsys):
    app = _app(tmp_path, "solo", BOARD_A)
    monkeypatch.setattr(deploy, "load_manifest", lambda d: {"name": "solo"})
    sd = tmp_path / "sd"
    sd.mkdir()
    assert deploy.deploy_single(app, sd, False, board=BOARD_B) is False
    assert "board-a" in capsys.readouterr().err
    assert list(sd.iterdir()) == []


# --- AC15 --------------------------------------------------------------------

def test_sysbin_stage_refuses_foreign(monkeypatch, tmp_path):
    root = tmp_path / "root"
    board_dir = root / "boards" / BOARD_B
    board_dir.mkdir(parents=True)
    (board_dir / "board.yaml").write_text(f"board:\n  name: {BOARD_B}\n")
    app = _app(tmp_path, "snake", BOARD_A)
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(flashimg, "_manifests_by_name",
                        lambda: {"snake": (app, {"name": "snake"})})
    profile = {"name": "p", "board": BOARD_B, "apps_flash": ["snake"],
               "apps_sd": [], "init_flash": []}
    staging = tmp_path / "staging"
    with pytest.raises(SystemExit) as exc:
        flashimg._stage(staging, BOARD_B, profile, no_init=True)
    message = str(exc.value)
    assert "snake" in message and "board-a" in message and "board-b" in message
    assert not (staging / "bin" / "snake.dap").exists()


def test_single_deploy_reads_the_redirected_board_file_never_the_repos(
        monkeypatch, tmp_path):
    app = _app(tmp_path, "solo", BOARD_A)
    (tmp_path / ".duneos_board").write_text(BOARD_A + "\n")
    monkeypatch.setattr(cli, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(deploy, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(deploy, "load_manifest", lambda d: {"name": "solo"})
    monkeypatch.setattr(cli, "load_manifest", lambda d: {"name": "solo"})
    monkeypatch.setattr(requires, "warn_unmet", lambda *a: None)
    monkeypatch.setattr(requires, "load_board_cfg", lambda *a: {})
    seen = []
    real = requires.active_board
    monkeypatch.setattr(requires, "active_board",
                        lambda root: (seen.append(Path(root)), real(root))[1])
    monkeypatch.chdir(app)
    sd = tmp_path / "sd"
    sd.mkdir()
    cli.main(["deploy", "--to", str(sd)])
    assert seen and all(root == tmp_path for root in seen)
    assert (sd / "apps" / "solo.dap").is_file()
