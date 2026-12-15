"""POSIX-01: the PSE53 conformance inventory, generated.

An app reaches an interface through a kernel export, a libdune definition, or
what the toolchain headers resolve inline. The page classifies every PSE53
interface by those three channels. Exports and their permission tokens come
from `dbt.symcheck`; the header channel comes from a probe record (a tracked
JSON file) that `dbt posix --probe` rebuilds wherever the Xtensa compiler
exists, so CI, which has none, still regenerates the page byte for byte.
"""

import json
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

import yaml

from . import symcheck
from .constants import DUNEOS_ROOT, SDK_INCLUDE

CATALOG = "tools/dbt/posix_pse53.yaml"
PROBE = "tools/dbt/posix_probe.json"
PAGE = "docs/dev/posix-conformance.md"
LIBDUNE_GLOB = "libdune/src/*.c"

LEVELS = ("PSE51", "PSE52", "PSE53")
PROVIDED, PARTIAL, ABSENT, BY_DESIGN = (
    "provided", "partial", "absent", "absent by design")
STATUSES = (PROVIDED, PARTIAL, ABSENT, BY_DESIGN)

_PERM_PREFIX = "DUNEOS_PERM_"
_FUNC_DEF = re.compile(
    r"^(?!static\b|typedef\b|extern\b)[A-Za-z_][\w \t\*]*?[ \t\*](\w+)\([^;\n]*$",
    re.MULTILINE)


class CatalogError(ValueError):
    pass


class ProbeUnavailable(RuntimeError):
    pass


@dataclass(frozen=True)
class Entry:
    name: str
    header: str
    level: str
    unit: str
    plan: str = ""
    partial: str = ""
    by_design: str = ""
    via: str = ""
    plan_partial: bool = False


@dataclass(frozen=True)
class Row:
    name: str
    unit: str
    level: str
    header: str
    status: str
    source: str
    perm: str
    condition: str
    missing: str


def load_catalog(text: str) -> list:
    data = yaml.safe_load(text) or {}
    notes = data.get("notes") or {}
    via = {n: h for h, names in (data.get("via") or {}).items() for n in names}
    entries, seen = [], set()
    for group in data.get("groups") or []:
        unit, level = group.get("unit"), group.get("level")
        if not unit:
            raise CatalogError("a group has no unit")
        if level not in LEVELS:
            raise CatalogError(f"{unit}: level {level!r} is not one of {LEVELS}")
        for header, names in (group.get("headers") or {}).items():
            for name in names:
                if name in seen:
                    raise CatalogError(f"duplicate interface {name}")
                if not header:
                    raise CatalogError(f"{name}: no header")
                seen.add(name)
                note = notes.get(name) or {}
                if note.get("partial") and note.get("by_design"):
                    raise CatalogError(f"{name}: both partial and by_design")
                entries.append(Entry(
                    name, header, level, unit,
                    str(note.get("plan") or group.get("plan") or ""),
                    str(note.get("partial") or ""),
                    str(note.get("by_design") or ""),
                    via.get(name, ""),
                    bool(note.get("plan") or group.get("plan_partial"))))
    stray = sorted((set(notes) | set(via)) - seen)
    if stray:
        raise CatalogError(f"notes for unlisted interfaces: {', '.join(stray)}")
    return entries


def libdune_defs(texts) -> set:
    return {m.group(1) for text in texts.values()
            for m in _FUNC_DEF.finditer(text)}


def export_table(symbols_text: str):
    """(name -> permission token or None, name -> guard macros), superset view."""
    every = set(symcheck._GUARDED)
    perms = symcheck.exported_perms(symbols_text, every)
    guards = {}
    for macro in symcheck._GUARDED:
        without = symcheck.exported_perms(symbols_text, every - {macro})
        for name in perms:
            if name not in without:
                guards.setdefault(name, []).append(macro)
    return perms, guards


