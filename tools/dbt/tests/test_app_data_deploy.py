"""APP-DATA-01 — the deploy manifest owns the data files it sent.

Redeploying an app removes the files a previous deploy recorded for it that the new
one no longer ships, on a directory target and over MTP (a fake backend). It never
removes a file it did not record, nor another app's, and a deploy the board record
refuses copies neither the ELF nor the data.
"""
import json
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_record, cli, deploy, system  # noqa: E402
from dbt.sdtarget import MANIFEST_NAME, DirTarget, MtpTarget  # noqa: E402
from dbt.tests.test_app_data_placement import BOARD, _profile, tree  # noqa: E402,F401
from dbt.tests.test_sd_target import DEV, FakeMtp  # noqa: E402


class _Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


class _Card:
    """One card, reopened as a new Target the way a second `dbt deploy` would."""

    def __init__(self, kind: str, tmp_path: Path, force: bool):
        self.kind, self.force = kind, force
        self.root = tmp_path / "card"
        self.root.mkdir()
        self.backend = FakeMtp()

    def target(self):
        if self.kind == "dir":
            return DirTarget(self.root, self.force)
        return MtpTarget(self.backend, DEV, self.force)

    def has(self, rel: str) -> bool:
        return (self.root / rel).is_file() if self.kind == "dir" else self.backend.has(rel)

    def put(self, rel: str, data: bytes) -> None:
        if self.kind == "dir":
            (self.root / rel).parent.mkdir(parents=True, exist_ok=True)
            (self.root / rel).write_bytes(data)
        else:
            self.backend.preload(rel, data)

    def recorded(self) -> dict:
        raw = (self.root / MANIFEST_NAME).read_bytes() if self.kind == "dir" \
            else self.backend.content(MANIFEST_NAME)
        return json.loads(raw)["files"]


def _declare(tree, files: list[str]) -> None:
    app = tree["app"]
    data = app / "files"
    data.mkdir(exist_ok=True)
    for old in data.iterdir():
        old.unlink()
    for name in files:
        (data / name).write_text(name)
    manifest = {"name": "alpha", "version": "0.1.0", "required_abi_version": 1,
                "permissions": 32, "data": [{"src": "files"}]}
    (app / "duneos.yaml").write_text(yaml.safe_dump(manifest))


def _deploy(tree, card: _Card, app: str = "alpha") -> None:
    target = card.target()
    assert deploy.deploy_single(tree["app"], target, False, board=BOARD)
    target.close()


@pytest.mark.parametrize("kind", ["dir", "mtp"])
@pytest.mark.parametrize("force", [False, True])
def test_redeploy_removes_only_what_the_app_stopped_shipping(tree, tmp_path, kind, force):
    card = _Card(kind, tmp_path, force)
    _declare(tree, ["a.txt", "b.txt"])
    _deploy(tree, card)
    assert card.has("share/alpha/a.txt") and card.has("share/alpha/b.txt")
    assert {r: e["app"] for r, e in card.recorded().items() if r.startswith("share/")} == {
        "share/alpha/a.txt": "alpha", "share/alpha/b.txt": "alpha"}

    card.put("share/alpha/mine.txt", b"user")
    other = card.target()
    other.put_file("share/beta/x.txt", tree["app"] / "greeting.txt")
    other.close()

    _declare(tree, ["a.txt"])
    _deploy(tree, card)

    assert not card.has("share/alpha/b.txt")
    assert "share/alpha/b.txt" not in card.recorded()
    assert card.has("share/alpha/a.txt")
    assert card.has("share/alpha/mine.txt")
    assert card.has("share/beta/x.txt")
    assert card.recorded()["share/beta/x.txt"]["app"] == "beta"
    assert "share/alpha/mine.txt" not in card.recorded()


def test_an_unchanged_data_file_is_skipped_on_the_second_deploy(tree, tmp_path):
    card = _Card("dir", tmp_path, False)
    _declare(tree, ["a.txt"])
    _deploy(tree, card)
    target = card.target()
    assert deploy.deploy_single(tree["app"], target, False, board=BOARD)
    assert "share/alpha/a.txt" in target.skipped
    assert "share/alpha/a.txt" not in target.sent


