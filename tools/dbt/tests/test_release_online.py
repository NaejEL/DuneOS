"""SPEC-release-02 — the pure decisions behind the release workflow and the web
flasher: profiles, tag check, assets, notes, the /data guard, the catalogue zip
and the Pages layout. Fakes and tracked files only (LEG-38)."""

import hashlib
import importlib.util
import io
import json
import subprocess
import zipfile
from pathlib import Path

import pytest
import yaml

from dbt import cli, release, release_pages
from dbt.tests.test_release_catalogue import candidate

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARDS = ["m5stack-cardputer", "lilygo-t-embed-cc1101"]
ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"


def tracked_text(path):
    sha = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path],
                         capture_output=True, check=True).stdout.decode().split()[1]
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", sha],
                          capture_output=True, check=True).stdout.decode()


VERSION = release.read_version(tracked_text(ABI_H))


# --- AC3: release profiles -------------------------------------------------

def write_profile(root, name, board):
    path = root / name
    path.mkdir(parents=True)
    (path / "profile.yaml").write_text(yaml.safe_dump({"name": name, "board": board}))


def test_the_real_tree_has_one_release_profile_per_release_board():
    assert release.release_profiles(REPO_ROOT / "profiles") == [
        ("cardputer-release", "m5stack-cardputer"),
        ("t-embed-release", "lilygo-t-embed-cc1101"),
    ]


def test_two_release_profiles_for_one_board_are_refused(tmp_path):
    write_profile(tmp_path, "a-release", "board-x")
    write_profile(tmp_path, "b-release", "board-x")
    write_profile(tmp_path, "c-default", "board-x")
    with pytest.raises(release.DuplicateReleaseBoard, match="a-release.*b-release"):
        release.release_profiles(tmp_path)


# --- AC4: the tag check builds nothing --------------------------------------

def forbidden(name):
    def call(*_a):
        pytest.fail(f"{name} ran in --check-only")
    return call


def no_build_steps():
    return release.Steps(
        check_profile=forbidden("check_profile"),
        build_firmware=forbidden("build_firmware"), build_apps=forbidden("build_apps"),
        build_sysbin=forbidden("build_sysbin"), sysbin_offset=forbidden("sysbin_offset"),
        idf_target=forbidden("idf_target"), active_board=forbidden("active_board"),
        candidates=forbidden("candidates"), partitions_csv=forbidden("partitions_csv"))


def test_check_only_refuses_a_wrong_tag_naming_both_and_builds_nothing(monkeypatch):
    monkeypatch.setattr(release, "make_steps", no_build_steps)
    with pytest.raises(SystemExit) as exc:
        cli.main(["release", "--profile", "cardputer-release", "--tag", "v9.9.9",
                  "--check-only"])
    message = str(exc.value.code)
    assert "v9.9.9" in message and f"v{VERSION}" in message


def test_check_only_accepts_the_matching_tag_and_builds_nothing(monkeypatch):
    monkeypatch.setattr(release, "make_steps", no_build_steps)
    cli.main(["release", "--profile", "cardputer-release", "--tag", f"v{VERSION}",
              "--check-only"])


# --- AC5, AC6: assets and the pre-release rule ------------------------------

def test_release_asset_names_follow_the_documented_pattern():
    assert release.release_asset_names("b", "1.2.3") == {
        "image": "duneos-b-v1.2.3.bin",
        "manifest": "duneos-b-v1.2.3-manifest.json",
        "manifest_update": "duneos-b-v1.2.3-manifest-update.json",
        "apps": "duneos-b-v1.2.3-apps.zip",
        "sums": "duneos-b-v1.2.3-SHA256SUMS",
    }


def test_the_asset_names_of_the_two_release_boards_never_collide():
    names = [n for b in BOARDS for n in release.release_asset_names(b, VERSION).values()]
    assert len(names) == len(set(names)) == 10


def test_a_version_below_one_is_a_prerelease():
    assert release.is_prerelease(VERSION) is True
    assert release.is_prerelease("1.0.0") is False
    assert release.is_prerelease("2.3.4") is False


