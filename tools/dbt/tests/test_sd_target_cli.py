"""DEPLOY-01 — every SD-writing command accepts --to and --mtp, through dbt.cli.main().

The MTP side is the fake of test_sd_target.py injected as the provider; nothing here
needs libmtp, a device, /proc or the project's own CLI as a subprocess.
"""
import json
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, deploy, sdtarget, system  # noqa: E402
from dbt.tests import test_manifest_requires as req  # noqa: E402
from dbt.tests import test_release_sd_tree as rel  # noqa: E402
from dbt.tests.test_sd_target import DEV, FakeMtp, FakeProvider  # noqa: E402


@pytest.fixture(autouse=True)
def _no_selected_board(monkeypatch):
    monkeypatch.setattr(sdtarget, "default_board", lambda: None)


@pytest.fixture
def fake(monkeypatch):
    backend = FakeMtp()
    sdtarget.set_provider(FakeProvider([DEV], backend))
    monkeypatch.setattr(sdtarget, "gather_directories", lambda: sdtarget.Inputs())
    yield backend
    sdtarget.set_provider(None)


def _run(argv):
    with pytest.raises(SystemExit) as exc:
        cli.main(argv)
    return exc.value.code


def _system_tree(tmp_path, monkeypatch):
    rel._tree(tmp_path, monkeypatch)
    profile = rel._profile()
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", profile))
    monkeypatch.setattr(system, "_app_map", lambda: {})


def _app_cwd(tmp_path, monkeypatch):
    req._board(tmp_path, 8, True)
    app_dir = req._app(tmp_path, {})
    req._rooted(monkeypatch, tmp_path, app_dir)
    monkeypatch.chdir(app_dir)
    return app_dir


# --- AC10 ----------------------------------------------------------------

def test_system_deploy_over_mtp_writes_the_tree_and_init_yaml(
        tmp_path, monkeypatch, fake, capsys):
    _system_tree(tmp_path, monkeypatch)
    assert _run(["system", "deploy", "--mtp"]) == 0
    assert fake.has("etc/splash/logo.dr") and fake.has(rel.SNAKE_ICON)
    assert b"services:" in fake.content("init.yaml")
    assert fake.has(sdtarget.MANIFEST_NAME)
    assert "0 failed" in capsys.readouterr().out


def test_system_deploy_with_no_target_finds_the_board(tmp_path, monkeypatch, fake, capsys):
    _system_tree(tmp_path, monkeypatch)
    assert _run(["system", "deploy"]) == 0
    assert fake.has("init.yaml")
    assert "Target: MTP device 3:17" in capsys.readouterr().out


def test_system_deploy_to_a_directory_with_to(tmp_path, monkeypatch, capsys):
    _system_tree(tmp_path, monkeypatch)
    card = tmp_path / "card"
    card.mkdir()
    assert _run(["system", "deploy", "--to", str(card)]) == 0
    assert (card / "init.yaml").is_file()
    manifest = json.loads((card / sdtarget.MANIFEST_NAME).read_text(encoding="utf-8"))
    assert "etc/splash/logo.dr" in manifest["files"]
    assert f"Target: directory {card}" in capsys.readouterr().out


def test_deploy_over_mtp_sends_the_dap(tmp_path, monkeypatch, fake):
    _app_cwd(tmp_path, monkeypatch)
    cli.main(["deploy", "--mtp"])
    assert fake.has("apps/req_app.dap")


def test_deploy_elf_over_mtp_sends_the_elf(tmp_path, monkeypatch, fake):
    _app_cwd(tmp_path, monkeypatch)
    cli.main(["deploy", "--elf", "--mtp"])
    assert fake.has("apps/req_app.elf") and not fake.has("apps/req_app.dap")


def _fake_build(monkeypatch, app_dir):
    monkeypatch.setattr(cli, "find_apps", lambda: [(app_dir, False)])
    monkeypatch.setattr(cli, "get_board_plugin",
                        lambda: (SimpleNamespace(find_compiler=lambda a, c: None),
                                 "xtensa", "esp32s3", {}))
    monkeypatch.setattr(cli, "build_single", lambda *a, **k: SimpleNamespace(
        skipped=False, failed=False, reason=""))