def classify(entries, symbols_text, libdune_texts, probe) -> list:
    perms, guards = export_table(symbols_text)
    defined = libdune_defs(libdune_texts)
    provided = set(perms) | defined
    probes = probe["interfaces"]
    rows = []
    for e in entries:
        if e.name not in probes:
            raise CatalogError(f"{e.name}: not in the probe record")
        p = probes[e.name]
        undefined = list(p.get("undefined", []))
        unresolved = [u for u in undefined if u not in provided]
        resolvable = bool(p["compiles"]) and not unresolved
        declared = p.get("declared_by") or e.header
        deps = [u for u in [e.name] + undefined if u not in defined]
        macros = sorted({m for u in deps for m in guards.get(u, ())})
        tokens = sorted({perms[u][len(_PERM_PREFIX):] for u in deps
                         if perms.get(u)})
        source = ("kernel" if e.name in perms
                  else "libdune" if e.name in defined else "header")
        parts = []
        if e.by_design:
            if resolvable:
                raise CatalogError(
                    f"{e.name}: marked absent by design but resolvable")
            status = BY_DESIGN
            parts.append(e.by_design)
        elif not resolvable:
            if e.partial:
                raise CatalogError(
                    f"{e.name}: a partial note on an unresolvable interface")
            status = ABSENT
            parts.append(f"not declared by <{e.header}>" if not p["compiles"]
                         else "undefined: " + ", ".join(unresolved))
        elif macros or e.partial or declared != e.header:
            status = PARTIAL
            if declared != e.header:
                parts.append(f"declared by <{declared}>, not <{e.header}>")
            if e.partial:
                parts.append(e.partial)
            if macros:
                parts.append("only on a board with " + ", ".join(macros))
        else:
            status = PROVIDED
        if e.plan and (status in (ABSENT, BY_DESIGN)
                       or (status == PARTIAL and e.plan_partial)):
            parts.append(f"planned: {e.plan}")
        resolved = status in (PROVIDED, PARTIAL)
        rows.append(Row(
            e.name, e.unit, e.level, e.header, status,
            source if resolved else "-",
            ", ".join(tokens) if resolved else "",
            ", ".join(macros) if resolved else "",
            "; ".join(parts)))
    rows.sort(key=lambda r: (LEVELS.index(r.level), r.unit, r.name))
    return rows


def counts(rows) -> dict:
    out = {}
    for i, level in enumerate(LEVELS):
        scope = LEVELS[:i + 1]
        sub = [r for r in rows if r.level in scope]
        out[level] = {s: sum(1 for r in sub if r.status == s) for s in STATUSES}
        out[level]["total"] = len(sub)
    return out


def _cell(text: str) -> str:
    return text.replace("|", "\\|")


