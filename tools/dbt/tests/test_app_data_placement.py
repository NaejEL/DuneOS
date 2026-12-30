"""APP-DATA-01 — where an app's data goes, and what it costs.

Every tree is built under tmp_path: a stand-in repo root with one board, apps with
real duneos.yaml files and fake ELFs recorded for that board. No compiler runs.
"""
import sys
import zipfile
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import (board_record, deploy, flashimg, manifest, release,  # noqa: E402
                 requires, system)
from dbt.manifest import RESERVED_SHARE_NAMES  # noqa: E402
from dbt.sdtarget import DirTarget  # noqa: E402
from dbt.tests.icon_tree import link_icon_sources, write_board  # noqa: E402

BOARD = "tb-data"
LOREM = b"first line\nsecond line\n"


@pytest.fixture
def tree(tmp_path, monkeypatch):
    root = tmp_path / "root"
    write_board(root, BOARD, 135)
    link_icon_sources(root)
    app = root / "apps" / "alpha"
    (app / "build").mkdir(parents=True)
    (app / "build" / "app.elf").write_bytes(b"\x7fELF" + b"\0" * 124)
    board_record.write(app / "build", BOARD)
    (app / "greeting.txt").write_bytes(LOREM)
    (app / "pages").mkdir()
    (app / "pages" / "index.html").write_bytes(b"<html>")
    (app / "pages" / "css").mkdir()
    (app / "pages" / "css" / "a.css").write_bytes(b"a{}")
    m = {"name": "alpha", "version": "0.1.0", "required_abi_version": 1, "permissions": 32,
         "data": [{"src": "greeting.txt"}, {"src": "pages", "dst": "www"}]}
    (app / "duneos.yaml").write_text(yaml.safe_dump(m))

    manifests = {"alpha": (app, m)}
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(system, "DUNEOS_ROOT", root)
    monkeypatch.setattr(flashimg, "_manifests_by_name", lambda: manifests)
    monkeypatch.setattr(system, "_app_map", lambda: {"alpha": app})
    monkeypatch.setattr(requires, "warn_unmet", lambda *a: None)
    monkeypatch.setattr(requires, "load_board_cfg", lambda *a: {})
    return {"root": root, "app": app, "manifests": manifests}


def _profile(**keys) -> dict:
    profile = {"name": "p", "board": BOARD, "apps_flash": [], "apps_sd": [],
               "init_flash": [], "init_sd": [], "data_on_sd": []}
    profile.update(keys)
    return profile


def _members(root: Path) -> list[str]:
    return sorted(p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file())


SHIPPED = ["share/alpha/greeting.txt", "share/alpha/www/css/a.css", "share/alpha/www/index.html"]


def _same_bytes(tree, root: Path) -> None:
    app = tree["app"]
    assert (root / "share/alpha/greeting.txt").read_bytes() == (app / "greeting.txt").read_bytes()
    assert (root / "share/alpha/www/index.html").read_bytes() == b"<html>"
    assert (root / "share/alpha/www/css/a.css").read_bytes() == b"a{}"


# --- flash placement -------------------------------------------------------------

def test_a_flash_app_puts_its_data_in_the_sysbin_image(tree, tmp_path):
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile(apps_flash=["alpha"]), no_init=True)
    assert [m for m in _members(staging) if m.startswith("share/alpha/")] == SHIPPED
    _same_bytes(tree, staging)
    assert (staging / "bin" / "alpha.dap").is_file()


def test_data_on_sd_keeps_a_flash_apps_data_out_of_the_sysbin(tree, tmp_path):
    profile = _profile(apps_flash=["alpha"], data_on_sd=["alpha"])
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, profile, no_init=True)
    assert not (staging / "share" / "alpha").exists()
    assert (staging / "bin" / "alpha.dap").is_file()

    sd = tmp_path / "sd"
    flashimg.stage_sd_tree(profile, sd, lambda stage: None)
    assert [m for m in _members(sd) if m.startswith("share/alpha/")] == SHIPPED
    _same_bytes(tree, sd)


# --- SD placement ----------------------------------------------------------------

def _stage_apps_of(tree, profile):
    def stage_apps(stage: Path) -> None:
        for _ in profile["apps_sd"]:
            assert deploy.deploy_single(tree["app"], stage, False, board=BOARD)
    return stage_apps


def test_an_sd_app_puts_its_data_under_share_on_the_card_and_nothing_in_the_sysbin(
        tree, tmp_path):
    profile = _profile(apps_sd=["alpha"])
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, profile, no_init=True)
    assert not (staging / "share" / "alpha").exists()
    assert not (staging / "bin" / "alpha.dap").exists()

    sd = tmp_path / "sd"
    flashimg.stage_sd_tree(profile, sd, _stage_apps_of(tree, profile))
    assert [m for m in _members(sd) if m.startswith("share/alpha/")] == SHIPPED
    assert (sd / "apps" / "alpha.dap").is_file()
    _same_bytes(tree, sd)


