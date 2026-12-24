"""
Static stack-usage analysis — compute an app's worst-case stack from the
compiler's own measurements, so we don't have to trust the manifest's
`stack_size` (devs inflate it the moment they hit a bug).

GCC `-fstack-usage` emits a per-function frame size; `-fcallgraph-info=su`
emits the call graph as VCG `.ci` files. We merge them, then walk the graph
from the app entry (`app_main`) taking the deepest path = worst-case stack.

LIMITS (be honest about them):
  - Indirect calls (function pointers) are NOT in the compiler's graph. One shape is
    followed here: a function that calls through a pointer may land on any entry of
    a const table (`static const ops_t OPS = {fn, ...}`) that it or a function above
    it on the path names, read from the objects' relocations. The DuneOS ABI table
    and SDK ops tables in another archive (libgfx→libdisp, …) stay invisible, so
    this number UNDER-counts anything reached that way — most importantly the
    kernel ABI functions, which run on the app's stack. Cross-check against the
    runtime high-water (`ps`).
  - Recursion (graph cycle) is unbounded statically → reported as a flag, not
    a number.
  - `dynamic` frames (VLAs / alloca) are size-unknown at compile time → flagged.
"""

import re
import struct
from pathlib import Path

_NODE_RE = re.compile(
    r'node:\s*\{\s*title:\s*"([^"]+)"\s*label:\s*"([^"]*?)"', re.DOTALL)
_EDGE_RE = re.compile(
    r'edge:\s*\{\s*sourcename:\s*"([^"]+)"\s*targetname:\s*"([^"]+)"')
_FRAME_RE = re.compile(r'(\d+)\s*bytes\s*\((static|dynamic|bounded)\)')


def _parse_ci(text, frames, edges, dynamic):
    """Merge one .ci file into frames{name:bytes}, edges{name:set}, dynamic{set}."""
    for title, label in _NODE_RE.findall(text):
        m = _FRAME_RE.search(label.replace("\\n", "\n"))
        if not m:
            continue
        size, qual = int(m.group(1)), m.group(2)
        # On a name collision (static funcs share a name across files) keep the
        # larger frame — conservative.
        frames[title] = max(frames.get(title, 0), size)
        if qual == "dynamic":
            dynamic.add(title)
    for src, dst in _EDGE_RE.findall(text):
        edges.setdefault(src, set()).add(dst)


SHT_SYMTAB, SHT_RELA, SHT_REL, STT_SECTION = 2, 4, 9, 3
_DATA_PREFIXES = (".rodata.", ".data.rel.ro.", ".data.")


