"""PORT-P4-10: the companion catalogue and image reach the SD tree and the flash image, and a
wrong image never does.

Everything is built in tmp_path: a stand-in repo root with the catalogue, a recipe directory,
a board and a "built" image (no build output of the real repository is read, LEG-38).
"""

import hashlib
import json
import shutil
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
try:
    from dbt import firmware, flashimg, release
finally:
    sys.path.remove(str(REPO_ROOT / "tools"))

IMAGE = b"\xe9" + bytes(range(1, 200)) * 3
ID = "esp_hosted_slave_c6_sdio"
NAME = f"{ID}-2.11.7.bin"


@pytest.fixture
def root(tmp_path, monkeypatch):
    shutil.copytree(REPO_ROOT / "firmware" / "esp_hosted_slave_c6",
                    tmp_path / "firmware" / "esp_hosted_slave_c6")
    for board in ("guition-jc4880p443c", "m5stack-cardputer"):
        (tmp_path / "boards" / board).mkdir(parents=True)
        shutil.copy(REPO_ROOT / "boards" / board / "board.yaml",
                    tmp_path / "boards" / board / "board.yaml")
    (tmp_path / "NOTICE").write_text("notice\n")
    data = yaml.safe_load((REPO_ROOT / "firmware" / "catalogue.yaml").read_text())
    entry = data["images"][0]
    entry["sha256"] = hashlib.sha256(IMAGE).hexdigest()
    entry["size"] = len(IMAGE)
    (tmp_path / "firmware" / "catalogue.yaml").write_text(yaml.safe_dump(data))
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", tmp_path)
    return tmp_path


def _build(root, data=IMAGE):
    path = root / "build" / "firmware" / ID / "2.11.7" / NAME
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def test_sd_gets_the_catalogue_and_the_image(root, tmp_path):
    _build(root)
    sd = tmp_path / "sd"
    sd.mkdir()
    assert flashimg.stage_companion_tree(sd, "guition-jc4880p443c", "staged") == 2
    assert (sd / "lib" / "firmware" / NAME).read_bytes() == IMAGE
    text = (sd / "lib" / "firmware" / "catalogue.json").read_text()
    assert json.loads(text)["images"][0]["id"] == ID
    assert hashlib.sha256(IMAGE).hexdigest() in text


def test_flash_gets_the_same_files(root, tmp_path):
    _build(root)
    flash = tmp_path / "flash"
    flash.mkdir()
    flashimg.stage_companion_tree(flash, "guition-jc4880p443c", "staged")
    assert (flash / "lib" / "firmware" / NAME).is_file()
    assert (flash / "lib" / "firmware" / "catalogue.json").is_file()


def test_a_board_without_a_companion_gets_nothing(root, tmp_path):
    _build(root)
    sd = tmp_path / "sd"
    sd.mkdir()
    assert flashimg.stage_companion_tree(sd, "m5stack-cardputer", "staged") == 0
    assert list(sd.rglob("*")) == []


def test_a_wrong_image_is_refused_and_nothing_is_written(root, tmp_path, capsys):
    _build(root, IMAGE + b"x")
    sd = tmp_path / "sd"
    sd.mkdir()
    with pytest.raises(SystemExit) as exc:
        flashimg.stage_companion_tree(sd, "guition-jc4880p443c", "staged")
    assert "is not the catalogue's" in str(exc.value)
    assert list(sd.rglob("*")) == []


def test_an_unbuilt_image_is_noted_and_left_out(root, tmp_path, capsys):
    sd = tmp_path / "sd"
    sd.mkdir()
    assert flashimg.stage_companion_tree(sd, "guition-jc4880p443c", "staged") == 1
    assert "not built" in capsys.readouterr().out
    assert not (sd / "lib" / "firmware" / NAME).exists()


def test_release_lists_the_companion_with_hash_licence_and_host_pin(root):
    _build(root)
    board = yaml.safe_load((root / "boards" / "guition-jc4880p443c" / "board.yaml").read_text())
    entries = release.companion_entries(board, root)
    assert len(entries) == 1
    e = entries[0]
    assert e["id"] == ID and e["version"] == "2.11.7"
    assert e["sha256"] == hashlib.sha256(IMAGE).hexdigest()
    assert e["licence"] == "Apache-2.0"
    assert e["host_components"] == {"espressif/esp_hosted": "2.11.7"}
    cardputer = yaml.safe_load((root / "boards" / "m5stack-cardputer" / "board.yaml").read_text())
    assert release.companion_entries(cardputer, root) == []


def test_package_release_carries_the_companions_and_the_notice(tmp_path):
    out = tmp_path / "out" / "guition"
    comp = [{"id": ID, "version": "2.11.7"}]
    release.package_release(out, "guition", "1.0.0", "esp32p4", b"img", [], None, comp)
    index = json.loads((out / "apps" / "index.json").read_text())
    assert index["companions"] == comp
    assert (out / "NOTICE").is_file()


def test_package_release_is_unchanged_without_companions(tmp_path):
    out = tmp_path / "out" / "cardputer"
    release.package_release(out, "cardputer", "1.0.0", "esp32s3", b"img", [], None, [])
    assert "companions" not in json.loads((out / "apps" / "index.json").read_text())
    assert not (out / "NOTICE").exists()
