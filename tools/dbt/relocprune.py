"""Drop the relocation entries the loader never applies from a Xtensa ET_REL.

`ld -r` leaves R_XTENSA_NONE (a relaxed literal or call whose entry was
cancelled) and R_XTENSA_ASM_EXPAND (a linker hint) behind: together a quarter
of every .rela.text. The loader's Xtensa switch stores only for the types in
APPLIED_RELOCS and ignores these two explicitly, so those entries
cost flash and a read at load time for nothing.

A SLOT0_OP entry is dropped too when the loader would write back the bytes already
in the image: its target is in the section it patches (so the offset `ld -r` wrote
cannot move) and `slot0_apply`, the port of the loader's reloc_slot0.c, leaves the
instruction unchanged at two load addresses. Anything else stays.

Every other type the loader does not apply is refused by the loader (LOADER-02),
so `unsupported_relocs` reports them here, on the PC, before the image ships.
"""

import struct

EM_ARM = 40
EM_XTENSA = 94
EM_RISCV = 243
SHT_NOBITS = 8
SHT_RELA = 4
SHT_REL = 9
SHT_NULL = 0
EHDR_SIZE = 52
SHDR_SIZE = 40
RELA_SIZE = 12
REL_SIZE = 8

# Mirrors the width switch in kernel/duneos_loader/src/loader.c; the test
# derives the set from that file and fails when the two drift apart.
APPLIED_RELOCS = frozenset({1, 19, 20})  # R_XTENSA_32, _DIFF32, _SLOT0_OP


# The two the loader's apply switch names as no-ops. Any type outside
# APPLIED_RELOCS | IGNORED_RELOCS makes the loader refuse the image; the test
# derives both sets from loader.c.
IGNORED_RELOCS = frozenset({0, 11})  # R_XTENSA_NONE, R_XTENSA_ASM_EXPAND
# Every type riscv_reloc_apply() in arch/riscv32/reloc/loader_reloc_riscv.c handles, the
# linker hints NONE/RELAX/ALIGN included; the test derives the set from that file. The loader
# refuses an image carrying any other (LOADER-02).
RISCV_ACCEPTED_RELOCS = frozenset({0, 1, 16, 17, 18, 19, 23, 24, 25, 26, 27, 28, 43, 44, 45, 51})
# Every type arm_reloc_apply() in arch/arm_cortex_m/reloc/loader_reloc_arm.c handles, NONE and V4BX included.
ARM_ACCEPTED_RELOCS = frozenset({0, 2, 3, 10, 30, 38, 40, 47, 48})

SHF_ALLOC = 2
SHT_SYMTAB = 2
SLOT0_OP = 20
_LOADED_PREFIXES = (b".text", b".literal", b".rodata", b".data", b".bss")


def _shdrs(data: bytes):
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    if shentsize != SHDR_SIZE:
        raise ValueError("unexpected section header size")
    return [list(struct.unpack_from("<10I", data, shoff + i * SHDR_SIZE))
            for i in range(shnum)]


def _s32(v: int) -> int:
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v & 0x80000000 else v


def slot0_apply(insn: bytes, pc: int, target: int):
    """Port of duneos_reloc_slot0_op() (kernel/duneos_loader/src/reloc_slot0.c): the three
    instruction bytes after the loader patched them for `target`, or None when the loader
    refuses the entry or leaves it unhandled (a case this module never proves)."""
    b = bytearray(insn[:3])
    opcode = b[0] & 0x0F
    if opcode == 0x1:
        aligned = (pc + 3) & ~3
        diff = _s32(target - aligned)
        offset = int(diff / 4)
        if offset * 4 != diff or not -32768 <= offset <= 32767:
            return None
        b[1] = offset & 0xFF
        b[2] = (offset >> 8) & 0xFF
    elif opcode == 0x5:
        aligned = (pc + 4) & ~3
        offset = _s32(target - aligned) >> 2
        if not -(1 << 17) <= offset <= (1 << 17) - 1:
            return None
        b[0] = (b[0] & 0x3F) | ((offset & 0x3) << 6)
        b[1] = (offset >> 2) & 0xFF
        b[2] = (offset >> 10) & 0xFF
    elif opcode == 0x6:
        offset = _s32(target - (pc + 4))
        bits54 = b[0] & 0x30
        if bits54 == 0x00 and -(1 << 17) <= offset <= (1 << 17) - 1:
            b[0] = (b[0] & 0x3F) | ((offset & 0x3) << 6)
            b[1] = (offset >> 2) & 0xFF
            b[2] = (offset >> 10) & 0xFF
        elif bits54 == 0x10 and -2048 <= offset <= 2047:
            b[1] = (b[1] & 0x0F) | ((offset & 0x0F) << 4)
            b[2] = (offset >> 4) & 0xFF
        elif bits54 == 0x20 and -128 <= offset <= 127:
            b[2] = offset & 0xFF
        else:
            return None
    elif opcode == 0x7:
        offset = _s32(target - (pc + 4))
        if not -128 <= offset <= 127:
            return None
        b[2] = offset & 0xFF
    else:
        return None
    return bytes(b)


