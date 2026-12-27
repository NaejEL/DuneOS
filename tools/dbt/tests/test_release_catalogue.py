"""SPEC-release-01 criteria 9-11 — the catalogue, the output layout and the
`description` field. Fake build trees under tmp_path; the tracked-content checks
read the git index (LEG-38)."""

import hashlib
import json
import struct
import subprocess
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

from dbt import release
from dbt.builder import embedded_manifest
from dbt.manifest import DESCRIPTION_MAX_LEN, validate_manifest

REPO_ROOT = Path(__file__).resolve().parents[3]

FLASH_ARGS = """\
--flash-mode dio --flash-freq 80m --flash-size 8MB
0x0 bootloader/bootloader.bin
0x8000 partition_table/partition-table.bin
0x10000 duneos.bin
"""


def make_dap(manifest: dict) -> bytes:
    """A minimal ELF32 whose only payload is the .duneos_manifest section."""
    shstr = b"\0.duneos_manifest\0.shstrtab\0"
    name_manifest, name_shstr = 1, 1 + len(".duneos_manifest") + 1
    data = json.dumps(manifest, separators=(",", ":")).encode() + b"\0"
    off_data = 52
    off_shstr = off_data + len(data)
    shoff = off_shstr + len(shstr)
    header = (b"\x7fELF\x01\x01\x01" + b"\0" * 9
              + struct.pack("<HHIIIIIHHHHHH", 1, 94, 1, 0, 0, shoff, 0,
                            52, 0, 0, 40, 3, 2))
    null = struct.pack("<10I", *([0] * 10))
    sec_manifest = struct.pack("<10I", name_manifest, 1, 0, 0, off_data, len(data),
                               0, 0, 1, 0)
    sec_shstr = struct.pack("<10I", name_shstr, 3, 0, 0, off_shstr, len(shstr),
                            0, 0, 1, 0)
    return header + data + shstr + null + sec_manifest + sec_shstr


def embedded(name, **extra):
    m = {"name": name, "version": "1.0.0", "required_abi_version": 1,
         "permissions": 0, "arch": "xtensa", **extra}
    return m


def candidate(tmp_path, name, rel="apps/user", built=True, description="does a thing",
              **extra):
    dap = None
    if built:
        dap = tmp_path / "elfs" / f"{name}.elf"
        dap.parent.mkdir(exist_ok=True)
        dap.write_bytes(make_dap(embedded(name, **extra)))
    return release.AppCandidate(name, f"{rel}/{name}",
                                {"name": name, "description": description}, dap)


@pytest.fixture
def candidates(tmp_path):
    return [
        candidate(tmp_path, "zeta", category="tools"),
        candidate(tmp_path, "alpha", requires={"psram": True}),
        candidate(tmp_path, "in_flash"),
        candidate(tmp_path, "test_exit"),
        candidate(tmp_path, "qemu_smoke"),
        candidate(tmp_path, "daemon", rel="apps/system"),
        candidate(tmp_path, "not_built", built=False),
    ]


def test_the_catalogue_is_the_built_user_apps_outside_the_flash_image(candidates):
    chosen = release.select_catalogue(candidates, ["in_flash"])
    assert [c.name for c in chosen] == ["alpha", "zeta"]