def test_a_manifest_written_before_owners_existed_still_skips(tree, tmp_path):
    card = _Card("dir", tmp_path, False)
    _declare(tree, ["a.txt"])
    _deploy(tree, card)
    body = json.loads((card.root / MANIFEST_NAME).read_text())
    for entry in body["files"].values():
        entry.pop("app", None)
    (card.root / MANIFEST_NAME).write_text(json.dumps(body))
    target = card.target()
    assert deploy.deploy_single(tree["app"], target, False, board=BOARD)
    assert "share/alpha/a.txt" in target.skipped
    target.close()
    assert card.recorded()["share/alpha/a.txt"]["app"] == "alpha"


# --- a profile that moves the data into the sysbin --------------------------------

def _system_deploy(monkeypatch, tree, profile, sd: Path, code: int = 0) -> None:
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", profile))
    with pytest.raises(SystemExit) as exc:
        cli.cmd_system_deploy(_Args(sd_path=str(sd), profile="p"))
    assert exc.value.code == code


def test_flash_data_wins_over_a_stale_sd_copy_after_a_profile_switch(
        tree, tmp_path, monkeypatch):
    sd = tmp_path / "sd"
    sd.mkdir()
    _declare(tree, ["a.txt", "b.txt"])
    _system_deploy(monkeypatch, tree, _profile(apps_sd=["alpha"]), sd)
    assert (sd / "share/alpha/a.txt").is_file() and (sd / "apps/alpha.dap").is_file()

    (sd / "share/alpha/mine.txt").write_text("user")
    _system_deploy(monkeypatch, tree, _profile(apps_flash=["alpha"]), sd)

    assert not (sd / "share/alpha/a.txt").exists()
    assert not (sd / "share/alpha/b.txt").exists()
    assert (sd / "share/alpha/mine.txt").read_text() == "user"
    recorded = json.loads((sd / MANIFEST_NAME).read_text())["files"]
    assert not [r for r in recorded if r.startswith("share/alpha/")]


def test_an_app_the_deploy_skipped_keeps_its_recorded_data(tree, tmp_path, monkeypatch):
    sd = tmp_path / "sd"
    sd.mkdir()
    _declare(tree, ["a.txt"])
    profile = _profile(apps_sd=["alpha"])
    _system_deploy(monkeypatch, tree, profile, sd)
    assert (sd / "share/alpha/a.txt").is_file()

    monkeypatch.setattr(system, "_app_map", lambda: {})
    _system_deploy(monkeypatch, tree, profile, sd, code=1)
    assert (sd / "share/alpha/a.txt").is_file()
    recorded = json.loads((sd / MANIFEST_NAME).read_text())["files"]
    assert "share/alpha/a.txt" in recorded


def test_data_on_sd_keeps_the_card_copy(tree, tmp_path, monkeypatch):
    sd = tmp_path / "sd"
    sd.mkdir()
    profile = _profile(apps_flash=["alpha"], data_on_sd=["alpha"])
    _system_deploy(monkeypatch, tree, profile, sd)
    assert (sd / "share/alpha/greeting.txt").is_file()
    assert (sd / "share/alpha/www/index.html").is_file()
    _system_deploy(monkeypatch, tree, profile, sd)
    assert (sd / "share/alpha/greeting.txt").is_file()


# --- a program the profile no longer ships ------------------------------------------

@pytest.mark.parametrize("kind", ["dir", "mtp"])
def test_the_sweep_removes_only_recorded_programs(tree, tmp_path, kind, capsys):
    card = _Card(kind, tmp_path, False)
    elf = tree["app"] / "greeting.txt"
    target = card.target()
    for rel in ("bin/old.dap", "bin/Kept.dap", "apps/alpha.dap", "share/old/a.dap", "etc/x.dr"):
        target.put_file(rel, elf)
    target.close()
    card.put("bin/mine.dap", b"user")
    capsys.readouterr()

    target = card.target()
    assert target.sweep_programs({"bin/kept.dap", "apps/alpha.dap"}) == ["bin/old.dap"]
    target.close()

    out = capsys.readouterr().out
    assert [ln for ln in out.splitlines() if "removed" in ln] == [
        f"  removed  {target.display('bin/old.dap')}  (no longer shipped by the profile)"]
    assert "mine.dap" not in out
    assert not card.has("bin/old.dap") and card.has("bin/mine.dap")
    assert set(card.recorded()) == {"bin/Kept.dap", "apps/alpha.dap", "share/old/a.dap",
                                    "etc/x.dr"}