_PROOF_BASES = (0, 0x40000)


def slot0_is_resolved(insn: bytes, r_offset: int, target_off: int) -> bool:
    """True when the loader, applying SLOT0_OP at two load addresses of a section that
    starts on a word boundary, writes back exactly the bytes `insn` already holds."""
    if len(insn) < 3:
        return False
    return all(slot0_apply(insn, base + r_offset, base + target_off) == bytes(insn[:3])
               for base in _PROOF_BASES)


def _section_names(data, shdrs):
    strsh, = struct.unpack_from("<H", data, 0x32)
    if strsh >= len(shdrs):
        return [b""] * len(shdrs)
    stroff = shdrs[strsh][4]
    out = []
    for sh in shdrs:
        start = stroff + sh[0]
        out.append(data[start:data.index(b"\0", start)])
    return out


def _resolved_slot0_entries(data, shdrs):
    """{(rela section index, entry index)} of the SLOT0_OP entries proved useless."""
    names = _section_names(data, shdrs)
    proved = set()
    for ri, sh in enumerate(shdrs):
        typ, off, size, link, info, entsize = sh[1], sh[4], sh[5], sh[6], sh[7], sh[9]
        if typ != SHT_RELA or entsize != RELA_SIZE or size % RELA_SIZE:
            continue
        if info >= len(shdrs) or link >= len(shdrs) or shdrs[link][1] != SHT_SYMTAB:
            continue
        target = shdrs[info]
        if (target[1] in (SHT_NULL, SHT_NOBITS) or not target[2] & SHF_ALLOC
                or not names[info].startswith(_LOADED_PREFIXES) or target[8] % 4):
            continue
        symtab = shdrs[link]
        body = data[target[4]:target[4] + target[5]]
        for e in range(size // RELA_SIZE):
            r_offset, rinfo, addend = struct.unpack_from("<IIi", data, off + e * RELA_SIZE)
            if (rinfo & 0xFF) != SLOT0_OP or r_offset + 3 > len(body):
                continue
            sym = rinfo >> 8
            if (sym + 1) * 16 > symtab[5]:
                continue
            st_value, = struct.unpack_from("<I", data, symtab[4] + sym * 16 + 4)
            st_shndx, = struct.unpack_from("<H", data, symtab[4] + sym * 16 + 14)
            if st_shndx != info:
                continue
            target_off = (st_value + addend) & 0xFFFFFFFF
            if slot0_is_resolved(body[r_offset:r_offset + 3], r_offset, target_off):
                proved.add((ri, e))
    return proved


def prune_noop_relocs(data: bytes, dropped_types=IGNORED_RELOCS):
    """Return (new_image, entries_dropped). An image that is not a little-endian
    Xtensa ET_REL with no program headers is returned unchanged."""
    if (len(data) < EHDR_SIZE or data[:4] != b"\x7fELF" or data[4] != 1
            or data[5] != 1):
        return data, 0
    etype, machine = struct.unpack_from("<HH", data, 0x10)
    phnum, = struct.unpack_from("<H", data, 0x2C)
    if etype != 1 or machine != EM_XTENSA or phnum:
        return data, 0

    shdrs = _shdrs(data)
    proved = _resolved_slot0_entries(data, shdrs)
    dropped = 0
    bodies = {}
    for i, sh in enumerate(shdrs):
        name, typ, flags, addr, off, size, link, info, align, entsize = sh
        if typ in (SHT_NULL, SHT_NOBITS):
            continue
        body = data[off:off + size]
        if typ == SHT_RELA and entsize == RELA_SIZE and size % RELA_SIZE == 0:
            kept = bytearray()
            for n, e in enumerate(range(0, size, RELA_SIZE)):
                rinfo, = struct.unpack_from("<I", body, e + 4)
                if (rinfo & 0xFF) in dropped_types or (i, n) in proved:
                    dropped += 1
                else:
                    kept += body[e:e + RELA_SIZE]
            body = bytes(kept)
        bodies[i] = body
    if not dropped:
        return data, 0

    out = bytearray(data[:EHDR_SIZE])
    for i in sorted(bodies, key=lambda k: shdrs[k][4]):
        align = max(shdrs[i][8], 1)
        out += b"\0" * (-len(out) % align)
        shdrs[i][4] = len(out)
        shdrs[i][5] = len(bodies[i])
        out += bodies[i]
    for i, sh in enumerate(shdrs):
        if sh[1] == SHT_NOBITS:
            sh[4] = len(out)
    out += b"\0" * (-len(out) % 4)
    struct.pack_into("<I", out, 0x20, len(out))
    for sh in shdrs:
        out += struct.pack("<10I", *sh)
    return bytes(out), dropped


def unsupported_relocs(data: bytes, accepted=None):
    """(type, target section, offset) of every relocation the loader would
    refuse: a type outside `accepted` in a section it loads (SHF_ALLOC and a
    .text/.literal/.rodata/.data/.bss name, as duneos_elf_classify_section).
    `accepted` defaults to the set of the image's machine. Empty for an image
    that is not a little-endian Xtensa, RISC-V or Arm ET_REL."""
    if (len(data) < EHDR_SIZE or data[:4] != b"\x7fELF" or data[4] != 1
            or data[5] != 1):
        return []
    etype, machine = struct.unpack_from("<HH", data, 0x10)
    if etype != 1 or machine not in (EM_XTENSA, EM_RISCV, EM_ARM):
        return []
    if accepted is None:
        accepted = {EM_RISCV: RISCV_ACCEPTED_RELOCS, EM_ARM: ARM_ACCEPTED_RELOCS}.get(
            machine, APPLIED_RELOCS | IGNORED_RELOCS)
    # Arm keeps the addend in the place (REL), the two others beside it (RELA).
    rel_type, rel_size = (SHT_REL, REL_SIZE) if machine == EM_ARM else (SHT_RELA, RELA_SIZE)
    shdrs = _shdrs(data)
    strsh, = struct.unpack_from("<H", data, 0x32)
    stroff = shdrs[strsh][4] if strsh < len(shdrs) else 0

    def name(sh):
        start = stroff + sh[0]
        return data[start:data.index(b"\0", start)]

    bad = []
    for sh in shdrs:
        typ, size, off, entsize, info = sh[1], sh[5], sh[4], sh[9], sh[7]
        if typ != rel_type or entsize != rel_size or info >= len(shdrs):
            continue
        target = shdrs[info]
        tname = name(target)
        if not (target[2] & SHF_ALLOC and tname.startswith(_LOADED_PREFIXES)):
            continue
        for e in range(off, off + size - rel_size + 1, rel_size):
            r_offset, rinfo = struct.unpack_from("<II", data, e)
            if (rinfo & 0xFF) not in accepted:
                bad.append((rinfo & 0xFF, tname.decode("ascii", "replace"),
                            r_offset))
    return bad


EF_RISCV_FLOAT_ABI_MASK = 0x6
FLOAT_ABI_NAMES = {0x0: "soft", 0x2: "single", 0x4: "double", 0x6: "quad"}


def riscv_float_abi_flags(data: bytes):
    """`e_flags & EF_RISCV_FLOAT_ABI` of a little-endian RISC-V ET_REL, or None for any other
    image."""
    if (len(data) < EHDR_SIZE or data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1):
        return None
    etype, machine = struct.unpack_from("<HH", data, 0x10)
    if etype != 1 or machine != EM_RISCV:
        return None
    flags, = struct.unpack_from("<I", data, 0x24)
    return flags & EF_RISCV_FLOAT_ABI_MASK