def test_stage_assets_renames_each_board_to_the_flat_names(tmp_path):
    for board in BOARDS:
        src = tmp_path / "art" / f"release-{board}"
        src.mkdir(parents=True)
        for f in (f"duneos-{board}-v{VERSION}.bin", "manifest.json", "manifest-update.json",
                  f"duneos-{board}-v{VERSION}-apps.zip", "SHA256SUMS"):
            (src / f).write_text(f"{board}/{f}")
    staged = release.stage_assets(tmp_path / "art", tmp_path / "dist", BOARDS, VERSION)
    expected = {n for b in BOARDS for n in release.release_asset_names(b, VERSION).values()}
    assert {p.name for p in staged} == expected == {p.name for p in (tmp_path / "dist").iterdir()}
    assert (tmp_path / "dist" / f"duneos-lilygo-t-embed-cc1101-v{VERSION}-manifest-update.json"
            ).read_text() == "lilygo-t-embed-cc1101/manifest-update.json"


def test_stage_assets_names_the_board_whose_file_is_missing(tmp_path):
    (tmp_path / "art" / "release-board-a").mkdir(parents=True)
    with pytest.raises(release.ReleaseError, match="board-a"):
        release.stage_assets(tmp_path / "art", tmp_path / "dist", ["board-a"], VERSION)


# --- AC7: release notes -----------------------------------------------------

def test_the_notes_are_the_section_up_to_the_next_heading():
    text = "# Changelog\n\n## [Unreleased]\n\nnext\n\n## [1.2.3]\n\n### Added\n\n- a\n- b\n\n## [1.2.2]\n\n- old\n"
    assert release.release_notes(text, "1.2.3") == "### Added\n\n- a\n- b\n"


def test_the_last_section_runs_to_the_end_of_the_text():
    assert release.release_notes("## [1.0.0]\n\nonly\n", "1.0.0") == "only\n"


def test_a_missing_changelog_section_is_refused():
    with pytest.raises(release.ChangelogSectionError, match="1.2.4"):
        release.release_notes("## [1.2.3]\n\nx\n", "1.2.4")


def test_the_tracked_changelog_has_a_0_5_0_section_that_mentions_the_web_flasher():
    notes = release.release_notes(tracked_text("CHANGELOG.md"), VERSION)
    assert notes.strip()
    assert "web flasher" in notes.lower()


# --- AC9: /data is never written by the image -------------------------------

def bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def partition_table(board):
    doc = yaml.safe_load(tracked_text(f"boards/{board}/board.yaml"))
    return bspgen().generate_partitions(doc["board"])


def sysbin_end(csv):
    from dbt.system import parse_csv_int
    for line in csv.splitlines():
        cells = [c.strip() for c in line.split(",")]
        if cells[0] == "sysbin":
            return parse_csv_int(cells[3]) + parse_csv_int(cells[4])
    raise AssertionError("no sysbin row")


@pytest.mark.parametrize("board", BOARDS)
def test_an_image_ending_at_sysbin_fits_and_one_byte_more_does_not(board):
    csv = partition_table(board)
    end = sysbin_end(csv)
    assert release.check_image_fits(csv, end) == end
    with pytest.raises(release.ImageOverlapsUserdata, match="/data"):
        release.check_image_fits(csv, end + 1)


def test_a_table_without_userdata_is_refused():
    with pytest.raises(release.NoUserdataPartition):
        release.check_image_fits("nvs, data, nvs, 0x9000, 0x6000\n", 0x100)


def fake_steps(tmp_path, csv):
    build = tmp_path / "build"
    (build / "bootloader").mkdir(parents=True)
    (build / "partition_table").mkdir()
    (build / "flash_args").write_text(
        "--flash-mode dio --flash-freq 80m --flash-size 8MB\n"
        "0x0 bootloader/bootloader.bin\n0x8000 partition_table/partition-table.bin\n"
        "0x10000 duneos.bin\n")
    (build / "bootloader/bootloader.bin").write_bytes(b"\x01" * 0x100)
    (build / "partition_table/partition-table.bin").write_bytes(b"\x02" * 0x100)
    (build / "duneos.bin").write_bytes(b"\x03" * 0x1000)
    return release.Steps(
        check_profile=lambda p: 0, build_firmware=lambda: build,
        build_apps=lambda p: set(), build_sysbin=lambda p: b"\x04" * 0x400,
        sysbin_offset=lambda board: 0x110000, idf_target=lambda board: "esp32s3",
        active_board=lambda: "some-board", candidates=lambda: [],
        partitions_csv=lambda board: csv)


