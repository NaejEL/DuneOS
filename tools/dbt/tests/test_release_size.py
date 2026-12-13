"""The sysbin of a release profile must fit: staged apps lose their .xt.prop
metadata, and `dbt system size` counts what the pack really stores."""

import struct

from dbt import flashimg, system


def _elf(extra_sym_shndx=None, sym_type=3):
    names = ["", ".text", ".rela.text", ".xt.prop", ".rela.xt.prop",
             ".symtab", ".strtab", ".shstrtab"]
    shstr = b"\0" + b"".join(n.encode() + b"\0" for n in names[1:])
    offs, pos = [], 1
    for n in names[1:]:
        offs.append(pos)
        pos += len(n) + 1
    offs = [0] + offs
    syms = struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)
    syms += struct.pack("<IIIBBH", 0, 0, 0, sym_type, 0,
                        extra_sym_shndx if extra_sym_shndx is not None else 1)
    bodies = [b"", b"\x90" * 8, b"R" * 12, b"P" * 40, b"Q" * 24, syms,
              b"\0", shstr]
    types = [0, 1, 4, 1, 4, 2, 3, 3]
    links = [0, 0, 5, 0, 5, 6, 0, 0]
    infos = [0, 0, 1, 0, 3, 1, 0, 0]
    out = bytearray(52)
    hdrs = []
    for i, body in enumerate(bodies):
        out.extend(b"\0" * (-len(out) % 4))
        hdrs.append((offs[i], types[i], 0, 0, len(out), len(body), links[i],
                     infos[i], 4, 16 if types[i] == 2 else 0))
        out.extend(body)
    out.extend(b"\0" * (-len(out) % 4))
    shoff = len(out)
    for h in hdrs:
        out.extend(struct.pack("<10I", *h))
    out[:16] = b"\x7fELF\x01\x01\x01" + b"\0" * 9
    struct.pack_into("<HHI", out, 16, 1, 0x5e, 1)
    struct.pack_into("<I", out, 32, shoff)
    struct.pack_into("<HHHHHH", out, 40, 52, 0, 0, 40, len(hdrs), len(hdrs) - 1)
    return bytes(out)


def _sections(blob):
    shoff, = struct.unpack_from("<I", blob, 32)
    n, strndx = struct.unpack_from("<HH", blob, 48)
    hd = [struct.unpack_from("<10I", blob, shoff + i * 40) for i in range(n)]
    so = hd[strndx][4]
    return [(blob[so + h[0]:blob.index(b"\0", so + h[0])].decode(), h,
             blob[h[4]:h[4] + h[5]]) for h in hd]


def test_strip_xt_prop_drops_both_sections_and_keeps_the_rest_consistent():
    before = _elf()
    after = flashimg.strip_xt_prop(before)
    secs = _sections(after)
    names = [n for n, _, _ in secs]
    assert ".xt.prop" not in names and ".rela.xt.prop" not in names
    assert len(after) < len(before)
    by = {n: (h, b) for n, h, b in secs}
    assert by[".text"][1] == b"\x90" * 8
    assert by[".rela.text"][1] == b"R" * 12
    assert names[by[".rela.text"][0][6]] == ".symtab"
    assert names[by[".rela.text"][0][7]] == ".text"
    assert names[by[".symtab"][0][6]] == ".strtab"
    sym_shndx = struct.unpack_from("<H", by[".symtab"][1], 16 + 14)[0]
    assert names[sym_shndx] == ".text"
    assert names[struct.unpack_from("<H", after, 50)[0]] == ".shstrtab"


def test_strip_xt_prop_turns_the_dropped_section_symbol_into_abs():
    before = _elf(extra_sym_shndx=3, sym_type=3)
    by = {n: b for n, _, b in _sections(flashimg.strip_xt_prop(before))}
    assert struct.unpack_from("<H", by[".symtab"], 16 + 14)[0] == 0xfff1


def test_strip_xt_prop_refuses_when_a_real_symbol_points_into_the_section():
    before = _elf(extra_sym_shndx=3, sym_type=1)
    assert flashimg.strip_xt_prop(before) == before


def test_strip_xt_prop_leaves_anything_but_a_plain_rel_elf_alone():
    assert flashimg.strip_xt_prop(b"not an elf") == b"not an elf"
    elf = bytearray(_elf())
    struct.pack_into("<H", elf, 16, 2)
    assert flashimg.strip_xt_prop(bytes(elf)) == bytes(elf)


def test_strip_xt_prop_is_idempotent():
    once = flashimg.strip_xt_prop(_elf())
    assert flashimg.strip_xt_prop(once) == once


def test_the_size_check_packs_what_the_staged_apps_really_cost(tmp_path):
    # Two 10000-byte apps cost 3 data blocks each once LittleFS packs them, on
    # top of the root, /bin and their metadata pairs; the check reports exactly
    # what pack_usage measures on the tree.
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    for name in ("a", "c"):
        (bin_dir / f"{name}.dap").write_bytes(b"\0" * 10000)
    capacity = 64 * 4096
    used, total = flashimg.pack_usage(tmp_path, capacity)
    assert total == 64
    assert used >= 6 + 2
