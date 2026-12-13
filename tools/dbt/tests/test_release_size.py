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


def test_lfs_blocks_rounds_up_and_inlines_tiny_files():
    assert system.lfs_blocks(100) == 0
    assert system.lfs_blocks(4092) == 1
    assert system.lfs_blocks(4093) == 2
    assert system.lfs_blocks(4616) == 2


def test_staged_flash_bytes_counts_apps_icons_etc_and_directories(monkeypatch, tmp_path):
    (tmp_path / "assets" / "icons").mkdir(parents=True)
    (tmp_path / "assets" / "icons" / "application.png").write_bytes(b"x")
    etc = tmp_path / "boards" / "b" / "etc" / "splash"
    etc.mkdir(parents=True)
    (etc / "config.yaml").write_text("k: v\n")
    (etc / "skip.example").write_text("x" * 5000)
    png = (b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 13) + b"IHDR"
           + struct.pack(">II", 100, 50))
    (etc / "logo.png").write_bytes(png)
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(flashimg, "_board_display_size", lambda board: (50, 50))
    monkeypatch.setattr(system, "app_staged_size", lambda name: 10000)
    monkeypatch.setattr(system, "_app_entry",
                        lambda name: (tmp_path, {"icon": "wifi"}))
    got = system.staged_flash_bytes(
        {"board": "b", "apps_flash": ["a", "a", "c"]})
    # apps: 2 x 3 blocks; icons wifi + application: 2 x 2 blocks; logo scaled
    # to 50x25 RGB565 = 2508 B: 1 block; dirs: root, /bin, /share/icons, /etc
    # at 2 blocks each plus the nested pairs = 12
    assert got == (6 + 4 + 1 + 12) * 4096
