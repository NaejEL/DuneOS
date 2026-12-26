"""A .dap keeps every relocation the loader applies and drops the rest.

The ELF is assembled here byte by byte: nothing is read from a build
directory (LEG-38) and no Xtensa binutils is needed.
"""

import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.relocprune import (APPLIED_RELOCS, ARM_ACCEPTED_RELOCS, EM_RISCV, EM_XTENSA,  # noqa: E402
                            IGNORED_RELOCS, RISCV_ACCEPTED_RELOCS,
                            prune_noop_relocs, slot0_apply, unsupported_relocs)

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


# ---- SLOT0_OP entries the loader would write back unchanged ----

RELOC_SLOT0_C = REPO_ROOT / "kernel" / "duneos_loader" / "src" / "reloc_slot0.c"
KERNEL_INC = REPO_ROOT / "kernel" / "duneos_kernel" / "include"
LOADER_INC = REPO_ROOT / "kernel" / "duneos_loader" / "include"

# (name, instruction at offset 8, target offset): hand-encoded from the Xtensa ISA.
L32R = b"\x21\xfe\xff"      # l32r a2, 0   from pc 8
CALL = b"\x45\x03\x00"      # call0 to 64  from pc 8
JUMP = b"\x06\x07\x00"      # j to 40      from pc 8
BEQZ = b"\x16\xc2\x00"      # beqz a2, 24  from pc 8
BEQI = b"\x26\x52\x06"      # beqi, to 18  from pc 8
BEQ = b"\x07\x21\x2c"       # beq,  to 56  from pc 8
FORMS = [("l32r", L32R, 0), ("call", CALL, 64), ("jump", JUMP, 40),
         ("bri12", BEQZ, 24), ("bri8", BEQI, 18), ("b", BEQ, 56)]
INSN_AT = 8


def elf_with_symbols(entries, insn, other_section_syms=(), machine=EM_XTENSA, text_align=4):
    """.text (64 bytes, `insn` at INSN_AT), .literal, .rela.text, .symtab, .strtab, .shstrtab.
    Symbol 1 is .text's section symbol, symbol 2 is .literal's."""
    text = bytearray(64)
    text[INSN_AT:INSN_AT + len(insn)] = insn
    lit = bytes(16)
    names = b"\0.text\0.literal\0.rela.text\0.symtab\0.strtab\0.shstrtab\0"
    n = {k: names.index(k.encode()) for k in
         (".text", ".literal", ".rela.text", ".symtab", ".strtab", ".shstrtab")}
    syms = (struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)
            + struct.pack("<IIIBBH", 0, 0, 0, 3, 0, 1)
            + struct.pack("<IIIBBH", 0, 0, 0, 3, 0, 2)
            + b"".join(struct.pack("<IIIBBH", 0, v, 0, 0, 0, sh) for v, sh in other_section_syms))
    relas = b"".join(entries)
    strtab = b"\0"
    blobs = [(bytes(text), 4), (lit, 4), (relas, 4), (syms, 4), (strtab, 1), (names, 1)]
    out = bytearray(52)
    offs = []
    for blob, al in blobs:
        out += b"\0" * (-len(out) % al)
        offs.append(len(out))
        out += blob
    out += b"\0" * (-len(out) % 4)
    shoff = len(out)
    sh = [(0,) * 10,
          (n[".text"], 1, 6, 0, offs[0], len(text), 0, 0, text_align, 0),
          (n[".literal"], 1, 6, 0, offs[1], len(lit), 0, 0, 4, 0),
          (n[".rela.text"], 4, 0x40, 0, offs[2], len(relas), 4, 1, 4, 12),
          (n[".symtab"], 2, 0, 0, offs[3], len(syms), 5, 1, 4, 16),
          (n[".strtab"], 3, 0, 0, offs[4], len(strtab), 0, 0, 1, 0),
          (n[".shstrtab"], 3, 0, 0, offs[5], len(names), 0, 0, 1, 0)]
    out[:52] = (b"\x7fELF" + bytes([1, 1, 1]) + bytes(9)
                + struct.pack("<HHIIIIIHHHHHH", 1, machine, 1, 0, 0, shoff, 0,
                              52, 0, 0, 40, len(sh), 6))
    for s_ in sh:
        out += struct.pack("<10I", *s_)
    return bytes(out)


def text_of(img):
    return img[52:52 + 64]


def test_a_resolved_slot0_entry_is_dropped_for_every_instruction_form():
    for name, insn, target in FORMS:
        img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, target)], insn)
        out, dropped = prune_noop_relocs(img)
        assert dropped == 1, name
        assert relas_of(out) == [], name
        assert text_of(out) == text_of(img), name


def test_the_target_comes_from_the_symbol_value_plus_the_addend():
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 3, 24)], JUMP, other_section_syms=[(16, 1)])
    assert prune_noop_relocs(img)[1] == 1


def test_a_slot0_entry_with_a_wrong_offset_is_kept():
    for name, insn, target in FORMS:
        img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, target + 4)], insn)
        assert prune_noop_relocs(img) == (img, 0), name


def test_a_slot0_entry_whose_target_is_in_another_section_is_kept():
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 2, 0)], L32R)
    assert prune_noop_relocs(img) == (img, 0)