def test_a_recorded_path_outside_bin_and_apps_is_never_swept(tmp_path):
    sd = tmp_path / "sd"
    sd.mkdir()
    (tmp_path / "out.dap").write_text("x")
    names = ["bin/../../out.dap", "/bin/a.dap", "bala/run.dap", "bin/sub/a.dap", "bin/notes.txt"]
    (sd / MANIFEST_NAME).write_text(json.dumps(
        {"version": 1, "files": {n: {"size": 1, "sha256": "0"} for n in names}}))
    assert DirTarget(sd).sweep_programs(set()) == []
    assert (tmp_path / "out.dap").exists()


def test_system_deploy_removes_the_program_it_installed_under_an_old_name(
        tree, tmp_path, monkeypatch):
    sd = tmp_path / "sd"
    sd.mkdir()
    _declare(tree, ["a.txt"])
    profile = _profile(apps_sd=["alpha"])
    _system_deploy(monkeypatch, tree, profile, sd)
    old = DirTarget(sd)
    old.put_file("bin/logs.dap", tree["app"] / "greeting.txt")
    old.close()
    (sd / "bin/mine.dap").write_text("user")

    _system_deploy(monkeypatch, tree, profile, sd)
    assert not (sd / "bin/logs.dap").exists()
    assert (sd / "bin/mine.dap").read_text() == "user"
    assert (sd / "apps/alpha.dap").is_file()
    assert "bin/logs.dap" not in json.loads((sd / MANIFEST_NAME).read_text())["files"]


def test_a_deploy_with_a_failure_removes_no_program(tree, tmp_path, monkeypatch):
    sd = tmp_path / "sd"
    sd.mkdir()
    _declare(tree, ["a.txt"])
    profile = _profile(apps_sd=["alpha"])
    _system_deploy(monkeypatch, tree, profile, sd)
    old = DirTarget(sd)
    old.put_file("bin/logs.dap", tree["app"] / "greeting.txt")
    old.close()

    monkeypatch.setattr(system, "_app_map", lambda: {})
    _system_deploy(monkeypatch, tree, profile, sd, code=1)
    assert (sd / "bin/logs.dap").is_file() and (sd / "apps/alpha.dap").is_file()


# --- the board record covers the data ---------------------------------------------

def test_a_deploy_the_board_record_refuses_copies_neither_the_elf_nor_the_data(
        tree, tmp_path, capsys):
    sd = tmp_path / "sd"
    sd.mkdir()
    assert deploy.deploy_single(tree["app"], sd, False, board="another-board") is False
    assert list(sd.iterdir()) == []
    assert BOARD in capsys.readouterr().err

    (tree["app"] / "build" / board_record.RECORD_NAME).unlink()
    assert deploy.deploy_single(tree["app"], sd, False, board=BOARD) is False
    assert list(sd.iterdir()) == []


def test_a_data_declaration_dbt_refuses_stops_the_deploy_before_the_elf(tree, tmp_path, capsys):
    app = tree["app"]
    broken = {"name": "alpha", "version": "0.1.0", "required_abi_version": 1,
              "permissions": 32, "data": [{"src": "greeting.txt", "dst": "sd/alpha"}]}
    (app / "duneos.yaml").write_text(yaml.safe_dump(broken))
    sd = tmp_path / "sd"
    sd.mkdir()
    assert deploy.deploy_single(app, sd, False, board=BOARD) is False
    assert list(sd.iterdir()) == []
    assert "share/alpha/" in capsys.readouterr().err
