"""A .dap keeps every relocation the loader applies and drops the rest.

The ELF is assembled here byte by byte: nothing is read from a build
directory (LEG-38) and no Xtensa binutils is needed.
"""

import re
import struct
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.relocprune import (APPLIED_RELOCS, EM_RISCV, EM_XTENSA,  # noqa: E402
                            IGNORED_RELOCS, RISCV_ACCEPTED_RELOCS,
                            prune_noop_relocs, unsupported_relocs)

LOADER = REPO_ROOT / "kernel" / "duneos_loader" / "src" / "loader.c"
RISCV_RELOC = REPO_ROOT / "arch" / "riscv32" / "reloc" / "loader_reloc_riscv.c"
ELF_H = REPO_ROOT / "lib" / "elf" / "include" / "duneos" / "elf.h"
NONE, R32, ASM_EXPAND, DIFF8, DIFF32, SLOT0 = 0, 1, 11, 17, 19, 20


def loader_applied_types():
    """The types the loader's width switch gives a store width: the only ones
    that write memory (the other switch labels are no-ops)."""
    values = {m.group(1): int(m.group(2)) for m in re.finditer(
        r"#define (R_XTENSA_\w+)\s+(\d+)", ELF_H.read_text())}
    src = LOADER.read_text()
    block = src[src.index("switch (rel_type) {"):]
    block = block[:block.index("default:")]
    return {values[n] for n in re.findall(r"case (R_XTENSA_\w+)", block)}


def loader_accepted_types():
    """Every type the loader's apply switch names (the last `switch (rel_type)`
    in loader.c): stores and explicit no-ops. Anything else is refused."""
    values = {m.group(1): int(m.group(2)) for m in re.finditer(
        r"#define (R_XTENSA_\w+)\s+(\d+)", ELF_H.read_text())}
    src = LOADER.read_text()
    block = src[src.rindex("switch (rel_type) {"):]
    default = block[block.index("default:"):]
    block = block[:block.index("default:")]
    assert "return ESP_ERR_NOT_SUPPORTED" in default[:800]
    return {values[n] for n in re.findall(r"case (R_XTENSA_\w+)", block)}


def rela(offset, rtype, sym=1, addend=0):
    return struct.pack("<IIi", offset, (sym << 8) | rtype, addend)


def elf_with(entries, machine=EM_XTENSA):
    text = b"\x11" * 32
    relas = b"".join(entries)
    names = b"\0.text\0.rela.text\0.shstrtab\0"
    n_text, n_rela, n_str = 1, 7, 18
    off_text = 52
    off_rela = off_text + len(text)
    off_str = off_rela + len(relas)
    shoff = (off_str + len(names) + 3) & ~3
    sh = [
        (0,) * 10,
        (n_text, 1, 6, 0, off_text, len(text), 0, 0, 4, 0),
        (n_rela, 4, 0x40, 0, off_rela, len(relas), 0, 1, 4, 12),
        (n_str, 3, 0, 0, off_str, len(names), 0, 0, 1, 0),
    ]
    ehdr = (b"\x7fELF" + bytes([1, 1, 1]) + bytes(9)
            + struct.pack("<HHIIIIIHHHHHH", 1, machine, 1, 0, 0, shoff, 0,
                          52, 0, 0, 40, len(sh), 3))
    img = bytearray(ehdr + text + relas + names)
    img += b"\0" * (shoff - len(img))
    for s in sh:
        img += struct.pack("<10I", *s)
    return bytes(img)


def relas_of(img):
    shoff, = struct.unpack_from("<I", img, 0x20)
    shnum, = struct.unpack_from("<H", img, 0x30)
    for i in range(shnum):
        s = struct.unpack_from("<10I", img, shoff + 40 * i)
        if s[1] == 4:
            return [struct.unpack_from("<IIi", img, s[4] + e)
                    for e in range(0, s[5], 12)]
    return []


def test_the_kept_set_is_what_the_loader_stores():
    assert loader_applied_types() == set(APPLIED_RELOCS)


