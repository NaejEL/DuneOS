"""WIFI-BLOB-01 AC1/AC2 — third_party/DEPENDENCIES.yaml agrees with the tree.

The tree is read from the git index (LEG-38). Each rule has a negative case built
in `tmp_path` or from a constructed entry list.
"""

import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import deps  # noqa: E402

EXPECTED = {
    "cjson", "littlefs", "fatfs", "p256-m", "tlsf", "picolibc", "nanosvg", "esp-idf", "esp-lwip", "espressif-mbedtls",
    "esp-idf-freertos", "freertos-kernel", "esp32-wifi-lib", "esp-phy-lib", "esp-coex-lib", "wpa_supplicant",
    "pico-sdk", "tinyusb",
}


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    entry = git("ls-files", "-s", "--", path).split()
    if not entry:
        return None
    return git("cat-file", "blob", entry[1])


def index_inputs():
    tracked = git("ls-files").split("\n")
    gitlinks = {}
    for line in git("ls-files", "-s").splitlines():
        mode, sha, _stage, path = line.replace("\t", " ").split(" ", 3)
        if mode == "160000":
            gitlinks[path] = sha
    return dict(
        submodule_paths=deps.parse_gitmodules(blob(".gitmodules") or ""),
        gitlinks=gitlinks,
        yml_texts={p: blob(p) for p in tracked if p.endswith("idf_component.yml")},
        tracked=tracked,
        read=blob,
    )


@pytest.fixture(scope="module")
def entries():
    return deps.parse_manifest(blob(deps.MANIFEST_PATH))


@pytest.fixture()
def inputs():
    return index_inputs()


def constructed(tmp_path, entries):
    """Write `entries` as a manifest under tmp_path and load it with the real parser."""
    path = tmp_path / "DEPENDENCIES.yaml"
    path.write_text(yaml.safe_dump({"dependencies": [dict(e) for e in entries]}))
    return deps.parse_manifest(path.read_text())


def entry(entries, name):
    return dict(next(e for e in entries if e["name"] == name))


def test_manifest_lists_every_dependency_once(entries):
    assert {e["name"] for e in entries} == EXPECTED
    assert len(entries) == len(EXPECTED)


def test_manifest_agrees_with_the_index(entries, inputs):
    assert deps.check_index(entries, **inputs) == []


def test_missing_field_is_named(entries, tmp_path):
    broken = [dict(e) for e in entries]
    del broken[0]["license"]
    loaded = constructed(tmp_path, broken)
    assert any("missing field `license`" in p for p in deps.check_fields(loaded))


def test_gitlink_mismatch_fails(entries, inputs, tmp_path):
    changed = [dict(e) for e in entries]
    for e in changed:
        if e["name"] == "cjson":
            e["commit"] = "0" * 40
    problems = deps.check_gitlinks(constructed(tmp_path, changed), inputs["submodule_paths"], inputs["gitlinks"])
    assert any("cjson" in p and "differs" in p for p in problems)


def test_submodule_without_entry_fails(entries, inputs, tmp_path):
    problems = deps.check_gitlinks(
        constructed(tmp_path, [e for e in entries if e["name"] != "littlefs"]),
        inputs["submodule_paths"], inputs["gitlinks"])
    assert any("third_party/littlefs" in p for p in problems)


# No component of the tree comes from the component manager any more: both sides are made here.
PINNED = {"platform/x/idf_component.yml": 'dependencies:\n  vendor/part:\n    version: "==1.2.3"\n'}


def test_component_pin_mismatch_fails(entries, tmp_path):
    for version, bad in (("1.2.3", False), ("1.2.4", True)):
        part = {**entry(entries, "pico-sdk"), "name": "part", "component": "vendor/part", "version": version}
        problems = deps.check_component_pins(constructed(tmp_path, [part]), PINNED)
        assert any("vendor/part" in p for p in problems) == bad


def test_unrecorded_pin_fails(entries, tmp_path):
    problems = deps.check_component_pins(constructed(tmp_path, entries), PINNED)
    assert any("vendor/part" in p for p in problems)


def test_tracked_file_under_pristine_path_fails(entries, tmp_path):
    problems = deps.check_no_tracked_files(
        constructed(tmp_path, entries), ["third_party/cjson", "third_party/cjson/cJSON.c"])
    assert any("cjson" in p for p in problems)


def test_a_copy_that_is_not_the_recorded_file_fails(entries, inputs, tmp_path):
    fat = constructed(tmp_path, [entry(entries, "fatfs")])
    assert deps.check_copies(fat, inputs["tracked"], blob) == []
    changed = deps.check_copies(fat, inputs["tracked"],
                                lambda p: blob(p) + ("x" if p.endswith("ff.c") else ""))
    assert [p for p in changed if "ff.c" in p] and len(changed) == 1
    assert deps.check_copies(fat, [], blob) != []


def test_owned_entry_needs_readme_commit_and_altered(entries, tmp_path):
    owned = constructed(tmp_path, [entry(entries, "nanosvg")])
    commit = owned[0]["commit"]
    texts = {}
    assert deps.check_owned(owned, texts.get)
    texts["third_party/nanosvg/README.md"] = f"upstream {commit}"
    assert any("ALTERED" in p for p in deps.check_owned(owned, texts.get))
    texts["third_party/nanosvg/README.md"] = "ALTERED"
    assert any("upstream commit" in p for p in deps.check_owned(owned, texts.get))
    texts["third_party/nanosvg/README.md"] = f"{commit} ALTERED"
    assert deps.check_owned(owned, texts.get) == []


def test_every_spdx_id_has_a_file(entries, tmp_path):
    problems = deps.check_licenses(constructed(tmp_path, entries), ["LICENSES/MIT.txt"])
    assert any("Apache-2.0" in p for p in problems)
    one = constructed(tmp_path, [{"name": "x", "license": "MIT"}])
    assert deps.check_licenses(one, ["LICENSES/MIT.txt"]) == []


def test_manifest_is_valid_yaml_with_adr_fields(entries):
    for e in entries:
        assert e["class"] in deps.CLASSES
        assert isinstance(e["consumers"], list)
        assert isinstance(e["port_layer"], list)
    assert yaml.safe_load(blob(deps.MANIFEST_PATH))
