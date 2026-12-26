"""SCHED-02 AC1 — the pico-sdk plugin and the neutral tool fetch, all in tmp_path."""
import hashlib
import io
import sys
import tarfile
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import toolchain  # noqa: E402
from dbt.toolchain import _neutral_fetch as nf  # noqa: E402
from dbt.toolchain import pico_sdk  # noqa: E402


def _archive(path: Path, top: str, files: dict[str, bytes]) -> None:
    with tarfile.open(path, "w:gz") as tar:
        for name, data in files.items():
            info = tarfile.TarInfo(f"{top}/{name}")
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))


def _pins(archive: Path, sha: str | None = None, size: int | None = None) -> dict:
    raw = archive.read_bytes()
    return {"fake-gcc": {
        "version": "1.0", "unpacked": "fake-gcc-1.0",
        "hosts": {"any": {"url": archive.as_uri(),
                          "size": len(raw) if size is None else size,
                          "sha256": sha or hashlib.sha256(raw).hexdigest()}}}}


@pytest.fixture
def roots(monkeypatch, tmp_path):
    for var in (pico_sdk.ROOT_ENV, "DUNEOS_TOOLS_DIR"):
        monkeypatch.delenv(var, raising=False)
    monkeypatch.setenv("DUNEOS_TOOLS_DIR", str(tmp_path / "tools"))
    monkeypatch.setattr(pico_sdk, "DUNEOS_ROOT", tmp_path / "repo")
    (tmp_path / "repo").mkdir()
    return tmp_path


def test_plugin_conforms_to_the_contract():
    assert toolchain.check_plugin(pico_sdk) == []


def test_load_plugin_dispatches_on_the_sdk_name():
    assert toolchain.load_plugin("pico-sdk") is pico_sdk


def test_pins_carry_a_size_and_a_sha256_for_each_tool():
    for name, row in nf.load_pins().items():
        for host, entry in row["hosts"].items():
            assert len(entry["sha256"]) == 64, (name, host)
            assert entry["size"] > 0 and entry["url"].startswith("https://"), (name, host)


def test_pins_match_the_specification():
    pins = nf.load_pins()
    assert pins["arm-none-eabi-gcc"]["hosts"]["linux-x64"]["sha256"] == \
        "da6a49ad4003944b823c6c93702a8787c922ab34bd7e918ec0eaf6933a9b1ff6"
    assert pins["riscv-none-elf-gcc"]["hosts"]["linux-x64"]["sha256"] == \
        "aaaa8060c914851a3e5ee1ba82cc3d6f80972f90638a05c6e823a37557a33758"
    assert pins["qemu-arm"]["hosts"]["linux-x64"]["sha256"] == \
        "203dc2c71e25fcf97b95181328e9b888cc8092ff404bffd4d267b9defabcb698"
    assert pins["qemu-riscv"]["hosts"]["linux-x64"]["sha256"] == \
        "7cd69277dcf32bb024351ea225d549577713302cc5141444bad12836d5967b8c"
    assert pins["pico-sdk"]["hosts"]["any"]["sha256"] == \
        "4cd9f1f36feb34b6853ca866b5e0d977e3d344a361b9b7c94ae383693303591a"


def test_fetch_unpacks_a_checked_archive(tmp_path):
    archive = tmp_path / "a.tar.gz"
    _archive(archive, "fake-gcc-1.0", {"bin/tool": b"x"})
    root = tmp_path / "root"
    got = nf.fetch("fake-gcc", root, _pins(archive), log=lambda *_: None)
    assert got == root / "fake-gcc-1.0" and (got / "bin" / "tool").read_bytes() == b"x"
    assert [p.name for p in root.iterdir()] == ["fake-gcc-1.0"]


def test_wrong_checksum_is_refused_and_leaves_nothing(tmp_path):
    archive = tmp_path / "a.tar.gz"
    _archive(archive, "fake-gcc-1.0", {"bin/tool": b"x"})
    root = tmp_path / "root"
    with pytest.raises(nf.FetchError, match="sha256"):
        nf.fetch("fake-gcc", root, _pins(archive, sha="0" * 64), log=lambda *_: None)
    assert list(root.iterdir()) == []


def test_wrong_size_is_refused_and_leaves_nothing(tmp_path):
    archive = tmp_path / "a.tar.gz"
    _archive(archive, "fake-gcc-1.0", {"bin/tool": b"x"})
    root = tmp_path / "root"
    with pytest.raises(nf.FetchError, match="bytes"):
        nf.fetch("fake-gcc", root, _pins(archive, size=10), log=lambda *_: None)
    assert list(root.iterdir()) == []


def test_archive_with_another_top_folder_is_refused(tmp_path):
    archive = tmp_path / "a.tar.gz"
    _archive(archive, "elsewhere", {"bin/tool": b"x"})
    root = tmp_path / "root"
    with pytest.raises(nf.FetchError, match="expected only"):
        nf.fetch("fake-gcc", root, _pins(archive), log=lambda *_: None)
    assert list(root.iterdir()) == []