def test_an_entry_carries_every_field_and_the_file_it_describes(tmp_path, candidates):
    zeta = next(c for c in candidates if c.name == "zeta")
    data = zeta.dap.read_bytes()
    entry = release.catalogue_entry(zeta, "some-board", data)
    assert entry == {
        "name": "zeta", "version": "1.0.0", "description": "does a thing",
        "category": "tools", "required_abi_version": 1, "arch": "xtensa",
        "board": "some-board", "file": "zeta.dap", "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def test_requires_is_copied_verbatim_and_absent_otherwise(tmp_path, candidates):
    alpha = next(c for c in candidates if c.name == "alpha")
    with_requires = release.catalogue_entry(alpha, "b", alpha.dap.read_bytes())
    assert with_requires["requires"] == {"psram": True}
    assert with_requires["category"] is None
    zeta = next(c for c in candidates if c.name == "zeta")
    assert "requires" not in release.catalogue_entry(zeta, "b", zeta.dap.read_bytes())


def package(tmp_path, candidates):
    chosen = release.select_catalogue(candidates, ["in_flash"])
    out = tmp_path / "out" / "some-board"
    files = release.package_release(out, "some-board", "9.8.7", "esp32s3",
                                    b"\xaa" * 64, chosen)
    return out, files


def test_the_output_is_exactly_the_documented_files(tmp_path, candidates):
    out, files = package(tmp_path, candidates)
    on_disk = sorted(p.relative_to(out).as_posix() for p in out.rglob("*") if p.is_file())
    assert on_disk == sorted([
        "SHA256SUMS", "duneos-some-board-v9.8.7.bin", "manifest.json",
        "manifest-update.json", "duneos-some-board-v9.8.7-sd.zip",
        "apps/alpha.dap", "apps/zeta.dap", "apps/index.json", "apps/index.md",
    ])
    assert len(files) == len(on_disk)


def test_every_sha256sums_line_matches_the_file_it_names(tmp_path, candidates):
    out, _ = package(tmp_path, candidates)
    lines = (out / "SHA256SUMS").read_text().splitlines()
    assert len(lines) == 8
    for line in lines:
        digest, _, rel = line.partition("  ")
        assert hashlib.sha256((out / rel).read_bytes()).hexdigest() == digest, rel


def test_index_json_and_index_md_list_the_same_apps(tmp_path, candidates):
    out, _ = package(tmp_path, candidates)
    index = json.loads((out / "apps" / "index.json").read_text())
    names = [e["name"] for e in index["apps"]]
    assert names == ["alpha", "zeta"]
    for entry in index["apps"]:
        data = (out / "apps" / entry["file"]).read_bytes()
        assert entry["size"] == len(data)
        assert entry["sha256"] == hashlib.sha256(data).hexdigest()
    md = (out / "apps" / "index.md").read_text()
    assert all(f"| {n} |" in md for n in names)


def test_the_embedded_manifest_reader_refuses_a_file_without_the_section():
    with pytest.raises(release.ReleaseError):
        release.read_embedded_manifest(b"not an elf")


def test_the_embedded_manifest_reader_names_a_truncated_elf(candidates):
    data = make_dap({"name": "alpha", "version": "1.0.0", "required_abi_version": 1})
    for cut in (0x30, 0x34, len(data) // 2, len(data) - 1):
        try:
            release.read_embedded_manifest(data[:cut])
        except release.ReleaseError:
            continue
        pytest.fail(f"a ELF cut at {cut} was read")


def test_a_second_release_replaces_the_first_and_a_foreign_directory_is_refused(
        tmp_path, candidates):
    package(tmp_path, candidates)
    package(tmp_path, candidates)
    foreign = tmp_path / "boards"
    (foreign / "some-board").mkdir(parents=True)
    keep = foreign / "some-board" / "board.yaml"
    keep.write_text("keep")
    with pytest.raises(release.ReleaseError, match="refusing to delete"):
        release.package_release(foreign / "some-board", "some-board", "9.8.7",
                                "esp32s3", b"\0", [])
    assert keep.read_text() == "keep"


# --- description (criterion 11) -------------------------------------------

BASE = {"name": "x", "version": "1.0.0", "required_abi_version": 1}


def test_a_string_description_is_accepted():
    validate_manifest({**BASE, "description": "a fine app"})


@pytest.mark.parametrize("value", [5, ["a"], {"a": 1}, True])
def test_a_non_string_description_is_refused(value):
    with pytest.raises(SystemExit, match="description"):
        validate_manifest({**BASE, "description": value})


def test_an_overlong_description_is_refused():
    with pytest.raises(SystemExit, match="too long"):
        validate_manifest({**BASE, "description": "x" * (DESCRIPTION_MAX_LEN + 1)})


def test_description_is_stripped_before_embedding_like_optional_capabilities():
    m = {**BASE, "description": "d", "optional_capabilities": ["radio"], "icon": "i"}
    out = embedded_manifest(m, "xtensa")
    assert "description" not in out and "optional_capabilities" not in out
    assert out["arch"] == "xtensa" and out["icon"] == "i"
    assert "description" in m


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def tracked_yaml(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return yaml.safe_load(git("cat-file", "blob", sha))


def test_every_app_catalogued_for_a_release_profile_has_a_description():
    user_manifests = [p for p in git("ls-files", "apps/user").split()
                      if p.endswith("/duneos.yaml")]
    assert len(user_manifests) > 20, user_manifests
    manifests = {tracked_yaml(p)["name"]: tracked_yaml(p) for p in user_manifests}
    for profile in ("cardputer-release", "t-embed-release"):
        flash = set(expand_doc(tracked_yaml(f"profiles/{profile}/profile.yaml"))["apps_flash"])
        catalogued = release.select_catalogue(
            [release.AppCandidate(n, f"apps/user/{n}", m, Path("x"))
             for n, m in manifests.items()], flash)
        assert len(catalogued) > 10, profile
        missing = [c.name for c in catalogued
                   if not str(c.manifest.get("description", "")).strip()]
        assert not missing, f"{profile}: no description for {missing}"
        too_long = [c.name for c in catalogued
                    if len(c.manifest["description"]) > DESCRIPTION_MAX_LEN]
        assert not too_long, too_long


# --- end to end on a fake build tree (criterion 9) -------------------------

USERDATA_CSV = "userdata, data, spiffs,   0x290000,  0x170000\n"


def fake_steps(tmp_path, built, calls, active="some-board"):
    build = tmp_path / "build"
    (build / "bootloader").mkdir(parents=True)
    (build / "partition_table").mkdir()
    (build / "flash_args").write_text(FLASH_ARGS)
    (build / "bootloader/bootloader.bin").write_bytes(b"\x01" * 0x100)
    (build / "partition_table/partition-table.bin").write_bytes(b"\x02" * 0x100)
    (build / "duneos.bin").write_bytes(b"\x03" * 0x1000)
    (build / "duneos.elf").write_bytes(b"\x7fELF")
    cands = [candidate(tmp_path, "alpha"), candidate(tmp_path, "stale")]

    def step(name, value):
        def run(*a):
            calls.append(name)
            return value
        return run

    return release.Steps(
        check_profile=step("check", 0), build_firmware=step("kernel", build),
        build_apps=step("apps", built), build_sysbin=step("sysbin", b"\x04" * 0x400),
        sysbin_offset=lambda board: 0x110000, idf_target=lambda board: "esp32s3",
        active_board=lambda: active, candidates=lambda: cands,
        partitions_csv=lambda board: USERDATA_CSV)


ABI = '#define DUNEOS_ABI_VERSION 7\n#define DUNEOS_VERSION_STRING "1.7.3"\n'
CHANGELOG = "## [Unreleased]\n\n## [1.7.3]\n"
PROFILE = {"name": "p", "board": "some-board", "apps_flash": ["in_flash"]}


def test_a_release_run_packages_the_image_and_only_the_apps_built_this_run(tmp_path):
    calls = []
    steps = fake_steps(tmp_path, {"alpha"}, calls)
    out = release.run_release(PROFILE, "v1.7.3", tmp_path / "out", steps, ABI, CHANGELOG)
    assert calls == ["check", "kernel", "apps", "sysbin"]
    image = (out / "duneos-some-board-v1.7.3.bin").read_bytes()
    assert len(image) == 0x110000 + 0x400
    assert image[0x110000:] == b"\x04" * 0x400
    assert (out / "duneos-some-board-v1.7.3.elf").read_bytes() == b"\x7fELF"
    assert "duneos-some-board-v1.7.3.elf" in (out / "SHA256SUMS").read_text()
    (tmp_path / "build" / "duneos.elf").rename(tmp_path / "build" / "gone.elf")
    with pytest.raises(release.ReleaseError, match="duneos.elf"):
        release.run_release(PROFILE, "v1.7.3", tmp_path / "out", steps, ABI, CHANGELOG)
    index = json.loads((out / "apps" / "index.json").read_text())
    assert [e["name"] for e in index["apps"]] == ["alpha"]
    assert json.loads((out / "manifest.json").read_text())["version"] == "1.7.3"