def render(rows, probe) -> str:
    lines = [
        "# POSIX conformance inventory (PSE53)",
        "",
        "<!-- Generated by `dbt posix`. Do not edit: change symbols.c, libdune,",
        "tools/dbt/posix_pse53.yaml or the probe record, then regenerate. -->",
        "",
        "This page measures how much of the IEEE 1003.13 **PSE53** interface list an",
        "app can link and call today. It is a measurement, not a conformance claim:",
        "`fork` and the `exec` family cannot exist without an MMU, so DuneOS cannot be",
        "PSE53 conformant, and answers them with `posix_spawn` (POSIX-05). PSE53",
        "contains PSE52 (adds a filesystem), which contains PSE51.",
        "",
        "An app reaches an interface through one of three channels:",
        "",
        "- **kernel**: a row of the export table (`kernel/duneos_kernel/src/symbols.c`);",
        "- **libdune**: a function `libdune/src/*.c` defines inside the app;",
        "- **header**: what the PicoLibc headers resolve inline, with no libc archive",
        "  linked (`-nostdlib`). The header probe is recorded in",
        "  `tools/dbt/posix_probe.json`, produced by "
        f"`{probe['toolchain']}`.",
        "",
        "Status values:",
        "",
        "- **provided**: resolvable on every board, no known limitation;",
        "- **partial**: resolvable, but guarded by a board `CONFIG_*` (shown in the",
        "  condition column, superset view) or limited as the last column says;",
        "- **absent**: not resolvable; the loader refuses an app that imports it;",
        "- **absent by design**: cannot exist on a system without an MMU.",
        "",
        "A permission in the permission column is a manifest declaration, not a gap.",
        "Only callable interfaces are listed. The XSI and other options outside PSE53",
        "(`strlcpy`, `usleep`, `gettimeofday` and the like) are not.",
        "",
        "## Summary",
        "",
        "| Profile | Provided | Partial | Absent | Absent by design | Total |",
        "| --- | --- | --- | --- | --- | --- |",
    ]
    for level, c in counts(rows).items():
        lines.append(f"| {level} | {c[PROVIDED]} | {c[PARTIAL]} | {c[ABSENT]} "
                     f"| {c[BY_DESIGN]} | {c['total']} |")
    lines += [
        "",
        "PSE52 counts the PSE51 and PSE52 rows; PSE53 counts all of them.",
        "",
        "## Interfaces",
        "",
        "| Interface | Unit | Level | Header | Status | Source | Permission "
        "| Board condition | Missing or planned |",
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for r in rows:
        cells = (f"`{r.name}`", r.unit, r.level, f"`{r.header}`", r.status,
                 r.source, r.perm, r.condition, r.missing)
        lines.append("| " + " | ".join(_cell(c) for c in cells) + " |")
    return "\n".join(lines) + "\n"


def generate(symbols_text, libdune_texts, catalog_text, probe_text) -> str:
    probe = json.loads(probe_text)
    return render(
        classify(load_catalog(catalog_text), symbols_text, libdune_texts, probe),
        probe)


def find_compiler() -> dict:
    from .toolchain import esp_idf
    try:
        return esp_idf.find_compiler("xtensa-esp32s3", "esp32s3")
    except SystemExit as exc:
        raise ProbeUnavailable(
            "xtensa-esp32s3-elf-gcc not found: install ESP-IDF or set IDF_PATH"
        ) from exc


def _compiler_flags(tc: dict) -> list:
    from .toolchain import esp_idf
    cfg = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3"}}
    return esp_idf.cflags(cfg, tc) + [f"-I{SDK_INCLUDE}", "-w"]


def toolchain_id(tc: dict) -> str:
    out = subprocess.run([str(tc["cc"]), "--version"], capture_output=True,
                         text=True, check=True).stdout
    return out.splitlines()[0].strip()


def _compile(cc, flags, src: Path, obj: Path, body: str):
    src.write_text(body)
    done = subprocess.run([str(cc)] + flags + ["-c", str(src), "-o", str(obj)],
                          capture_output=True)
    if done.returncode != 0:
        return None
    return sorted(set(symcheck.undefined_symbols(obj.read_bytes())))


def _probe_one(cc, flags, entry, workdir: Path, index: int) -> tuple:
    src = workdir / f"p{index}.c"
    obj = workdir / f"p{index}.o"
    for header in [entry.header] + ([entry.via] if entry.via else []):
        undefined = _compile(
            cc, flags, src, obj,
            f"#include <{header}>\n"
            f"const void *const posix_probe_ref = (const void *)&{entry.name};\n")
        record = {"compiles": True, "declared_by": header}
        if undefined is None or entry.name in undefined:
            for args in ("0", "0,0", "0,0,0", "0,0,0,0", ""):
                inline = _compile(
                    cc, flags, src, obj,
                    f"#include <{header}>\n"
                    f"int posix_probe_fn(void) {{ (void){entry.name}({args}); "
                    f"return 0; }}\n")
                if inline is not None and entry.name not in inline:
                    undefined = inline
                    record["inline"] = True
                    break
        if undefined is not None:
            record["undefined"] = undefined
            return entry.name, record
    return entry.name, {"compiles": False, "undefined": []}


def run_probe(entries, tc: dict, workdir: Path, jobs: int = 8) -> dict:
    flags = _compiler_flags(tc)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        results = pool.map(
            lambda ie: _probe_one(tc["cc"], flags, ie[1], workdir, ie[0]),
            enumerate(entries))
        interfaces = dict(sorted(results))
    return {"toolchain": toolchain_id(tc), "target": "xtensa-esp32s3",
            "interfaces": interfaces}


def probe_text(record: dict) -> str:
    return json.dumps(record, indent=1, sort_keys=True) + "\n"


def read_inputs(root: Path) -> tuple:
    libdune = {str(p.relative_to(root)): p.read_text()
               for p in sorted(root.glob(LIBDUNE_GLOB))}
    return ((root / symcheck.SYMBOLS_C).read_text(), libdune,
            (root / CATALOG).read_text(), (root / PROBE).read_text())


def cmd_posix(args) -> None:
    root = DUNEOS_ROOT
    out = Path(args.out) if args.out else root / PAGE
    if args.probe:
        try:
            tc = find_compiler()
        except ProbeUnavailable as exc:
            print(f"dbt posix --probe: {exc}", file=sys.stderr)
            sys.exit(1)
        entries = load_catalog((root / CATALOG).read_text())
        with tempfile.TemporaryDirectory() as work:
            record = run_probe(entries, tc, Path(work))
        (root / PROBE).write_text(probe_text(record))
        print(f"  probe record: {len(record['interfaces'])} interfaces, "
              f"{record['toolchain']}")
    page = generate(*read_inputs(root))
    if args.check:
        if not out.is_file() or out.read_text() != page:
            print(f"{out} is stale: run `dbt posix`", file=sys.stderr)
            sys.exit(1)
        print(f"  {out.name} is current")
        return
    out.write_text(page)
    print(f"  wrote {out}")