def test_an_oversized_image_writes_no_manifest(tmp_path):
    steps = fake_steps(tmp_path, "userdata, data, spiffs, 0x20000, 0x1000\n")
    abi = '#define DUNEOS_ABI_VERSION 7\n#define DUNEOS_VERSION_STRING "1.7.3"\n'
    profile = {"name": "p", "board": "some-board", "apps_flash": []}
    with pytest.raises(release.ImageOverlapsUserdata):
        release.run_release(profile, None, tmp_path / "out", steps, abi,
                            "## [1.7.3]\n")
    assert not list((tmp_path / "out").rglob("manifest*.json"))


# --- AC10: the catalogue zip -------------------------------------------------

def test_the_zip_holds_the_catalogue_with_apps_paths_and_the_sums_cover_it(tmp_path):
    cands = [candidate(tmp_path, "zeta"), candidate(tmp_path, "alpha")]
    out = tmp_path / "out" / "some-board"
    release.package_release(out, "some-board", "9.8.7", "esp32s3", b"\xaa" * 64,
                            release.select_catalogue(cands, []))
    zip_path = out / "duneos-some-board-v9.8.7-apps.zip"
    with zipfile.ZipFile(zip_path) as zf:
        names = zf.namelist()
        assert sorted(names) == ["apps/alpha.dap", "apps/index.json", "apps/index.md",
                                 "apps/zeta.dap"]
        assert not [n for n in names if n.startswith("/") or ".." in n.split("/")]
        for n in names:
            assert zf.read(n) == (out / n).read_bytes()
    sums = (out / "SHA256SUMS").read_text()
    assert "manifest-update.json" in sums and zip_path.name in sums
    for line in sums.splitlines():
        digest, _, rel = line.partition("  ")
        assert hashlib.sha256((out / rel).read_bytes()).hexdigest() == digest


def test_the_zip_is_the_same_bytes_on_every_run(tmp_path):
    apps = tmp_path / "apps"
    apps.mkdir()
    (apps / "a.dap").write_bytes(b"a")
    assert release.apps_zip(apps) == release.apps_zip(apps)


# --- AC11: the Pages layout --------------------------------------------------

def rel(tag, boards=BOARDS, draft=False, drop=None):
    names = [n for b in boards for n in release.release_asset_names(b, tag[1:]).values()]
    return {"tagName": tag, "isDraft": draft, "isPrerelease": True,
            "assets": [{"name": n} for n in names if n != drop]}


def test_the_newest_non_draft_release_wins_by_version_not_by_order():
    releases = [rel(f"v{VERSION}"), rel("v0.10.0"), rel("v0.9.0"), rel("v9.0.0", draft=True),
                {"tagName": "nightly", "isDraft": False}]
    assert release_pages.select_release(releases)["tagName"] == "v0.10.0"
    assert release_pages.select_release([]) is None
    assert release_pages.select_release([rel("v1.0.0", draft=True)]) is None


def test_the_layout_maps_every_asset_to_its_page_path():
    layout = dict(release_pages.pages_layout(rel(f"v{VERSION}"), BOARDS))
    for b in BOARDS:
        n = release.release_asset_names(b, VERSION)
        assert layout[n["image"]] == f"flash/{b}/duneos-{b}-v{VERSION}.bin"
        assert layout[n["manifest"]] == f"flash/{b}/manifest.json"
        assert layout[n["manifest_update"]] == f"flash/{b}/manifest-update.json"
        assert layout[n["apps"]] == f"flash/{b}/apps.zip"
        assert layout[n["sums"]] == f"flash/{b}/SHA256SUMS"
    assert len(layout) == 10


