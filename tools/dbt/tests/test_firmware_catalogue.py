"""PORT-P4-10: firmware/catalogue.yaml is a valid catalogue, and the schema refuses what it must.

Reads the working copy of the tracked catalogue (not a build output); the negative cases build
their own catalogue in tmp_path.
"""

import copy
import shutil
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
try:
    from dbt import firmware
finally:
    sys.path.remove(str(REPO_ROOT / "tools"))

SHA = "a" * 64


def _data():
    return yaml.safe_load((REPO_ROOT / "firmware" / "catalogue.yaml").read_text())


@pytest.fixture
def root(tmp_path):
    (tmp_path / "firmware" / "esp_hosted_slave_c6").mkdir(parents=True)
    (tmp_path / "NOTICE").write_text("notice\n")
    return tmp_path


def _problems(data, root):
    return firmware.validate_catalogue(data, root)


def test_the_tracked_catalogue_is_valid():
    assert firmware.load_catalogue(REPO_ROOT)


def test_it_carries_the_c6_and_the_two_planned_interfaces():
    cat = firmware.load_catalogue(REPO_ROOT)
    assert cat["esp_hosted_slave_c6_sdio"]["status"] == "shipped"
    assert cat["stm32wb_ble_stack"]["status"] == "planned"
    assert cat["stm32wb_ble_stack"]["source"]["kind"] == "blob"
    assert cat["esp_uart_rom"]["status"] == "planned"


def test_the_shipped_entry_is_a_real_hash_of_a_real_size():
    entry = firmware.load_catalogue(REPO_ROOT)["esp_hosted_slave_c6_sdio"]
    assert entry["sha256"] != "0" * 64
    assert 0 < entry["size"] <= entry["max_size"]


def test_a_valid_catalogue_has_no_problem(root):
    assert _problems(_data(), root) == []


@pytest.mark.parametrize("edit,needle", [
    (lambda e: e.update(recovery="maybe"), "recovery"),
    (lambda e: e.update(sha256="xyz"), "sha256"),
    (lambda e: e.update(sha256=SHA, size=10**9), "exceeds max_size"),
    (lambda e: e.update(bogus=1), "unknown key 'bogus'"),
    (lambda e: e.update(version="2.11"), "version"),
    (lambda e: e.update(min_running_version="old"), "min_running_version"),
    (lambda e: e.update(notice="NOPE"), "notice"),
    (lambda e: e.pop("host_components"), "host_components"),
    (lambda e: e.update(status="done"), "status"),
    (lambda e: e["source"].update(recipe="firmware/missing/"), "recipe"),
    (lambda e: e["source"].update(kind="download"), "source.kind"),
])
def test_the_schema_refuses(edit, needle, root):
    data = _data()
    edit(data["images"][0])
    assert any(needle in p for p in _problems(data, root)), _problems(data, root)


def test_a_blob_with_an_image_path_is_refused(root):
    data = _data()
    data["images"][1]["path"] = "firmware/st/stack.bin"
    assert any("never vendored" in p for p in _problems(data, root))


def test_a_blob_must_say_where_it_is_fetched(root):
    data = _data()
    del data["images"][1]["source"]["fetch"]
    assert any("fetch" in p for p in _problems(data, root))


def test_a_duplicate_id_is_refused(root):
    data = _data()
    data["images"].append(copy.deepcopy(data["images"][0]))
    assert any("duplicate id" in p for p in _problems(data, root))


def test_the_notice_names_the_apache_image():
    notice = (REPO_ROOT / "NOTICE").read_text()
    assert "esp_hosted" in notice and "Apache-2.0" in notice
    assert (REPO_ROOT / "LICENSES" / "Apache-2.0.txt").is_file()


def test_the_device_catalogue_is_one_flat_object_per_line():
    cat = firmware.load_catalogue(REPO_ROOT)
    text = firmware.device_catalogue_json([cat["esp_hosted_slave_c6_sdio"]])
    rows = [ln.rstrip(",") for ln in text.splitlines()[1:-1]]
    assert len(rows) == 1
    for field in ("id", "chip", "version", "sha256", "size", "max_size",
                  "min_running_version", "recovery"):
        assert f'"{field}":' in rows[0]
    assert "\n" not in rows[0]
    shutil.rmtree  # keep the import used by fixtures of sibling suites