def test_flash_sd_over_mtp_deploys_the_built_apps(tmp_path, monkeypatch, fake):
    app_dir = _app_cwd(tmp_path, monkeypatch)
    _fake_build(monkeypatch, app_dir)
    monkeypatch.setattr(cli, "DUNEOS_ROOT", tmp_path)
    cli.main(["flash", "sd", "--mtp"])
    assert fake.has("apps/req_app.dap")


def test_buildall_over_mtp_deploys_and_without_a_target_deploys_nothing(
        tmp_path, monkeypatch, fake):
    app_dir = _app_cwd(tmp_path, monkeypatch)
    _fake_build(monkeypatch, app_dir)
    monkeypatch.setattr(cli, "DUNEOS_ROOT", tmp_path)
    cli.main(["buildall"])
    assert fake.log == []
    cli.main(["buildall", "--mtp"])
    assert fake.has("apps/req_app.dap")


def test_a_path_and_mtp_or_to_are_mutually_exclusive(capsys):
    for argv in (["deploy", "/x", "--mtp"], ["deploy", "/x", "--to", "/y"],
                 ["system", "deploy", "--to", "/y", "--mtp"], ["flash", "sd", "/x", "--mtp"],
                 ["buildall", "/x", "--mtp"]):
        assert _run(argv) == 2
    assert "not allowed with" in capsys.readouterr().err


def test_no_target_and_nothing_found_refuses_with_what_was_looked_for(
        tmp_path, monkeypatch, capsys):
    _system_tree(tmp_path, monkeypatch)
    sdtarget.set_provider(FakeProvider([]))
    monkeypatch.setattr(sdtarget, "gather_directories", lambda: sdtarget.Inputs())
    try:
        code = _run(["system", "deploy"])
    finally:
        sdtarget.set_provider(None)
    assert isinstance(code, str) and "Looked for" in code and ".duneos_sd" in code


# --- AC7 -----------------------------------------------------------------

def test_a_failed_file_is_counted_named_and_exits_non_zero(
        tmp_path, monkeypatch, fake, capsys):
    _system_tree(tmp_path, monkeypatch)
    fake.fail_send.add("logo.dr")
    assert _run(["system", "deploy", "--mtp"]) == 1
    out = capsys.readouterr()
    assert "1 failed" in out.out and "etc/splash/logo.dr" in out.out
    assert fake.has(rel.SNAKE_ICON)
    entries = json.loads(fake.content(sdtarget.MANIFEST_NAME))["files"]
    assert "etc/splash/logo.dr" not in entries and rel.SNAKE_ICON in entries


def test_a_device_that_vanishes_stops_with_one_error_line_and_no_traceback(
        tmp_path, monkeypatch, fake, capsys):
    _system_tree(tmp_path, monkeypatch)
    fake.gone_on = "logo.dr"
    code = _run(["system", "deploy", "--mtp"])
    assert isinstance(code, str) and code.startswith("ERROR:")
    assert "etc/splash/logo.dr" in code and "\n" not in code
    assert "Traceback" not in capsys.readouterr().err


# --- AC12 ----------------------------------------------------------------

def test_a_device_held_by_another_program_says_so_and_how_to_release_it(
        tmp_path, monkeypatch, capsys):
    _system_tree(tmp_path, monkeypatch)
    sdtarget.set_provider(FakeProvider([DEV], busy=True))
    try:
        code = _run(["system", "deploy", "--mtp"])
    finally:
        sdtarget.set_provider(None)
    assert isinstance(code, str) and "gvfs" in code and "gio mount -u" in code


# --- AC11 ----------------------------------------------------------------

def test_the_positional_directory_forms_still_work(tmp_path, monkeypatch):
    app_dir = _app_cwd(tmp_path, monkeypatch)
    sd = tmp_path / "sd"
    sd.mkdir()
    cli.main(["deploy", str(sd)])
    assert (sd / "apps" / "req_app.dap").is_file()
    cli.main(["deploy", "--to", str(sd), "--bin"])
    assert (sd / "bin" / "req_app.dap").is_file()
    assert (sd / sdtarget.MANIFEST_NAME).is_file()
    assert app_dir.is_dir()


def test_deploy_single_still_takes_a_directory_path(tmp_path, monkeypatch):
    app_dir = _app_cwd(tmp_path, monkeypatch)
    sd = tmp_path / "plain"
    sd.mkdir()
    assert deploy.deploy_single(app_dir, sd, False) is True
    assert not (sd / sdtarget.MANIFEST_NAME).exists()
