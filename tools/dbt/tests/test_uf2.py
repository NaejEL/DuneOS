"""SCHED-02 AC6 — the UF2 writer, and the two UF2 files of the bare image decoded back."""
import struct
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).parent))

from dbt import uf2  # noqa: E402
from rp2350_image_fixture import built_image, built_riscv_image, neutral_tools  # noqa: E402,F401

IMAGE_DEF = struct.pack("<5I", 0xFFFFDED3, 0x10210142, 0x000001FF, 0x00000000, 0xAB123579)
RISCV_IMAGE_DEF = struct.pack("<5I", 0xFFFFDED3, 0x11010142, 0x000001FF, 0x00000000, 0xAB123579)


def test_blocks_are_256_byte_payloads_with_the_rp2350_family():
    blocks = uf2.decode(uf2.make_uf2(0x10000000, bytes(range(256)) * 3 + b"x"))
    assert [b["number"] for b in blocks] == [0, 1, 2, 3]
    assert {b["total"] for b in blocks} == {4}
    assert {b["size"] for b in blocks} == {256}
    assert {b["family"] for b in blocks} == {0xE48BFF59}
    assert [b["address"] for b in blocks] == [0x10000000 + 256 * n for n in range(4)]
    assert blocks[3]["data"] == b"x" + bytes(255)


def test_an_address_outside_flash_and_sram_is_refused():
    for address in (0x0, 0x40000000, 0x20081F00):
        with pytest.raises(uf2.Uf2Error):
            uf2.make_uf2(address, bytes(512))
    with pytest.raises(uf2.Uf2Error):
        uf2.make_uf2(0x11FFFF00, bytes(512))


def test_a_flash_image_must_start_on_a_256_byte_boundary():
    with pytest.raises(uf2.Uf2Error):
        uf2.make_uf2(0x10000080, bytes(256))
    uf2.make_uf2(0x20000080, bytes(256))


def test_a_broken_file_is_refused_by_the_decoder():
    good = uf2.make_uf2(0x20000000, bytes(256))
    with pytest.raises(uf2.Uf2Error):
        uf2.decode(good[:-1])
    with pytest.raises(uf2.Uf2Error):
        uf2.decode(good[:-4] + bytes(4))


def _checked(path: Path, in_flash: bool, family: int = 0xE48BFF59) -> list[dict]:
    blocks = uf2.decode(path.read_bytes())
    assert blocks
    for n, b in enumerate(blocks):
        assert b["size"] == 256 and b["family"] == family and b["number"] == n
        lo, hi = (uf2.FLASH_BASE, uf2.FLASH_END) if in_flash else (uf2.SRAM_BASE, uf2.SRAM_END)
        assert lo <= b["address"] and b["address"] + 256 <= hi
    return blocks


def test_the_flash_uf2_carries_the_image_def_in_its_first_4_kb(built_image):
    blocks = _checked(built_image / "bare_flash.uf2", True)
    head = b"".join(b["data"] for b in blocks if b["address"] < uf2.FLASH_BASE + 4096)
    assert head.find(IMAGE_DEF) >= 0
    assert head.find(IMAGE_DEF) % 4 == 0


def test_the_ram_uf2_holds_the_vector_table_first_and_the_image_def(built_image):
    blocks = _checked(built_image / "bare_ram.uf2", False)
    assert blocks[0]["address"] == uf2.SRAM_BASE
    sp, reset = struct.unpack_from("<II", blocks[0]["data"])
    assert sp == 0x20081000 and reset & 1 and uf2.SRAM_BASE <= reset < uf2.SRAM_END
    assert b"".join(b["data"] for b in blocks).find(IMAGE_DEF) >= 0


def test_the_riscv_image_starts_with_code_and_writes_only_sram(built_riscv_image):
    """The boot ROM picks the RISC-V cores from the family id and enters the image at its lowest address."""
    blocks = _checked(built_riscv_image / "bare_ram.uf2", False, 0xE48BFF5A)
    assert blocks[0]["address"] == uf2.SRAM_BASE
    data = b"".join(b["data"] for b in blocks)
    assert struct.unpack_from("<I", data)[0] == 0x30047073   # csrci mstatus, 8
    assert data.find(RISCV_IMAGE_DEF) % 4 == 0
    assert data.find(IMAGE_DEF) < 0
    assert not (built_riscv_image / "bare_flash.uf2").exists()


def test_the_elf_and_both_uf2_files_are_built(built_image):
    for name in ("bare.elf", "bare_ram.uf2", "bare_flash.uf2", "bare.map"):
        assert (built_image / name).stat().st_size > 0


def test_a_sparse_file_leaves_out_the_sectors_of_ones_and_numbers_the_rest():
    image = bytearray(b"\xff" * (4 * 4096 + 100))
    image[4096 + 10] = 0
    image[4 * 4096] = 7
    blocks = uf2.decode(uf2.make_sparse_uf2(0x10200000, bytes(image)))
    assert [b["address"] for b in blocks] == [0x10201000 + 256 * n for n in range(16)] + \
        [0x10204000 + 256 * n for n in range(16)]
    assert [b["number"] for b in blocks] == list(range(32))
    assert {b["total"] for b in blocks} == {32}
    assert blocks[0]["data"][10] == 0 and blocks[16]["data"][0] == 7
    assert blocks[31]["data"] == b"\xff" * 256
    for address, data in ((0x10200100, b"x"), (0x20000000, b"x"), (0x11FFF000, bytes(8192)), (0x10200000, b"\xff" * 64)):
        with pytest.raises(uf2.Uf2Error):
            uf2.make_sparse_uf2(address, data)
