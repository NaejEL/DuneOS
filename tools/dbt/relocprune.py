"""Drop the relocation entries the loader never applies from a Xtensa ET_REL.

`ld -r` leaves R_XTENSA_NONE (a relaxed literal or call whose entry was
cancelled) and R_XTENSA_ASM_EXPAND (a linker hint) behind: together a quarter
of every .rela.text. The loader's Xtensa switch stores only for the types in
APPLIED_RELOCS and ignores these two explicitly, so those entries
cost flash and a read at load time for nothing.

Every other type the loader does not apply is refused by the loader (LOADER-02),
so `unsupported_relocs` reports them here, on the PC, before the image ships.
"""

import struct

EM_XTENSA = 94
EM_RISCV = 243
SHT_NOBITS = 8
SHT_RELA = 4
SHT_NULL = 0
EHDR_SIZE = 52
SHDR_SIZE = 40
RELA_SIZE = 12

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

SHF_ALLOC = 2
_LOADED_PREFIXES = (b".text", b".literal", b".rodata", b".data", b".bss")


def _shdrs(data: bytes):
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    if shentsize != SHDR_SIZE:
        raise ValueError("unexpected section header size")
    return [list(struct.unpack_from("<10I", data, shoff + i * SHDR_SIZE))
            for i in range(shnum)]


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
    dropped = 0
    bodies = {}
    for i, sh in enumerate(shdrs):
        name, typ, flags, addr, off, size, link, info, align, entsize = sh
        if typ in (SHT_NULL, SHT_NOBITS):
            continue
        body = data[off:off + size]
        if typ == SHT_RELA and entsize == RELA_SIZE and size % RELA_SIZE == 0:
            kept = bytearray()
            for e in range(0, size, RELA_SIZE):
                rinfo, = struct.unpack_from("<I", body, e + 4)
                if (rinfo & 0xFF) in dropped_types:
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
    that is not a little-endian Xtensa or RISC-V ET_REL."""
    if (len(data) < EHDR_SIZE or data[:4] != b"\x7fELF" or data[4] != 1
            or data[5] != 1):
        return []
    etype, machine = struct.unpack_from("<HH", data, 0x10)
    if etype != 1 or machine not in (EM_XTENSA, EM_RISCV):
        return []
    if accepted is None:
        accepted = (RISCV_ACCEPTED_RELOCS if machine == EM_RISCV
                    else APPLIED_RELOCS | IGNORED_RELOCS)
    shdrs = _shdrs(data)
    strsh, = struct.unpack_from("<H", data, 0x32)
    stroff = shdrs[strsh][4] if strsh < len(shdrs) else 0

    def name(sh):
        start = stroff + sh[0]
        return data[start:data.index(b"\0", start)]

    bad = []
    for sh in shdrs:
        typ, size, off, entsize, info = sh[1], sh[5], sh[4], sh[9], sh[7]
        if typ != SHT_RELA or entsize != RELA_SIZE or info >= len(shdrs):
            continue
        target = shdrs[info]
        tname = name(target)
        if not (target[2] & SHF_ALLOC and tname.startswith(_LOADED_PREFIXES)):
            continue
        for e in range(off, off + size - RELA_SIZE + 1, RELA_SIZE):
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
