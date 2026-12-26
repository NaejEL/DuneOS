"""PORT-P4-08 - kernel and apps of a RISC-V cpu share one float ABI.

ESP-IDF builds the ESP32-P4 kernel with `-mabi=ilp32f`; apps follow the cpu's ISA string the
same way (constants.riscv_float_abi), and the build and the loader both refuse an image built
for the other ABI. A `float` may then cross the export table by value.
"""

import re
import struct
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builder, constants, stackusage  # noqa: E402
from dbt.relocprune import riscv_float_abi_flags  # noqa: E402
from dbt.toolchain import esp_idf  # noqa: E402

# The ABI ESP-IDF 6.0.1 builds each kernel with (readelf -h of build-<board>/*.elf).
KERNEL_ABI = {
    "esp32c2": "ilp32", "esp32c3": "ilp32", "esp32c5": "ilp32", "esp32c6": "ilp32",
    "esp32h2": "ilp32", "esp32p4": "ilp32f",
}


def _cfg(arch, cpu):
    return {"board": {"arch": arch, "cpu": cpu, "name": "fixture"}}


def _abis(flags):
    return [f for f in flags if f.startswith("-mabi=")]


def test_the_p4_is_built_ilp32f():
    assert _abis(esp_idf.cflags(_cfg("riscv32", "esp32p4"))) == ["-mabi=ilp32f"]


@pytest.mark.parametrize("cpu", ["esp32c2", "esp32c3", "esp32c5", "esp32c6", "esp32h2"])
def test_the_other_riscv_cpus_stay_ilp32(cpu):
    assert _abis(esp_idf.cflags(_cfg("riscv32", cpu))) == ["-mabi=ilp32"]


def test_every_riscv_cpu_maps_to_the_abi_idf_builds_its_kernel_with():
    assert set(constants.RISCV_MARCH) == set(KERNEL_ABI)
    for cpu, abi in KERNEL_ABI.items():
        assert constants.riscv_float_abi(cpu) == abi


def test_the_abi_comes_from_the_f_and_d_letters_of_the_isa_string(monkeypatch):
    monkeypatch.setitem(constants.RISCV_MARCH, "x_f", "rv32imafc_zicsr")
    monkeypatch.setitem(constants.RISCV_MARCH, "x_none", "rv32imc_zicsr")
    monkeypatch.setitem(constants.RISCV_MARCH, "x_d", "rv32imafdc_zicsr")
    assert constants.riscv_float_abi("x_f") == "ilp32f"
    assert constants.riscv_float_abi("x_none") == "ilp32"
    with pytest.raises(ValueError, match="D extension"):
        constants.riscv_float_abi("x_d")


def test_a_letter_in_an_extension_name_is_not_a_base_isa_letter(monkeypatch):
    monkeypatch.setitem(constants.RISCV_MARCH, "x_ext", "rv32imc_zicsr_zifencei_zfinx")
    assert constants.riscv_float_abi("x_ext") == "ilp32"


def test_xtensa_flags_are_untouched():
    for cpu in constants.XTENSA_CPUS:
        flags = esp_idf.cflags(_cfg("xtensa-" + cpu, cpu))
        assert flags == constants.CFLAGS_COMMON + constants.CFLAGS_XTENSA
        assert _abis(flags) == []


def test_every_xtensa_board_keeps_the_xtensa_flags():
    import yaml
    seen = 0
    for path in (REPO_ROOT / "boards").glob("*/board.yaml"):
        b = yaml.safe_load(path.read_text()).get("board", {})
        if b.get("arch", "").startswith("xtensa"):
            seen += 1
            psram = esp_idf.CFLAGS_ESP32_PSRAM if b["cpu"] == "esp32" and b.get("psram_size_mb") else []
            assert esp_idf.cflags({"board": b}) == constants.CFLAGS_COMMON + constants.CFLAGS_XTENSA + psram
    assert seen >= 3


def elf_with_flags(flags, machine=243):
    hdr = bytearray(52)
    hdr[:4] = b"\x7fELF"
    hdr[4], hdr[5] = 1, 1
    struct.pack_into("<HH", hdr, 0x10, 1, machine)
    struct.pack_into("<I", hdr, 0x24, flags)
    return bytes(hdr)


def test_the_float_abi_is_read_from_e_flags_and_nothing_else():
    assert riscv_float_abi_flags(elf_with_flags(0x1)) == 0x0
    assert riscv_float_abi_flags(elf_with_flags(0x3)) == 0x2
    assert riscv_float_abi_flags(elf_with_flags(0x5)) == 0x4
    assert riscv_float_abi_flags(elf_with_flags(0x8 | 0x1)) == 0x0
    assert riscv_float_abi_flags(elf_with_flags(0x3, machine=94)) is None
    assert riscv_float_abi_flags(b"nope") is None


@pytest.mark.parametrize("cpu,flags,ok", [
    ("esp32p4", 0x3, True),
    ("esp32p4", 0x1, False),
    ("esp32p4", 0x5, False),
    ("esp32c3", 0x1, True),
    ("esp32c3", 0x3, False),
])
def test_the_build_refuses_an_image_of_the_wrong_float_abi(tmp_path, cpu, flags, ok):
    elf = tmp_path / "app.elf"
    elf.write_bytes(elf_with_flags(flags))
    assert builder.check_app_float_abi(elf, cpu) is ok
    assert elf.exists() is ok


def test_the_fpu_context_is_counted_only_on_a_cpu_with_f():
    assert constants.fpu_save_bytes("esp32p4") == 132
    assert constants.fpu_save_bytes("esp32c3") == 0
    assert constants.fpu_save_bytes("esp32s3") == 0


def test_the_stack_recommendation_adds_the_fpu_save_area():
    analysis = {"ok": True, "worst": 1000, "recursive": []}
    plain, _ = stackusage.recommend(analysis)
    with_fpu, _ = stackusage.recommend(analysis, 132)
    assert plain == 4896 and with_fpu == 5056
    assert stackusage.recommend(analysis, 0)[0] == plain


def test_the_loader_applies_the_branch_relocations_the_build_accepts():
    from dbt import relocprune
    assert {16, 17, 44, 45} <= relocprune.RISCV_ACCEPTED_RELOCS
    assert not hasattr(builder, "riscv_branch_relocs_only")
    assert "branch relocations" not in (REPO_ROOT / "tools/dbt/builder.py").read_text()


def test_the_loader_compares_float_abi_and_rve_only_on_riscv():
    text = (REPO_ROOT / "kernel/duneos_loader/src/loader.c").read_text()
    call = text.index("load_check_float_abi(&st.img.hdr)")
    assert re.search(r"#ifdef CONFIG_IDF_TARGET_ARCH_RISCV\s+rc = load_check_float_abi", text[call - 120:call + 40])