def test_deploy_of_one_app_writes_share_and_nothing_at_the_old_place(tree, tmp_path):
    sd = tmp_path / "sd"
    sd.mkdir()
    assert deploy.deploy_single(tree["app"], DirTarget(sd), False, board=BOARD)
    assert _members(sd) == ["apps/alpha.dap"] + SHIPPED
    assert not (sd / "alpha").exists()


def test_the_release_sd_tree_carries_the_data(tree, tmp_path):
    profile = _profile(apps_sd=["alpha"])
    out = tmp_path / "out" / BOARD
    release.package_release(
        out, BOARD, "9.8.7", "esp32s3", b"\xaa" * 64, [],
        stage_sd=lambda s, apps: flashimg.stage_sd_tree(
            profile, s, lambda st: (apps(st), _stage_apps_of(tree, profile)(st))))
    with zipfile.ZipFile(out / f"duneos-{BOARD}-v9.8.7-sd.zip") as zf:
        names = set(zf.namelist())
    assert set(SHIPPED) <= names


def test_a_release_catalogue_app_gets_its_data_on_the_card(tree, tmp_path):
    def put_catalogue(stage: Path) -> None:
        (stage / "apps").mkdir(parents=True)
        (stage / "apps" / "alpha.dap").write_bytes(b"dap")

    sd = tmp_path / "sd"
    flashimg.stage_sd_tree(_profile(), sd, put_catalogue)
    assert set(SHIPPED) <= set(_members(sd))


def test_an_sd_app_the_deploy_could_not_stage_gets_no_data(tree, tmp_path):
    sd = tmp_path / "sd"
    flashimg.stage_sd_tree(_profile(apps_sd=["alpha"]), sd, lambda stage: None)
    assert not (sd / "share" / "alpha").exists()


# --- reserved names --------------------------------------------------------------

def test_what_the_stagers_write_directly_under_share_is_reserved_or_an_app(tree, tmp_path):
    profile = _profile(apps_flash=["alpha"], data_on_sd=[])
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, profile, no_init=True)
    sd = tmp_path / "sd"
    flashimg.stage_sd_assets(sd, BOARD, profile)
    flashimg.stage_sd_data(sd, _profile(data_on_sd=["alpha"]))

    seen = set()
    for root in (staging, sd):
        seen |= {p.name for p in (root / "share").iterdir()}
    assert "alpha" in seen and "icons" in seen
    assert seen - {"alpha"} <= RESERVED_SHARE_NAMES, seen


# --- the sysbin gate counts the data ----------------------------------------------

def _free_blocks(tree, tmp_path, profile, capacity):
    staging = tmp_path / "probe"
    flashimg._stage(staging, BOARD, profile)
    used, total = flashimg.pack_usage(staging, capacity)
    return total - used, total


def _set_data_size(tree, size: int) -> None:
    (tree["app"] / "big.bin").write_bytes(b"\xa5" * size)
    tree["manifests"]["alpha"][1]["data"] = [{"src": "big.bin"}]


def test_the_size_gate_passes_small_data_and_warns_on_data_that_crosses_the_margin(
        tree, tmp_path, capsys):
    capacity = 128 * flashimg._LFS_BLOCK_SIZE
    (tree["root"] / "boards" / BOARD / "partitions.csv").write_text(
        f"# Name, Type, SubType, Offset, Size\nsysbin, data, spiffs, 0x10000, {capacity}\n")
    profile = _profile(apps_flash=["alpha"])

    _set_data_size(tree, 1000)
    assert system.check_profile_sysbin(profile) == 0

    free, total = _free_blocks(tree, tmp_path, profile, capacity)
    need = system.margin_blocks(total)
    assert free >= need
    _set_data_size(tree, (free - need + 1) * flashimg._LFS_BLOCK_SIZE)
    capsys.readouterr()
    assert system.check_profile_sysbin(profile) == 0
    assert "below the" in capsys.readouterr().out


def test_the_size_report_names_each_apps_data_bytes_and_placement(tree, capsys):
    system.report_data_sizes(_profile(apps_flash=["alpha"]))
    out = capsys.readouterr().out
    assert "alpha" in out and "sysbin" in out
    assert system.data_sizes(_profile(apps_flash=["alpha"])) == [
        ("alpha", len(LOREM) + len(b"<html>") + len(b"a{}"), "sysbin")]
    assert system.data_sizes(_profile(apps_flash=["alpha"], data_on_sd=["alpha"]))[0][2] == "sd"
    assert system.data_sizes(_profile(apps_sd=["alpha"]))[0][2] == "sd"
    assert manifest.data_placement(_profile(), "alpha") is None