def test_host_without_a_pin_is_refused_by_name():
    pins = {"t": {"version": "1", "unpacked": "t-1", "hosts": {"linux-x64": {}}}}
    with pytest.raises(nf.FetchError, match="no pinned archive for this host"):
        nf.pin_for("t", pins, host="plan9-mips")


def test_compiler_found_only_on_the_path_is_refused_naming_the_fetch_command(roots, monkeypatch):
    monkeypatch.setattr(pico_sdk.shutil, "which", lambda name: "/usr/bin/" + name)
    with pytest.raises(SystemExit) as exc:
        pico_sdk.find_compiler("arm_cortex_m", "rp2350")
    message = str(exc.value)
    assert nf.FETCH_COMMAND in message
    assert "/usr/bin/arm-none-eabi-gcc" in message and "not used" in message


def test_compiler_is_found_in_the_search_order(roots, monkeypatch):
    pins = nf.load_pins()
    first = roots / "env-root"
    marker_root = roots / "marker-root"
    for base in (first, marker_root, roots / "tools"):
        (base / pins["arm-none-eabi-gcc"]["unpacked"] / "bin").mkdir(parents=True)
    (roots / "repo" / ".duneos_pico_sdk").write_text(f"{marker_root}\n")
    assert pico_sdk.find_compiler("arm_cortex_m", "rp2350")["cc"].is_relative_to(marker_root)
    monkeypatch.setenv(pico_sdk.ROOT_ENV, str(first))
    assert pico_sdk.find_compiler("arm_cortex_m", "rp2350")["cc"].is_relative_to(first)
    monkeypatch.delenv(pico_sdk.ROOT_ENV)
    (roots / "repo" / ".duneos_pico_sdk").unlink()
    assert pico_sdk.find_compiler("arm_cortex_m", "rp2350")["cc"].is_relative_to(roots / "tools")


def test_riscv_compiler_has_its_own_pin(roots):
    with pytest.raises(SystemExit, match="riscv-none-elf"):
        pico_sdk.find_compiler("riscv32", "rp2350")


def test_toolchain_root_is_the_folder_holding_the_sdk(roots):
    assert pico_sdk.find_toolchain_root() is None
    (roots / "tools" / nf.load_pins()["pico-sdk"]["unpacked"]).mkdir(parents=True)
    assert pico_sdk.find_toolchain_root() == roots / "tools"


def test_only_the_rp2350_plugin_offers_ram_load_and_conformance():
    from dbt.toolchain import esp_idf
    assert pico_sdk.SUPPORTS_RAM_LOAD and pico_sdk.SUPPORTS_CONFORMANCE
    assert not pico_sdk.USES_SDKCONFIG
    assert not getattr(esp_idf, "SUPPORTS_RAM_LOAD", False)
    assert not getattr(esp_idf, "SUPPORTS_CONFORMANCE", False)


def _refusal(monkeypatch, capsys, plugin, board, cpu, *flags):
    from dbt import cli, kernel
    monkeypatch.setattr(kernel, "ensure_board", lambda console=None: board)
    monkeypatch.setattr(kernel, "run_bspgen", lambda board, console=None: True)
    monkeypatch.setattr(kernel, "get_board_plugin", lambda: (plugin, "", cpu, {}))
    monkeypatch.setattr(plugin, "find_toolchain_root", lambda: Path("/nonexistent-tools"))
    monkeypatch.setattr(plugin, "write_toolchain_path_marker", lambda root: None)
    monkeypatch.setattr(kernel, "DUNEOS_ROOT", Path("/nonexistent-repo"))
    with pytest.raises(SystemExit) as stop:
        cli.main(["flash", "kernel", "--build-only", *flags])
    return str(stop.value) + capsys.readouterr().err


def test_the_riscv_cores_are_offered_on_the_rp2350_only_and_from_ram_only(monkeypatch, capsys):
    from dbt.toolchain import esp_idf
    assert "--arch riscv needs --ram" in _refusal(
        monkeypatch, capsys, pico_sdk, "waveshare-rp2350-lcd-147", "rp2350", "--arch", "riscv")
    assert "--arch is not available on m5stack-cardputer" in _refusal(
        monkeypatch, capsys, esp_idf, "m5stack-cardputer", "esp32s3", "--arch", "riscv")


def test_ram_load_is_refused_on_a_chip_without_ram_images_through_the_cli(monkeypatch, capsys):
    from dbt.toolchain import esp_idf
    message = _refusal(monkeypatch, capsys, esp_idf, "guition-jc4880p443c", "esp32p4", "--ram")
    assert "--ram is not available on guition-jc4880p443c" in message
    assert "esp32p4" in message


def test_the_ram_images_of_the_esp32s3_have_one_kind_of_core(monkeypatch, capsys):
    from dbt.toolchain import esp_idf
    assert "--arch riscv" in _refusal(
        monkeypatch, capsys, esp_idf, "m5stack-cardputer", "esp32s3", "--ram", "--arch", "riscv")
