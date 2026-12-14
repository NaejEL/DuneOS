"""SPEC-release-03 — every release under flash/<version>/<board>/, the generated
index the flash form reads, the aliases of the newest release, and the static
check that the page and its script name no version and no board. Fake `gh`
data, no network."""

import json
import re
from pathlib import Path

import pytest

from dbt import release, release_pages

REPO_ROOT = Path(__file__).resolve().parents[3]
CARD = "m5stack-cardputer"
TEMBED = "lilygo-t-embed-cc1101"
BOTH = [CARD, TEMBED]


def fake_release(version, boards=BOTH, *, pre=False, draft=False, date="2026-01-02"):
    tag = f"v{version}"
    names = [n for b in boards for n in release.release_asset_names(b, version).values()]
    return {"tagName": tag, "isDraft": draft, "isPrerelease": pre,
            "publishedAt": f"{date}T10:00:00Z", "assets": [{"name": n} for n in names]}


def fake_download(repo, tag, asset, dest):
    version = tag[1:]
    for board in BOTH:
        names = release.release_asset_names(board, version)
        for role, name in names.items():
            if name != asset:
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            if role in ("manifest", "manifest_update"):
                body = release.web_tools_manifest(
                    board, version, "esp32s3", update=role == "manifest_update")
                dest.write_text(json.dumps(body))
            else:
                dest.write_bytes(f"{tag}:{asset}".encode())
            return
    pytest.fail(f"unexpected asset {asset}")


RELEASES = [
    fake_release("0.4.0", [CARD], date="2026-11-01"),
    fake_release("0.10.0", pre=True, date="2026-12-20"),
    fake_release("0.8.3", date="2026-12-14"),
    fake_release("0.6.0", draft=True),
    {"tagName": "nightly", "isDraft": False, "isPrerelease": False, "assets": []},
]


def run(tmp_path, releases=RELEASES):
    site = tmp_path / "site"
    by_tag = {r["tagName"]: r for r in releases}
    code = release_pages.main(
        ["--site", str(site), "--repo", "o/r"],
        list_releases=lambda repo: [{k: v for k, v in r.items() if k != "assets"}
                                    for r in releases],
        view_release=lambda repo, tag: dict(by_tag[tag]),
        download=fake_download,
        profiles_root=REPO_ROOT / "profiles", boards_root=REPO_ROOT / "boards")
    assert code == 0
    return site, json.loads((site / "flash" / "index.json").read_text())


def test_every_release_is_laid_out_under_its_version_and_board(tmp_path):
    site, _index = run(tmp_path)
    files = {"manifest.json", "manifest-update.json", "apps.zip", "SHA256SUMS"}
    for version, boards in (("0.10.0", BOTH), ("0.8.3", BOTH), ("0.4.0", [CARD])):
        for b in boards:
            d = site / "flash" / version / b
            assert {p.name for p in d.iterdir()} == files | {release.image_name(b, version)}
    assert not (site / "flash" / "0.4.0" / TEMBED).exists()
    assert not (site / "flash" / "0.6.0").exists()


def test_the_index_lists_versions_newest_first_with_their_flags(tmp_path):
    _site, index = run(tmp_path)
    assert [v["version"] for v in index["versions"]] == ["0.10.0", "0.8.3", "0.4.0"]
    top = index["versions"][0]
    assert top["tag"] == "v0.10.0" and top["prerelease"] is True
    assert top["date"] == "2026-12-20"
    assert top["url"] == "https://github.com/o/r/releases/tag/v0.10.0"
    assert index["versions"][1]["date"] == "2026-12-14"


def test_the_index_gives_each_existing_pair_its_manifests_and_catalogue(tmp_path):
    _site, index = run(tmp_path)
    old = index["versions"][2]["boards"]
    assert list(old) == [CARD]
    assert old[CARD] == {
        "manifest": f"0.4.0/{CARD}/manifest.json",
        "manifest_update": f"0.4.0/{CARD}/manifest-update.json",
        "apps": f"0.4.0/{CARD}/apps.zip",
        "sums": f"0.4.0/{CARD}/SHA256SUMS",
    }
    assert set(index["versions"][0]["boards"]) == set(BOTH)


