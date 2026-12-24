"""LINUX-05A — every image carries /etc/os-release: `os-release(5)` keys, the profile as VARIANT_ID."""

import re
from pathlib import Path

from dbt import flashimg, release
from dbt.tests.test_flashimg_profile import BOARD, _fake_apps, _profile, _rooted

REPO_ROOT = Path(__file__).resolve().parents[3]


def _keys(text: str) -> dict[str, str]:
    return dict(line.split("=", 1) for line in text.splitlines())


def test_the_text_has_the_five_keys_and_the_version_of_abi_h():
    abi = (REPO_ROOT / "kernel" / "duneos_kernel" / "include" / "duneos" / "abi.h").read_text()
    version = re.search(r'#\s*define\s+DUNEOS_VERSION_STRING\s+"([^"]+)"', abi).group(1)
    keys = _keys(flashimg.os_release_text("cardputer-full"))
    assert set(keys) == {"NAME", "ID", "VERSION_ID", "PRETTY_NAME", "VARIANT_ID"}
    assert keys["ID"] == "duneos"
    assert keys["VERSION_ID"] == f'"{version}"'
    assert keys["VARIANT_ID"] == "cardputer-full"
    assert version in keys["PRETTY_NAME"] and "cardputer-full" in keys["PRETTY_NAME"]


def test_stage_writes_it_into_etc(monkeypatch, tmp_path):
    _rooted(monkeypatch, tmp_path)
    (tmp_path / "boards" / BOARD).mkdir(parents=True)
    (tmp_path / "boards" / BOARD / "board.yaml").write_text(f"board:\n  name: {BOARD}\n")
    _fake_apps(monkeypatch, tmp_path, {"usb_shell": 128})
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile("p-full", ["usb_shell"]))
    text = (staging / "etc" / "os-release").read_text()
    assert text == flashimg.os_release_text("p-full")
    assert _keys(text)["VARIANT_ID"] == "p-full"
    assert len(text.encode()) < 256, "it must stay an inline file: no block of its own"


def test_the_version_is_the_one_release_reads():
    assert release.read_version(release.ABI_HEADER.read_text()) in flashimg.os_release_text("x")


def _blocks(staging: Path) -> int:
    used = flashimg.pack_usage(staging, 1 << 20)
    assert used is not None
    return used[0]


def _blocks_with_and_without(monkeypatch, tmp_path, etc_files):
    _rooted(monkeypatch, tmp_path)
    board = tmp_path / "boards" / BOARD
    board.mkdir(parents=True)
    (board / "board.yaml").write_text(f"board:\n  name: {BOARD}\n")
    for rel in etc_files:
        (board / "etc" / rel).parent.mkdir(parents=True, exist_ok=True)
        (board / "etc" / rel).write_text("key: value\n")
    _fake_apps(monkeypatch, tmp_path, {"usb_shell": 128})
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile("p-full", ["usb_shell"]))
    with_file = _blocks(staging)
    (staging / "etc" / "os-release").unlink()
    if not etc_files:
        (staging / "etc").rmdir()
    return with_file, _blocks(staging)


def test_a_board_with_an_etc_tree_packs_in_no_more_blocks(monkeypatch, tmp_path):
    # The CardPuter and the T-Embed (the two release images) stage /etc/splash/config.yaml.
    with_file, without = _blocks_with_and_without(monkeypatch, tmp_path, ["splash/config.yaml"])
    assert with_file <= without


def test_a_board_without_etc_pays_only_the_directory_pair(monkeypatch, tmp_path):
    # LittleFS spends one metadata pair (2 blocks) on a directory: the only image that grows is
    # one that had no /etc at all, and none of those is a release image. The path is fixed by
    # os-release(5), so this is a recorded deviation (specs/SPEC-linux-05-remaining-names.md).
    with_file, without = _blocks_with_and_without(monkeypatch, tmp_path, [])
    assert with_file - without == 2