def test_a_release_missing_an_asset_is_refused_naming_board_and_asset():
    gone = release.release_asset_names("lilygo-t-embed-cc1101", VERSION)["apps"]
    with pytest.raises(release_pages.MissingAsset) as exc:
        release_pages.pages_layout(rel(f"v{VERSION}", drop=gone), BOARDS)
    assert "lilygo-t-embed-cc1101" in str(exc.value) and gone in str(exc.value)


def test_with_no_release_the_entry_point_succeeds_and_writes_nothing(tmp_path):
    site = tmp_path / "site"
    site.mkdir()
    code = release_pages.main(
        ["--site", str(site), "--repo", "o/r"], list_releases=lambda repo: [],
        view_release=lambda *a: pytest.fail("viewed"),
        download=lambda *a: pytest.fail("downloaded"),
        profiles_root=REPO_ROOT / "profiles")
    assert code == 0 and list(site.iterdir()) == []


def test_the_entry_point_downloads_the_newest_release_into_flash(tmp_path):
    site = tmp_path / "site"
    got = []
    code = release_pages.main(
        ["--site", str(site), "--repo", "o/r"],
        list_releases=lambda repo: [rel(f"v{VERSION}", draft=True), rel("v0.4.0")],
        view_release=lambda repo, tag: rel(tag),
        download=lambda repo, tag, asset, dest: got.append((tag, asset, dest)),
        profiles_root=REPO_ROOT / "profiles")
    assert code == 0
    assert {t for t, _a, _d in got} == {"v0.4.0"}
    assert (site / "flash" / "m5stack-cardputer" / "manifest-update.json") in {d for *_x, d in got}


# --- AC13, AC14: the page ----------------------------------------------------

import posixpath  # noqa: E402
import re  # noqa: E402

PAGE = "docs/user/web-flash.md"


def resolves_to(href):
    return posixpath.normpath(posixpath.join("user/web-flash/", href))


def test_the_page_is_in_the_nav_under_the_user_guide():
    nav = yaml.safe_load(tracked_text("mkdocs.yml").replace("!!python/name:pymdownx.superfences.fence_code_format", "x"))["nav"]
    user = next(v for e in nav for k, v in e.items() if k == "User guide")
    assert {"Flash from your browser": "user/web-flash.md"} in user


def test_the_page_pins_esp_web_tools_to_an_exact_version():
    page = tracked_text(PAGE)
    scripts = re.findall(r'<script type="module" src="([^"]+)"', page)
    assert len(scripts) == 1
    assert re.search(r"esp-web-tools@\d+\.\d+\.\d+/", scripts[0])


def test_the_page_has_four_buttons_whose_manifests_resolve_under_site_flash():
    page = tracked_text(PAGE)
    manifests = re.findall(r'<esp-web-install-button manifest="([^"]+)"', page)
    assert sorted(resolves_to(m) for m in manifests) == sorted(
        f"flash/{b}/{f}" for b in BOARDS for f in ("manifest.json", "manifest-update.json"))


def test_the_page_links_each_catalogue_zip():
    hrefs = {resolves_to(h) for h in re.findall(r'<a href="([^"]+apps\.zip)"', tracked_text(PAGE))}
    assert hrefs == {f"flash/{b}/apps.zip" for b in BOARDS}


@pytest.mark.parametrize("needle", ["Chromium", "erases", "/data", "download mode", "ABI"])
def test_the_page_carries_the_warnings(needle):
    assert needle in tracked_text(PAGE)


def test_the_pinned_version_in_the_page_is_the_one_the_dev_doc_names():
    version = re.search(r"esp-web-tools@(\d+\.\d+\.\d+)/", tracked_text(PAGE)).group(1)
    assert version in tracked_text("docs/dev/release.md")


def test_the_home_page_does_not_announce_the_flasher():
    home = tracked_text("docs/index.md").lower()
    assert "web-flash" not in home and "flash from your browser" not in home


def test_the_flashing_guide_points_to_the_page_and_no_longer_says_planned():
    text = tracked_text("docs/user/flashing.md")
    assert "web-flash.md" in text
    assert "web flasher that need no build tools are planned" not in text