def test_only_entries_the_loader_ignores_are_dropped():
    keep = [rela(0, R32), rela(4, SLOT0, 2, 8), rela(8, DIFF32)]
    noop = [rela(0, NONE, 0), rela(2, ASM_EXPAND), rela(4, NONE, 0), rela(6, ASM_EXPAND)]
    img = elf_with([noop[0], keep[0], noop[1], keep[1], noop[2], keep[2], noop[3]])
    out, dropped = prune_noop_relocs(img)
    assert dropped == 4
    assert len(out) < len(img)
    assert relas_of(out) == [struct.unpack("<IIi", e) for e in keep]


def test_the_rest_of_the_image_is_untouched():
    img = elf_with([rela(0, NONE, 0), rela(0, R32)])
    out, _ = prune_noop_relocs(img)
    assert b"\x11" * 32 in out
    assert b".shstrtab" in out
    assert out[:4] == b"\x7fELF"


def test_an_image_with_nothing_to_drop_is_returned_as_is():
    img = elf_with([rela(0, R32), rela(4, SLOT0)])
    assert prune_noop_relocs(img) == (img, 0)


def test_another_architecture_is_left_alone():
    img = elf_with([rela(0, NONE, 0), rela(0, R32)], machine=243)
    assert prune_noop_relocs(img) == (img, 0)


def test_pruning_twice_changes_nothing():
    once, _ = prune_noop_relocs(elf_with([rela(0, NONE, 0), rela(0, R32)]))
    assert prune_noop_relocs(once) == (once, 0)


def test_the_accepted_set_is_what_the_loader_names():
    assert loader_accepted_types() == set(APPLIED_RELOCS) | set(IGNORED_RELOCS)


def test_an_unknown_relocation_is_reported_with_type_section_offset():
    img = elf_with([rela(0, R32), rela(8, DIFF8), rela(12, 42)])
    assert unsupported_relocs(img) == [(DIFF8, ".text", 8), (42, ".text", 12)]


def test_every_accepted_type_passes():
    entries = [rela(4 * i, t) for i, t in enumerate(sorted(loader_accepted_types()))]
    assert unsupported_relocs(elf_with(entries)) == []


def test_a_pruned_image_keeps_an_unsupported_entry_to_report():
    out, dropped = prune_noop_relocs(elf_with([rela(0, NONE, 0), rela(4, DIFF8)]))
    assert dropped == 1
    assert unsupported_relocs(out) == [(DIFF8, ".text", 4)]


def test_another_architecture_is_not_checked():
    arm = 40
    assert unsupported_relocs(elf_with([rela(0, 42)], machine=arm)) == []


def riscv_supported_types():
    """The types riscv_reloc_supported() returns true for: the case labels before its first return."""
    values = {m.group(1): int(m.group(2)) for m in re.finditer(
        r"#define (R_RISCV_\w+)\s+(\d+)", ELF_H.read_text())}
    src = RISCV_RELOC.read_text()
    block = src[src.index("bool riscv_reloc_supported"):]
    block = block[:block.index("return true;")]
    return {values[n] for n in re.findall(r"case (R_RISCV_\w+)", block)}


def test_the_riscv_accepted_set_is_what_the_loader_applies():
    assert riscv_supported_types() == set(RISCV_ACCEPTED_RELOCS)


def test_every_type_the_riscv_loader_applies_passes():
    entries = [rela(4 * i, t) for i, t in enumerate(sorted(riscv_supported_types()))]
    assert unsupported_relocs(elf_with(entries, machine=EM_RISCV)) == []


def test_a_riscv_relocation_the_loader_does_not_apply_is_refused_at_build_time():
    r_add32, r_pcrel32 = 35, 57
    img = elf_with([rela(0, 18), rela(8, 17), rela(12, r_add32), rela(16, r_pcrel32)],
                   machine=EM_RISCV)
    assert unsupported_relocs(img) == [(r_add32, ".text", 12), (r_pcrel32, ".text", 16)]


def test_the_four_branch_relocations_pass_at_build_time():
    img = elf_with([rela(0, 16), rela(4, 17), rela(8, 44), rela(10, 45)], machine=EM_RISCV)
    assert unsupported_relocs(img) == []