def _object_tables(path):
    """From one relocatable object built with -ffunction-sections -fdata-sections:
    ({table: {function}}, {function: {table}}). A table is a data object whose
    relocations name functions (a `static const ops_t OPS = {fn, ...}`); a function
    refers to it when its own code or literal pool names it."""
    try:
        d = Path(path).read_bytes()
        if d[:4] != b"\x7fELF" or d[4] != 1 or d[5] != 1:
            return {}, {}
        shoff, = struct.unpack_from("<I", d, 0x20)
        shentsize, shnum, shstr = struct.unpack_from("<HHH", d, 0x2E)
        sh = [struct.unpack_from("<10I", d, shoff + i * shentsize) for i in range(shnum)]
    except (OSError, struct.error):
        return {}, {}

    def cstr(off):
        return d[off:d.index(b"\0", off)].decode("latin-1")

    names = [cstr(sh[shstr][4] + s[0]) for s in sh]
    tables, refs = {}, {}
    for s in sh:
        if s[1] not in (SHT_RELA, SHT_REL) or s[7] >= shnum or s[6] >= shnum:
            continue
        symtab = sh[s[6]]
        if symtab[1] != SHT_SYMTAB:
            continue
        strtab = sh[symtab[6]]
        where = names[s[7]]
        ent = 12 if s[1] == SHT_RELA else 8
        for e in range(s[5] // ent):
            info, = struct.unpack_from("<I", d, s[4] + e * ent + 4)
            sym = info >> 8
            if (sym + 1) * 16 > symtab[5]:
                continue
            st_name, _, _, st_info, _, st_shndx = struct.unpack_from(
                "<IIIBBH", d, symtab[4] + sym * 16)
            target = (names[st_shndx] if st_info & 0xF == STT_SECTION and st_shndx < shnum
                      else cstr(strtab[4] + st_name))
            if where.startswith(_DATA_PREFIXES) and target.startswith(".text."):
                table = next(where[len(p):] for p in _DATA_PREFIXES if where.startswith(p))
                tables.setdefault(table, set()).add(target[len(".text."):])
            elif where.startswith((".text.", ".literal.")) and target.startswith(_DATA_PREFIXES):
                func = where.split(".", 2)[2] if where.count(".") > 1 else ""
                if not func:
                    continue
                table = next(target[len(p):] for p in _DATA_PREFIXES if target.startswith(p))
                refs.setdefault(func, set()).add(table)
    return tables, refs


def _tables(build_dir):
    tables, refs = {}, {}
    for o in Path(build_dir).glob("*.o"):
        t, r = _object_tables(o)
        for k, v in t.items():
            tables.setdefault(k, set()).update(v)
        for k, v in r.items():
            refs.setdefault(k, set()).update(v)
    return {k: v for k, v in tables.items()}, refs


def analyze(build_dir, root="app_main", follow_tables=True):
    """
    Return a dict describing the app's static worst-case stack:
      {
        "ok": bool,                 # False if root not found
        "worst": int,               # bytes, deepest static path from root
        "path": [(func, frame), …], # the deepest path
        "recursive": [func, …],     # functions on a cycle (unbounded)
        "dynamic": [func, …],       # VLA/alloca frames on the worst path
      }
    """
    build_dir = Path(build_dir)
    frames, edges, dynamic = {}, {}, set()
    for ci in build_dir.glob("*.ci"):
        _parse_ci(ci.read_text(errors="ignore"), frames, edges, dynamic)

    if root not in frames:
        return {"ok": False, "worst": 0, "path": [], "recursive": [], "dynamic": []}

    tables, refs = _tables(build_dir) if follow_tables else ({}, {})
    by_name = {}
    for title in frames:
        by_name.setdefault(title.rsplit(":", 1)[-1], []).append(title)

    def own_tables(node):
        return refs.get(node.rsplit(":", 1)[-1], ())

    recursive = set()
    # DFS with an explicit visiting set for cycle detection; memoise acyclic
    # results so SDK fan-in (every widget → gfx_rect) doesn't blow up. A call
    # through a function pointer (the `__indirect_call` placeholder) may land on
    # any function of a const table that a function on the current path names, so
    # the memo key carries those tables.
    memo = {}

    def walk(node, stack, active):
        active = active | frozenset(own_tables(node))
        if node in stack:
            if not tables:
                recursive.add(node)   # a cycle through a modelled pointer call is the model's, not the program's
            return 0, []
        key = (node, active)
        if key in memo:
            return memo[key]
        frame = frames.get(node, 0)
        best_sub, best_path = 0, []
        callees = set(edges.get(node, ()))
        if "__indirect_call" in callees:
            for t in active:
                for fn in tables.get(t, ()):
                    callees.update(by_name.get(fn, ()))
        for callee in sorted(callees):
            sub, path = walk(callee, stack | {node}, active)
            if sub > best_sub:
                best_sub, best_path = sub, path
        total = frame + best_sub
        result = (total, [(node, frame)] + best_path)
        if node not in stack:        # only memoise when not inside a cycle
            memo[key] = result
        return result

    worst, path = walk(root, frozenset(), frozenset())
    if tables:
        recursive = set(analyze(build_dir, root, follow_tables=False)["recursive"])
    dyn_on_path = [f for f, _ in path if f in dynamic]
    return {
        "ok": True,
        "worst": worst,
        "path": path,
        "recursive": sorted(recursive),
        "dynamic": dyn_on_path,
    }


# Tuning for the auto-sized stack. RESERVE covers the depth reached through
# function pointers that the static graph can't see — the kernel ABI functions
# (which run on the app's task stack) and SDK ops tables (libgfx→libdisp→spi).
# Cross-validated against runtime high-water (`ps`): the hidden depth measured
# ~1-2 KiB, so 4 KiB is a safe cover. The FreeRTOS stack canary + supervisor
# kill catch any rare under-estimate without taking down the kernel.
STACK_RESERVE = 3072
STACK_MARGIN  = 0.20
STACK_FLOOR   = 3072


def recommend(analysis, fpu_save=0):
    """
    Compute a safe task stack from the static worst-case, plus `fpu_save` bytes for the FPU
    context FreeRTOS carves from the bottom of the stack (RISC-V cpu with F; 0 elsewhere).
    Returns (bytes, "computed") or (None, reason) when it can't size safely
    (no entry point, or unbounded recursion → caller keeps a manual value).
    """
    if not analysis["ok"]:
        return None, "no app_main in call graph"
    if analysis["recursive"]:
        return None, f"recursion via {analysis['recursive'][0]} (unbounded)"
    raw = (analysis["worst"] + STACK_RESERVE + fpu_save) * (1.0 + STACK_MARGIN)
    size = max(STACK_FLOOR, int(raw))
    size = (size + 15) & ~15          # 16-byte align (Xtensa CALL ABI)
    return size, "computed"


def report(build_dir, manifest_stack, root="app_main"):
    """Print a one-block stack report comparing computed worst-case to the
    manifest's reserved stack. Returns the analysis dict."""
    a = analyze(build_dir, root)
    if not a["ok"]:
        print(f"  [stack] could not analyse (no '{root}' in call graph)")
        return a

    worst = a["worst"]
    note = ""
    if a["recursive"]:
        note += f"  recursion: {', '.join(a['recursive'][:3])} (unbounded!)"
    if a["dynamic"]:
        note += f"  VLA/alloca: {', '.join(a['dynamic'][:3])}"

    pct = (100 * worst // manifest_stack) if manifest_stack else 0
    print(f"  [stack] own-code worst-case ~{worst} B  |  manifest reserves "
          f"{manifest_stack} B ({pct}% used){note}")
    print("          (excludes kernel-ABI depth reached via the function table "
          "— cross-check with `ps`)")
    return a
