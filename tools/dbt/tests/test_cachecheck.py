"""A libc function that runs with the flash cache off is refused when it lies in the flash."""

import subprocess
from pathlib import Path
from types import SimpleNamespace

import pytest

from dbt import cachecheck

# `objdump -t` of a Guition kernel: main at 61d8ef367, and the ROM's functions, which are absolute.
TABLE = ("4fc00268 g       *ABS*\t00000000 memset\n"
         "4fc00288 g       *ABS*\t00000000 strlen\n"
         "{copy} g     F {section}\t00000016 memcpy\n"
         "4006f0c6 g     F .flash.text\t00000010 .hidden memcpy_s\n"
         "4006f0c6 g     F .flash.text\t00000010 strchr\n"
         "4ff08406 l       .iram0.text\t00000000 memcpy_loop\n")


@pytest.mark.parametrize("copy, section, found", [
    ("4006f060", ".flash.text", ["memcpy"]),
    ("4ff08406", ".iram0.text", []),
])
def test_a_function_in_the_flash_is_named(copy, section, found):
    assert cachecheck.in_flash(TABLE.format(copy=copy, section=section), cachecheck.NAMES) == found


def _refusal(monkeypatch, tmp_path, arch, line, sdk="esp_idf"):
    (tmp_path / "duneos.elf").write_bytes(b"\x7fELF")
    seen = []

    def run(cmd, **_):
        seen.append(Path(cmd[0]).name)
        return SimpleNamespace(stdout=line)

    monkeypatch.setattr(subprocess, "run", run)
    plugin = SimpleNamespace(SDK_SLUG=sdk, find_compiler=lambda *_: {"nm": "/t/riscv32-esp-elf-nm"})
    return cachecheck.refusal(plugin, arch, "x", tmp_path), seen


def test_a_kernel_is_refused_by_the_function_s_name(monkeypatch, tmp_path):
    line = TABLE.format(copy="4006f060", section=".flash.text")
    why, tools = _refusal(monkeypatch, tmp_path, "riscv32", line)
    assert "memcpy in the flash" in why and tools == ["riscv32-esp-elf-objdump"]
    assert _refusal(monkeypatch, tmp_path, "riscv32", line, sdk="pico_sdk") == ("", [])


def test_strncmp_is_asked_for_where_esp_idf_keeps_it(monkeypatch, tmp_path):
    line = "4006f654 g     F .flash.text\t0000002c strncmp\n"
    assert "strncmp" in _refusal(monkeypatch, tmp_path, "riscv32", line)[0]
    assert _refusal(monkeypatch, tmp_path, "xtensa", line)[0] == ""


def test_an_image_without_a_kernel_is_left_alone(tmp_path):
    assert cachecheck.refusal(SimpleNamespace(SDK_SLUG="esp_idf"), "riscv32", "x", tmp_path) == ""