def test_an_undefined_or_absolute_symbol_keeps_its_entry():
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 3, 0), rela(INSN_AT, SLOT0, 4, 0)], L32R,
                           other_section_syms=[(0, 0), (0, 0xFFF1)])
    assert prune_noop_relocs(img) == (img, 0)


def test_an_unhandled_instruction_is_kept():
    narrow = b"\x0d\x00\x00"
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, 0)], narrow)
    assert prune_noop_relocs(img) == (img, 0)


def test_a_misaligned_l32r_target_is_kept():
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, 2)], L32R)
    assert prune_noop_relocs(img) == (img, 0)


def test_a_section_below_word_alignment_is_kept():
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, 0)], L32R, text_align=1)
    assert prune_noop_relocs(img) == (img, 0)


def test_only_the_resolved_entries_go_and_the_others_stay_in_order():
    keep_a = rela(0, R32)
    keep_b = rela(INSN_AT, SLOT0, 2, 0)
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, 40), keep_a, rela(4, NONE, 0), keep_b],
                           JUMP)
    out, dropped = prune_noop_relocs(img)
    assert dropped == 2
    assert relas_of(out) == [struct.unpack("<IIi", keep_a), struct.unpack("<IIi", keep_b)]


def test_a_second_pass_drops_nothing_more():
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, 24), rela(0, R32)], BEQZ)
    once, dropped = prune_noop_relocs(img)
    assert dropped == 1
    assert prune_noop_relocs(once) == (once, 0)


def test_a_riscv_image_keeps_its_slot0_numbered_entries():
    img = elf_with_symbols([rela(INSN_AT, SLOT0, 1, 0)], L32R, machine=EM_RISCV)
    assert prune_noop_relocs(img) == (img, 0)


HARNESS = r"""
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "duneos/reloc_slot0.h"
int main(void) {
    unsigned b0, b1, b2; unsigned long pc, target;
    while (scanf("%2x%2x%2x %lu %lu", &b0, &b1, &b2, &pc, &target) == 5) {
        uint8_t i[3] = { (uint8_t)b0, (uint8_t)b1, (uint8_t)b2 };
        int rc = duneos_reloc_slot0_op(i, (uint32_t)pc, (uint32_t)target);
        printf("%d %02x%02x%02x\n", rc, i[0], i[1], i[2]);
    }
    return 0;
}
"""


def loader_slot0(tmp_path, cases):
    """Run the shipped reloc_slot0.c on (insn, pc, target) triples."""
    cc = shutil.which("cc") or shutil.which("gcc")
    assert cc
    src = tmp_path / "harness.c"
    src.write_text(HARNESS)
    exe = tmp_path / "harness"
    subprocess.run([cc, "-std=c17", "-DCONFIG_DUNEOS_KERNEL_SILENT", f"-I{KERNEL_INC}",
                    f"-I{LOADER_INC}", str(src), str(RELOC_SLOT0_C), "-o", str(exe)],
                   check=True)
    stdin = "".join(f"{i.hex()} {pc} {t}\n" for i, pc, t in cases)
    res = subprocess.run([str(exe)], input=stdin, capture_output=True, text=True, check=True)
    return [(int(line.split()[0]), bytes.fromhex(line.split()[1])) for line in res.stdout.splitlines()]


def test_the_loader_changes_no_byte_of_a_dropped_entry_at_two_load_addresses(tmp_path):
    cases = []
    for _, insn, target in FORMS:
        for base in (0, 0x3FC80000, 0x40081230 - 0x40081230 % 4):
            cases.append((insn, base + INSN_AT, base + target))
    for (insn, _, _), (rc, out) in zip(cases, loader_slot0(tmp_path, cases)):
        assert rc == 0
        assert out == insn


def test_the_port_agrees_with_the_loader_on_resolved_and_unresolved_entries(tmp_path):
    cases = []
    for _, insn, target in FORMS:
        for delta in (0, 4, -8, 36, 120):
            for base in (0, 0x3FC80000):
                cases.append((insn, base + INSN_AT, base + target + delta))
    cases.append((b"\x0d\x00\x00", INSN_AT, 0))
    cases.append((L32R, INSN_AT, 2))
    for (insn, pc, target), (rc, out) in zip(cases, loader_slot0(tmp_path, cases)):
        ported = slot0_apply(insn, pc, target)
        if ported is not None:
            assert rc == 0 and ported == out, (insn.hex(), pc, target)
        elif rc == 0:
            assert out == insn or insn[0] & 0xF in (0x6, 0x7), (insn.hex(), pc, target)


def test_the_arm_accepted_set_is_what_the_loader_applies():
    values = {name: int(num) for name, num in re.findall(r"#define (R_ARM_\w+)\s+(\d+)", ELF_H.read_text())}
    src = (REPO_ROOT / "arch" / "arm_cortex_m" / "reloc" / "loader_reloc_arm.c").read_text()
    applied = {values[n] for n in re.findall(r"case (R_ARM_\w+)", src)}
    ignored = {values[n] for n in re.findall(r"type == (R_ARM_\w+)", src)}
    assert ARM_ACCEPTED_RELOCS == applied | ignored
