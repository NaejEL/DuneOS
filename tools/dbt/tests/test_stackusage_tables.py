"""stackusage follows a const table of function pointers (the worst case of a daemon's ops table)."""

import struct

from dbt import stackusage


def _elf(sections, relas, syms, externs=()):
    """A little-endian ELF32 relocatable: sections {name: bytes}, relas {target section:
    [(offset, symbol name)]}, syms [section names that get a section symbol]."""
    names = [""] + list(sections) + [f".rela{t}" for t in relas] + [".symtab", ".strtab", ".shstrtab"]
    shstr = b"\0" + b"\0".join(n.encode() for n in names[1:]) + b"\0"
    nameoff = {n: shstr.index(n.encode() + b"\0") if n else 0 for n in names}
    secidx = {n: i for i, n in enumerate(names)}
    symtab = b"\0" * 16
    symidx = {}
    for n in syms:
        symidx[n] = len(symtab) // 16
        symtab += struct.pack("<IIIBBH", 0, 0, 0, 3, 0, secidx[n])
    strtab = b"\0"
    for n in externs:
        symidx[n] = len(symtab) // 16
        symtab += struct.pack("<IIIBBH", len(strtab), 0, 0, 0x10, 0, 0)
        strtab += n.encode() + b"\0"
    bodies = {n: sections[n] for n in sections}
    for t, rows in relas.items():
        bodies[f".rela{t}"] = b"".join(struct.pack("<III", off, (symidx[sym] << 8) | 1, 0)
                                       for off, sym in rows)
    bodies[".symtab"], bodies[".strtab"], bodies[".shstrtab"] = symtab, strtab, shstr
    out = bytearray(b"\0" * 52)
    hdrs = [struct.pack("<10I", *([0] * 10))]
    for n in names[1:]:
        body = bodies[n]
        off = len(out)
        out += body
        out += b"\0" * (-len(out) % 4)
        typ = 4 if n.startswith(".rela") else 2 if n == ".symtab" else 3 if n == ".shstrtab" else 1
        link = secidx[".symtab"] if typ == 4 else secidx[".strtab"] if n == ".symtab" else 0
        info = secidx[n[5:]] if typ == 4 else 0
        hdrs.append(struct.pack("<10I", nameoff[n], typ, 0, 0, off, len(body), link, info, 4,
                                12 if typ == 4 else 16 if n == ".symtab" else 0))
    shoff = len(out)
    out += b"".join(hdrs)
    out[0:16] = b"\x7fELF\x01\x01\x01" + b"\0" * 9
    struct.pack_into("<HHIIIIIHHHHHH", out, 16, 1, 94, 1, 0, 0, shoff, 0, 52, 0, 0, 40,
                     len(hdrs), secidx[".shstrtab"])
    return bytes(out)


def _title(n):
    return n if n in ("app_main", "__indirect_call") else f"m.c:{n}"


def _ci(frames, edges):
    nodes = "".join(f'node: {{ title: "{_title(n)}" label: "{n}\\nm.c:1:1\\n{b} bytes (static)\\n0 dynamic objects" }}\n'
                    for n, b in frames.items())
    nodes += 'node: { title: "__indirect_call" label: "__indirect_call" }\n'
    return nodes + "".join(
        f'edge: {{ sourcename: "{_title(s)}" targetname: "{_title("__indirect_call" if d == "*" else d)}" }}\n'
        for s, d in edges)


def _build(tmp_path, table_named_by_caller=True):
    tmp_path.joinpath("m.ci").write_text(_ci(
        {"app_main": 100, "caller": 50, "op_a": 300, "op_b": 200},
        [("app_main", "caller"), ("caller", "*")]))
    secs = {".text.app_main": b"\0" * 8, ".text.caller": b"\0" * 8, ".text.op_a": b"\0" * 8,
            ".text.op_b": b"\0" * 8, ".rodata.OPS": b"\0" * 8}
    relas = {".rodata.OPS": [(0, ".text.op_a"), (4, ".text.op_b")]}
    if table_named_by_caller:
        relas[".text.caller"] = [(0, ".rodata.OPS")]
    tmp_path.joinpath("m.o").write_bytes(_elf(secs, relas, list(secs)))


def test_a_call_through_a_table_the_caller_names_counts_its_deepest_entry(tmp_path):
    _build(tmp_path)
    a = stackusage.analyze(tmp_path)
    assert a["worst"] == 100 + 50 + 300
    assert [n.rsplit(":", 1)[-1] for n, _ in a["path"]] == ["app_main", "caller", "op_a"]
    assert a["recursive"] == []


