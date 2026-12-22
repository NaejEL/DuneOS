"""The PSE52 + sockets + spawn conformance inventory, generated.

An app reaches an interface through a kernel export, a libdune definition, or
what the toolchain headers resolve inline. The page classifies every listed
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
from dataclasses import dataclass, replace
from pathlib import Path

import yaml

from . import posix_suite
from . import symcheck
from .constants import APP_STD_INCLUDE, DUNEOS_ROOT, SDK_INCLUDE

CATALOG = "tools/dbt/posix_profile.yaml"
PROBE = "tools/dbt/posix_probe.json"
PAGE = "docs/dev/posix-conformance.md"
LIBC_POLICY = "tools/dbt/libc_pure.yaml"
LIBDUNE_GLOB = "libdune/src/*.c"

LEVELS = ("PSE51", "PSE52", "EXT-SOCKETS", "EXT-SPAWN", "EXT-TERMIOS")
PROVIDED, PARTIAL, ABSENT = "provided", "partial", "absent"
STATUSES = (PROVIDED, PARTIAL, ABSENT)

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
    partial: str = ""
    via: str = ""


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
    suite: tuple = ()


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
                entries.append(Entry(
                    name, header, level, unit,
                    str(note.get("partial") or ""),
                    via.get(name, "")))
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


def libc_policy(text: str) -> tuple:
    """(names linked from libc.a, libgcc name pattern) of libc_pure.yaml."""
    data = yaml.safe_load(text) if text else {}
    pattern = re.compile(data.get("libgcc_pattern") or r"(?!)")
    return frozenset(data.get("libc") or ()), pattern


def classify(entries, symbols_text, libdune_texts, probe, libc_text="") -> list:
    perms, guards = export_table(symbols_text)
    defined = libdune_defs(libdune_texts)
    pure, runtime = libc_policy(libc_text)
    provided = set(perms) | defined | pure
    probes = probe["interfaces"]
    rows = []
    for e in entries:
        if e.name not in probes:
            raise CatalogError(f"{e.name}: not in the probe record")
        p = probes[e.name]
        undefined = list(p.get("undefined", []))
        unresolved = [u for u in undefined
                      if u not in provided and not runtime.match(u)]
        resolvable = bool(p["compiles"]) and not unresolved
        declared = p.get("declared_by") or e.header
        deps = [u for u in [e.name] + undefined if u not in defined]
        macros = sorted({m for u in deps for m in guards.get(u, ())})
        tokens = sorted({perms[u][len(_PERM_PREFIX):] for u in deps
                         if perms.get(u)})
        linkable = e.name in perms or e.name in defined or e.name in pure
        source = ("kernel" if e.name in perms
                  else "libdune" if e.name in defined
                  else "libc" if e.name in pure and not p.get("inline")
                  else "header")
        parts = []
        if not resolvable:
            if e.partial:
                raise CatalogError(
                    f"{e.name}: a partial note on an unresolvable interface")
            status = ABSENT
            if p["compiles"]:
                parts.append("undefined: " + ", ".join(unresolved))
            else:
                parts.append(
                    f"<{e.header}> is missing from the toolchain"
                    if p.get("header_missing")
                    else f"not declared by <{e.header}>")
                if linkable:
                    parts.append("the app must declare the prototype itself")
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
        shown = status in (PROVIDED, PARTIAL) or linkable
        rows.append(Row(
            e.name, e.unit, e.level, e.header, status,
            source if shown else "-",
            ", ".join(tokens) if shown else "",
            ", ".join(macros) if shown else "",
            "; ".join(parts)))
    rows.sort(key=lambda r: (LEVELS.index(r.level), r.unit, r.name))
    return rows


def counts(rows) -> dict:
    scopes = {"PSE51": ("PSE51",), "PSE52": ("PSE51", "PSE52"),
              "EXT-SOCKETS": ("EXT-SOCKETS",), "EXT-SPAWN": ("EXT-SPAWN",),
              "EXT-TERMIOS": ("EXT-TERMIOS",), "DuneOS target": LEVELS}
    out = {}
    for label, scope in scopes.items():
        sub = [r for r in rows if r.level in scope]
        out[label] = {s: sum(1 for r in sub if r.status == s) for s in STATUSES}
        out[label]["total"] = len(sub)
    return out


SUITE_RUN_STEPS = (
    "1. Build every suite app and copy it to the SD card with one command, the board",
    "   set in `.duneos_board`: `python3 tools/dbt.py buildall <sd>`. It builds and",
    "   deploys every app of the tree, the suite apps among them (they are never part",
    "   of a system image).",
    "2. Mount the SD card on the board: the script's first step lists the suite apps",
    "   it finds there.",
    "3. With the board on USB, run the script and keep its transcript:",
    "   `python3 tools/dbt.py shell script tests/board/posix-suite.yaml --usb <port> --log suite.log`.",
    "4. Record it: `python3 tools/dbt.py posix --record suite.log --board <board>`.",
    "5. Regenerate this page: `python3 tools/dbt.py posix`, and commit the results file",
    "   `tools/dbt/posix_results.json` with it.",
)


def _tally(rows, board):
    tested = passed = 0
    for r in rows:
        word = dict(r.suite).get(board, "untested")
        if word in ("pass", "fail", "unresolved", "unsupported"):
            tested += 1
        if word == "pass":
            passed += 1
    return tested, passed


def _suite_section(rows, boards) -> list:
    lines = [
        "## The conformance suite",
        "",
        "The table above says an interface can be linked. The conformance suite says",
        "whether it behaves: `apps/user/posix_suite/` holds one app per area, each a",
        "list of cases that print `POSIXTS <app> <case> <result> <interfaces>`. The",
        "same case sources also build for a host and run against the host libc, which",
        "only proves the cases assert POSIX behaviour; host results never reach this",
        "page. Results here come from a run on a board.",
        "",
        "A suite column shows, per recorded board: `pass` (every case naming the",
        "interface passed), `fail`, `unresolved` (the app ended early or a case could",
        "not set itself up), `unsupported` (the call answers `ENOSYS`), or `untested`.",
        "A result recorded for sources that changed since is shown as `untested (stale)`.",
        "A failing case turns a `provided` row into `partial` and the limitation names",
        "the case and the board. A result never upgrades a status: an absent row stays",
        "absent.",
        "",
    ]
    if boards:
        lines += ["| Board | Interfaces tested | Interfaces passed |",
                  "| --- | --- | --- |"]
        for b in boards:
            tested, passed = _tally(rows, b)
            lines.append(f"| {b} | {tested} | {passed} |")
        lines.append("")
    else:
        lines += ["No suite run is recorded yet.", ""]
    lines += ["### Running the suite", ""]
    lines += list(SUITE_RUN_STEPS)
    lines += [""]
    return lines


def apply_suite(rows, suite, digests, results) -> tuple:
    """(rows with the suite outcome and failures applied, recorded boards)."""
    boards = tuple(sorted(results["boards"]))
    out = []
    for r in rows:
        per_board, notes = [], []
        for b in boards:
            word, failing = posix_suite.outcome(r.name, suite, digests, results["boards"][b])
            per_board.append((b, word))
            if failing:
                notes.append(f"suite: {', '.join(failing)} fails on {b}")
        status, missing = r.status, r.missing
        if notes and status != ABSENT:
            status = PARTIAL
            missing = "; ".join(([missing] if missing else []) + notes)
        out.append(replace(r, status=status, missing=missing, suite=tuple(per_board)))
    return out, boards


def _cell(text: str) -> str:
    return text.replace("|", "\\|")


def render(rows, probe, boards=(), suite_page=False) -> str:
    lines = [
        "# POSIX conformance inventory",
        "",
        "<!-- Generated by `dbt posix`. Do not edit: change symbols.c, libdune,",
        "tools/dbt/posix_profile.yaml, libc_pure.yaml or the probe record, then\nregenerate. -->",
        "",
        "This page measures how much of the DuneOS target interface list an app can",
        "link and call today. It measures coverage; it does not claim conformance,",
        "and while rows are absent DuneOS is not PSE52 conformant. The target is",
        "IEEE 1003.13 **PSE52** (which contains PSE51), extended with BSD sockets",
        "(`EXT-SOCKETS`), process spawning (`EXT-SPAWN`) and terminal control for the",
        "serial ports (`EXT-TERMIOS`), and extended further by need. PSE53 is not",
        "the target.",
        "",
        "An app reaches an interface through one of four channels:",
        "",
        "- **kernel**: a row of the export table (`kernel/duneos_kernel/src/symbols.c`);",
        "- **libdune**: a function `libdune/src/*.c` defines inside the app;",
        "- **libc**: a pure function the build links into the app from the",
        "  toolchain's `libc.a` (`tools/dbt/libc_pure.yaml`): the kernel does not",
        "  export it and the app carries its own copy;",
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
        "- **absent**: not resolvable. Where the source column is `-`, nothing",
        "  provides it and the loader refuses an app that imports it. Where the",
        "  source column names `kernel`, `libdune` or `libc`, the symbol is linkable but no",
        "  toolchain header declares it (or the header itself is missing): the app",
        "  declares the prototype itself and loads.",
        "",
        "A permission in the permission column is a manifest declaration, not a gap.",
        "Only callable interfaces are listed. Other interfaces (`strlcpy`, `usleep`,",
        "`gettimeofday` and the like) are not.",
        "",
        "## Summary",
        "",
        "| Profile | Provided | Partial | Absent | Total |",
        "| --- | --- | --- | --- | --- |",
    ]
    for label, c in counts(rows).items():
        lines.append(f"| {label} | {c[PROVIDED]} | {c[PARTIAL]} | {c[ABSENT]} "
                     f"| {c['total']} |")
    lines += [
        "",
        "PSE52 counts the PSE51 and PSE52 rows; each extension counts its own rows;",
        "DuneOS target counts all of them.",
        "",
    ]
    if suite_page:
        lines += _suite_section(rows, boards)
    lines += [
        "## fork and exec",
        "",
        "`fork` and the `exec` family are not in the table and will not be. DuneOS has",
        "no MMU, so a process cannot be duplicated or have its image replaced, which",
        "is also why PSE53 is out of reach. The way to start another program is",
        "`posix_spawn`: it starts a new app image, with file actions and attributes,",
        "in one call. Its status is in the table below.",
        "",
        "## Adding an interface",
        "",
        "1. Add the name to `tools/dbt/posix_profile.yaml`, under its unit, header",
        "   and the smallest level that contains it.",
        "2. Where the Xtensa toolchain exists, run `dbt posix --probe` to refresh",
        "   `tools/dbt/posix_probe.json`.",
        "3. Run `dbt posix` to regenerate this page.",
        "4. Commit all three files. `dbt posix --check` fails when the page is stale.",
        "",
        "## Interfaces",
        "",
        "| Interface | Unit | Level | Header | Status | Source | Permission "
        "| Board condition | Limitation |" + "".join(f" Suite {b} |" for b in boards),
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- |"
        + " --- |" * len(boards),
    ]
    for r in rows:
        cells = [f"`{r.name}`", r.unit, r.level, f"`{r.header}`", r.status,
                 r.source, r.perm, r.condition, r.missing]
        cells += [dict(r.suite).get(b, "untested") for b in boards]
        lines.append("| " + " | ".join(_cell(c) for c in cells) + " |")
    return "\n".join(lines) + "\n"


def generate(symbols_text, libdune_texts, catalog_text, probe_text,
             libc_text="", suite_files=None, results_text=None) -> str:
    probe = json.loads(probe_text)
    rows = classify(load_catalog(catalog_text), symbols_text, libdune_texts, probe,
                    libc_text)
    if suite_files is None:
        return render(rows, probe)
    suite = posix_suite.parse_suite(suite_files)
    digests = posix_suite.app_digests(suite_files, suite)
    rows, boards = apply_suite(rows, suite, digests,
                               posix_suite.load_results(results_text))
    return render(rows, probe, boards, suite_page=True)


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
    return esp_idf.cflags(cfg, tc) + [f"-I{SDK_INCLUDE}", f"-I{APP_STD_INCLUDE}", "-w"]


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
    record = {"compiles": False, "undefined": []}
    src.write_text(f"#include <{entry.header}>\n")
    done = subprocess.run([str(cc)] + flags + ["-c", str(src), "-o", str(obj)],
                          capture_output=True)
    if done.returncode != 0 and b"No such file" in done.stderr:
        record["header_missing"] = True
    return entry.name, record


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
    results = root / posix_suite.RESULTS
    return ((root / symcheck.SYMBOLS_C).read_text(), libdune,
            (root / CATALOG).read_text(), (root / PROBE).read_text(),
            (root / LIBC_POLICY).read_text(), posix_suite.read_tree(root),
            results.read_text() if results.is_file() else "")


def cmd_posix(args) -> None:
    if args.record:
        posix_suite.cmd_record(args)
        return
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