def test_the_index_boards_carry_name_note_and_chip(tmp_path):
    _site, index = run(tmp_path)
    by_id = {b["id"]: b for b in index["boards"]}
    assert set(by_id) == set(BOTH)
    for b in by_id.values():
        assert b["name"] and b["note"] and b["chip"] == "ESP32-S3"
    assert "download mode" in by_id[CARD]["note"]


def test_the_t_embed_note_names_the_knob_button_and_download_mode():
    note = release_pages.BOARD_INFO["lilygo-t-embed-cc1101"][1]
    assert "knob" in note and "download mode" in note
    assert "No button sequence" not in note


def test_a_board_without_a_display_entry_shows_its_id(tmp_path):
    entry = release_pages.board_entry("unlisted-board", tmp_path)
    assert entry == {"id": "unlisted-board", "name": "unlisted-board", "note": "", "chip": ""}


def test_the_newest_release_is_also_served_at_the_old_board_paths(tmp_path):
    site, index = run(tmp_path)
    newest = index["versions"][0]["version"]
    for b in BOTH:
        for f in (site / "flash" / newest / b).iterdir():
            alias = site / "flash" / b / f.name
            assert alias.read_bytes() == f.read_bytes()


def test_every_manifest_part_resolves_inside_the_laid_out_tree(tmp_path):
    site, _index = run(tmp_path)
    root = (site / "flash").resolve()
    manifests = list(root.rglob("manifest*.json"))
    assert len(manifests) == (5 + 2) * 2
    for m in manifests:
        for build in json.loads(m.read_text())["builds"]:
            for part in build["parts"]:
                target = (m.parent / part["path"]).resolve()
                assert target.is_file() and root in target.parents


def test_every_index_path_exists_under_flash(tmp_path):
    site, index = run(tmp_path)
    for v in index["versions"]:
        for files in v["boards"].values():
            for rel_path in files.values():
                assert (site / "flash" / rel_path).is_file()


def test_with_only_a_prerelease_it_is_still_offered(tmp_path):
    _site, index = run(tmp_path, [fake_release("0.8.3", pre=True)])
    assert [(v["version"], v["prerelease"]) for v in index["versions"]] == [("0.8.3", True)]


def test_with_only_drafts_the_index_is_empty(tmp_path):
    _site, index = run(tmp_path, [fake_release("0.8.3", draft=True)])
    assert index == {"boards": [], "versions": []}


def test_a_release_with_no_board_assets_is_left_out(tmp_path):
    _site, index = run(tmp_path, [fake_release("0.8.3"), fake_release("0.4.0", [])])
    assert [v["version"] for v in index["versions"]] == ["0.8.3"]


def test_a_half_published_board_fails_the_run(tmp_path):
    broken = fake_release("0.8.3")
    broken["assets"] = [a for a in broken["assets"] if not a["name"].endswith("apps.zip")
                        or CARD not in a["name"]]
    code = release_pages.main(
        ["--site", str(tmp_path / "site"), "--repo", "o/r"],
        list_releases=lambda repo: [broken], view_release=lambda r, t: broken,
        download=fake_download, profiles_root=REPO_ROOT / "profiles",
        boards_root=REPO_ROOT / "boards")
    assert code == 1


# --- the page and its script name no version and no board ---------------------

def worktree_text(path):
    return (REPO_ROOT / path).read_text(encoding="utf-8")


@pytest.mark.parametrize("path", ["docs/user/web-flash.md", "docs/javascripts/flash.js"])
def test_the_flash_page_and_script_hard_code_no_version_and_no_board(path):
    text = re.sub(r"esp-web-tools@\d+\.\d+\.\d+", "esp-web-tools@PIN", worktree_text(path))
    assert not re.search(r"\d+\.\d+\.\d+", text)
    boards = {b for _p, b in release.release_profiles(REPO_ROOT / "profiles")} | set(BOTH)
    for board in boards:
        assert board not in text
