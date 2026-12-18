"""RELEASE-04 — the release zip and `dbt system deploy` stage one SD tree on the PC.

Everything is built under tmp_path; only tracked files are read.
"""

import shutil
import sys
import zipfile
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, cli, flashimg, release, system  # noqa: E402
from dbt.tests.icon_tree import link_icon_sources, write_board  # noqa: E402

BOARD = "tb-splash"
SNAKE_ICON = f"share/icons/dune/{board_facts.icon_sizes_for_screen(240, 135)[0]}/snake_icon.dr"


def _tree(tmp_path: Path, monkeypatch) -> dict:
    from PIL import Image

    root = tmp_path / "root"
    write_board(root, BOARD, 135)
    link_icon_sources(root)
    splash = root / "boards" / BOARD / "etc" / "splash"
    splash.mkdir(parents=True)
    Image.new("RGB", (64, 32), (200, 100, 20)).save(splash / "logo.png")
    (root / "apps" / "snake").mkdir(parents=True)
    svg = (REPO_ROOT / "apps" / "user" / "snake" / "icon.svg").read_text(encoding="utf-8")
    manifests = {"snake": (root / "apps" / "snake",
                           {"name": "snake", "icon": "snake_icon",
                            "category": "games", "icon_svg": svg})}
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(flashimg, "_manifests_by_name", lambda: manifests)
    return {"root": root}


def _profile() -> dict:
    return {"name": "p", "board": BOARD, "apps_flash": ["snake"], "apps_sd": [],
            "init_flash": [], "init_sd": []}


def _members(stage: Path) -> list[str]:
    return sorted(p.relative_to(stage).as_posix() for p in stage.rglob("*") if p.is_file())


def _put_apps(stage: Path) -> None:
    (stage / "apps").mkdir()
    (stage / "apps" / "a.dap").write_bytes(b"a")


def test_the_zip_members_equal_the_staged_tree_and_hold_the_splash_logo(
        tmp_path, monkeypatch):
    _tree(tmp_path, monkeypatch)
    profile = _profile()

    stage = tmp_path / "stage"
    flashimg.stage_sd_tree(profile, stage, _put_apps)

    out = tmp_path / "out" / BOARD
    release.package_release(
        out, BOARD, "9.8.7", "esp32s3", b"\xaa" * 64, [],
        stage_sd=lambda s, apps: flashimg.stage_sd_tree(profile, s, apps))
    with zipfile.ZipFile(out / f"duneos-{BOARD}-v9.8.7-sd.zip") as zf:
        names = zf.namelist()

    assert "etc/splash/logo.dr" in names
    assert SNAKE_ICON in names
    assert "share/icons/dune/%d/application.dr" % board_facts.icon_sizes_for_screen(240, 135)[0] in names
    assert not [n for n in names if n.lower().endswith(".png")]
    assert not [n for n in names if n.startswith("/") or ".." in n.split("/")]
    assert [n for n in sorted(names) if not n.startswith("apps/")] == [
        n for n in _members(stage) if not n.startswith("apps/")]
    assert {"apps/index.json", "apps/index.md"} <= set(names)
    assert ".dbt-deploy.json" not in names


def _real_release_profiles() -> list[tuple[str, str]]:
    return release.release_profiles(REPO_ROOT / "profiles")


def test_every_released_board_has_a_release_profile():
    boards = {board for _p, board in _real_release_profiles()}
    assert {"m5stack-cardputer", "lilygo-t-embed-cc1101"} <= boards