def test_a_table_no_function_on_the_path_names_adds_nothing(tmp_path):
    _build(tmp_path, table_named_by_caller=False)
    assert stackusage.analyze(tmp_path)["worst"] == 150


def test_the_old_walk_is_still_available(tmp_path):
    _build(tmp_path)
    assert stackusage.analyze(tmp_path, follow_tables=False)["worst"] == 150


def _cycle_build(tmp_path, edges, frames):
    tmp_path.joinpath("m.ci").write_text(_ci(frames, edges))


def test_recursion_through_a_followed_pointer_reads_unbounded(tmp_path):
    _cycle_build(tmp_path, [("app_main", "caller"), ("caller", "*"), ("op_a", "caller")],
                 {"app_main": 100, "caller": 50, "op_a": 300, "op_b": 200})
    secs = {".text.app_main": b"\0" * 8, ".text.caller": b"\0" * 8, ".text.op_a": b"\0" * 8,
            ".text.op_b": b"\0" * 8, ".rodata.OPS": b"\0" * 8}
    relas = {".rodata.OPS": [(0, ".text.op_a"), (4, ".text.op_b")], ".text.caller": [(0, ".rodata.OPS")]}
    tmp_path.joinpath("m.o").write_bytes(_elf(secs, relas, list(secs)))
    a = stackusage.analyze(tmp_path)
    assert a["recursive"] != []


def test_a_result_cut_inside_a_cycle_is_never_stored(tmp_path):
    # app_main -> a -> b -> a (cycle), and app_main -> b: b alone is 4 deep, 1+... the cut walk
    # from a must not be served to the direct call of b.
    _cycle_build(tmp_path, [("app_main", "a"), ("a", "b"), ("b", "a"), ("app_main", "b"), ("b", "c")],
                 {"app_main": 10, "a": 50, "b": 40, "c": 4000})
    secs = {".text.app_main": b"\0" * 8}
    tmp_path.joinpath("m.o").write_bytes(_elf(secs, {}, list(secs)))
    a = stackusage.analyze(tmp_path)
    assert a["worst"] >= 10 + 50 + 40 + 4000


def test_a_table_another_object_defines_is_followed_by_its_symbol_name(tmp_path):
    tmp_path.joinpath("m.ci").write_text(_ci(
        {"app_main": 100, "caller": 50, "op_a": 300, "op_b": 200},
        [("app_main", "caller"), ("caller", "*")]))
    secs = {".text.app_main": b"\0" * 8, ".text.caller": b"\0" * 8, ".text.op_a": b"\0" * 8,
            ".text.op_b": b"\0" * 8}
    tmp_path.joinpath("m.o").write_bytes(_elf(
        secs, {".text.caller": [(0, "OPS")]}, list(secs), externs=["OPS"]))
    secs2 = {".text.op_a": b"\0" * 8, ".text.op_b": b"\0" * 8, ".rodata.OPS": b"\0" * 8}
    tmp_path.joinpath("n.o").write_bytes(_elf(
        secs2, {".rodata.OPS": [(0, ".text.op_a"), (4, ".text.op_b")]}, list(secs2)))
    assert stackusage.analyze(tmp_path)["worst"] == 100 + 50 + 300


def test_a_result_cut_by_a_cycle_already_known_is_still_not_stored(tmp_path):
    # app_main -> a -> b -> a; a -> c; app_main -> k -> a; app_main -> z -> b. The deepest path
    # is app_main, z, b, a, c: a cut walk of a (from b, with a on the path) must not be served
    # to the later callers of a or b.
    frames = {"app_main": 10, "a": 100, "b": 200, "c": 4000, "k": 50, "z": 3000}
    edges = [("app_main", "a"), ("a", "b"), ("b", "a"), ("a", "c"), ("app_main", "k"),
             ("k", "a"), ("app_main", "z"), ("z", "b")]
    _cycle_build(tmp_path, edges, frames)
    tmp_path.joinpath("m.o").write_bytes(_elf({".text.app_main": b"\0" * 8}, {}, [".text.app_main"]))
    out = {}
    for s, d in edges:
        out.setdefault(s, []).append(d)

    def brute(n, path):
        best = 0
        for d in out.get(n, []):
            if d not in path:
                best = max(best, brute(d, path | {d}))
        return frames[n] + best

    a = stackusage.analyze(tmp_path)
    assert a["worst"] == brute("app_main", {"app_main"}) == 10 + 3000 + 200 + 100 + 4000
    assert set(a["recursive"]) >= {"a", "b"} or a["recursive"] != []