@pytest.mark.parametrize("board", ["m5stack-cardputer", "lilygo-t-embed-cc1101"])
def test_each_released_board_zip_matches_deploy_staging_and_holds_the_logo(
        tmp_path, monkeypatch, board):
    import yaml

    profile_name = dict((b, p) for p, b in _real_release_profiles())[board]
    profile = yaml.safe_load(
        (REPO_ROOT / "profiles" / profile_name / "profile.yaml").read_text(encoding="utf-8"))
    assert profile["board"] == board

    root = tmp_path / "root"
    splash = root / "boards" / board / "etc" / "splash"
    splash.mkdir(parents=True)
    shutil.copy2(REPO_ROOT / "boards" / board / "etc" / "splash" / "logo.png",
                 splash / "logo.png")
    shutil.copy2(REPO_ROOT / "boards" / board / "board.yaml", root / "boards" / board)
    link_icon_sources(root)
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(flashimg, "_manifests_by_name", lambda: {})

    deploy_stage = tmp_path / "deploy"
    flashimg.stage_sd_tree(profile, deploy_stage, _put_apps)

    out = tmp_path / "out" / board
    release.package_release(
        out, board, "9.8.7", "esp32s3", b"\xaa" * 64, [],
        stage_sd=lambda s, apps: flashimg.stage_sd_tree(profile, s, apps))
    with zipfile.ZipFile(out / f"duneos-{board}-v9.8.7-sd.zip") as zf:
        names = zf.namelist()

    assert "etc/splash/logo.dr" in names
    assert any(n.startswith("share/icons/dune/") and n.endswith("/application.dr")
               for n in names)
    assert not [n for n in names if n.lower().endswith(".png")]
    # apps/ is the caller's input: deploy stages apps_sd, the release the catalogue.
    assert [n for n in sorted(names) if not n.startswith("apps/")] == [
        n for n in _members(deploy_stage) if not n.startswith("apps/")]


def test_pages_layout_accepts_a_release_published_with_apps_zip_only():
    from dbt import release_pages

    boards = ["m5stack-cardputer", "lilygo-t-embed-cc1101"]
    assets = []
    for board in boards:
        stem = f"duneos-{board}-v7.7.7"
        assets += [f"{stem}.bin", f"{stem}-manifest.json",
                   f"{stem}-manifest-update.json", f"{stem}-apps.zip",
                   f"{stem}-SHA256SUMS"]
    release_json = {"tagName": "v7.7.7", "assets": [{"name": a} for a in assets]}

    layout = dict(release_pages.pages_layout(release_json, boards))

    for board in boards:
        stem = f"duneos-{board}-v7.7.7"
        assert layout[f"{stem}-apps.zip"] == f"flash/7.7.7/{board}/sd.zip"
        assert len(layout) == 5 * len(boards)


def test_the_staging_directory_never_holds_a_png(tmp_path, monkeypatch):
    _tree(tmp_path, monkeypatch)
    stage = tmp_path / "stage"
    flashimg.stage_sd_tree(_profile(), stage, _put_apps)
    assert not list(stage.rglob("*.png"))
    assert (stage / "etc" / "splash" / "logo.dr").is_file()


def test_the_asset_names_carry_the_sd_zip_and_no_apps_zip():
    names = release.release_asset_names("b", "1.2.3")
    assert names["sd"] == "duneos-b-v1.2.3-sd.zip"
    assert "apps" not in names


def test_deploy_to_a_card_that_vanishes_names_the_file_without_a_traceback(
        tmp_path, monkeypatch, capsys):
    _tree(tmp_path, monkeypatch)
    profile = _profile()
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", profile))
    monkeypatch.setattr(system, "_app_map", lambda: {})
    sd = tmp_path / "sd"
    sd.mkdir()
    real_copy2 = shutil.copy2
    written = []

    def drop_after_first(src, dst, **kw):
        real_copy2(src, dst, **kw)
        if Path(dst).is_relative_to(sd):
            assert Path(src).suffix.lower() != ".png"
            written.append(Path(dst).name)
            shutil.rmtree(sd)

    monkeypatch.setattr(shutil, "copy2", drop_after_first)

    class Args:
        sd_path = str(sd)
        profile = "p"

    with pytest.raises(SystemExit) as exc:
        cli.cmd_system_deploy(Args())

    assert isinstance(exc.value.code, str)
    assert "share/icons/" in exc.value.code
    assert "Traceback" not in capsys.readouterr().err
    assert written == ["logo.dr"]
