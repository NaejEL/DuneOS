"""The POSIX conformance suite: its cases, its recorded runs, its place in the inventory.

The suite lives in `apps/user/posix_suite/`: one app per area, each a table of
cases that print `POSIXTS <app> <case> <result> <interfaces> [detail]` and one
`POSIXTS-END <app> <run> <not passed>` line. `dbt posix --record` reads the
transcript of a board run into `tools/dbt/posix_results.json`, keyed by board
and by a digest of each app's sources, so a result for sources that changed
since is stale and never counts as a pass. `posix_inventory` shows the
outcomes next to each interface and lets a failure turn `provided` into
`partial`; a result never raises a status.
"""

import hashlib
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path

SUITE_DIR = "apps/user/posix_suite"
HARNESS_DIR = SUITE_DIR + "/harness"
RESULTS = "tools/dbt/posix_results.json"
BOARD_SCRIPT = "tests/board/posix-suite.yaml"

PASS, FAIL, UNRESOLVED, UNSUPPORTED = "PASS", "FAIL", "UNRESOLVED", "UNSUPPORTED"
RESULT_NAMES = (PASS, FAIL, UNRESOLVED, UNSUPPORTED)

# Interfaces the suite does not exercise, each with the reason a reviewer can
# check. The list is meant to stay empty: an entry says "cannot be called from
# an app that must survive the call", not "not written yet".
EXCLUDED: dict = {}

_CASE = re.compile(
    r'^PSX_CASE(_BOARD)?\(\s*(\w+)\s*,\s*"([^"]*)"\s*(?:,\s*"([^"]*)"\s*)?\)',
    re.MULTILINE)
_MAIN = re.compile(r'^PSX_MAIN(?:_CHILD)?\(\s*"([^"]+)"', re.MULTILINE)
_TABLE_ENTRY = re.compile(r"&psx_d_(\w+)")

CASE_LINE = re.compile(
    r"^POSIXTS (\S+) (\S+) (PASS|FAIL|UNRESOLVED|UNSUPPORTED) "
    r"([A-Za-z_][A-Za-z0-9_]*(?:,[A-Za-z_][A-Za-z0-9_]*)*)( .{0,60})?$")
END_LINE = re.compile(r"^POSIXTS-END (\S+) (\d+) (\d+)$")


class SuiteError(ValueError):
    pass


@dataclass(frozen=True)
class Case:
    app: str
    area: str
    id: str
    ifaces: tuple
    board_only: str


@dataclass(frozen=True)
class Suite:
    cases: tuple
    apps: dict

    def declared(self, app):
        return {c.id: c for c in self.cases if c.app == app}


def suite_files(files: dict) -> dict:
    prefix = SUITE_DIR + "/"
    return {p: t for p, t in files.items() if p.startswith(prefix)}


def parse_suite(files: dict) -> Suite:
    """files: repository path -> text, for at least everything under the suite directory."""
    cases, apps = [], {}
    for path, text in sorted(suite_files(files).items()):
        parts = path[len(SUITE_DIR) + 1:].split("/")
        if len(parts) != 2 or parts[0] == "harness" or not path.endswith(".c"):
            continue
        area = parts[0]
        main = _MAIN.search(text)
        if not main:
            raise SuiteError(f"{path}: no PSX_MAIN")
        app = main.group(1)
        if app in apps:
            raise SuiteError(f"{path}: app {app} is declared twice")
        apps[app] = area
        for m in _CASE.finditer(text):
            board, name, ifaces, reason = m.groups()
            if board and not (reason or "").strip():
                raise SuiteError(f"{path}: board-only case {name} has no reason")
            cases.append(Case(app, area, name, tuple(ifaces.split(",")),
                              (reason or "") if board else ""))
    return Suite(tuple(cases), apps)


def table_entries(files: dict) -> dict:
    """area -> case ids listed in the area's `s_cases` table."""
    out = {}
    for path, text in suite_files(files).items():
        parts = path[len(SUITE_DIR) + 1:].split("/")
        if len(parts) == 2 and parts[0] != "harness" and path.endswith(".c"):
            out[parts[0]] = _TABLE_ENTRY.findall(text)
    return out


def app_digests(files: dict, suite: Suite) -> dict:
    """app -> digest of the sources a build of that app is made from."""
    sources = suite_files(files)
    out = {}
    for app, area in suite.apps.items():
        h = hashlib.sha256()
        for path in sorted(sources):
            if path.startswith(f"{SUITE_DIR}/{area}/") or path.startswith(HARNESS_DIR + "/"):
                h.update(path.encode() + b"\0" + sources[path].encode() + b"\0")
        out[app] = h.hexdigest()[:16]
    return out


def load_results(text) -> dict:
    if not text or not text.strip():
        return {"version": 1, "boards": {}}
    data = json.loads(text)
    if data.get("version") != 1 or not isinstance(data.get("boards"), dict):
        raise SuiteError("posix_results.json: unknown layout")
    return data


def results_text(data: dict) -> str:
    return json.dumps(data, indent=1, sort_keys=True) + "\n"


def parse_transcript(text: str, suite: Suite) -> tuple:
    """(app -> case id -> result, apps that printed their END line)."""
    seen, ended = {}, set()
    for raw in text.splitlines():
        line = raw.strip().replace("\r", "")
        if line.startswith("POSIXTS-END"):
            m = END_LINE.match(line)
            if not m:
                continue
            if m.group(1) not in suite.apps:
                raise SuiteError(f"transcript: app {m.group(1)} is not in the suite")
            ended.add(m.group(1))
            continue
        if not line.startswith("POSIXTS "):
            continue
        m = CASE_LINE.match(line)
        if not m:
            continue
        app, case, result = m.group(1), m.group(2), m.group(3)
        if app not in suite.apps or case not in suite.declared(app):
            raise SuiteError(f"transcript: case {app}/{case} is declared by no suite source")
        seen.setdefault(app, {})[case] = result
    return seen, ended


def record_board(data: dict, board: str, transcript: str, suite: Suite,
                 digests: dict, kernel: str = "") -> dict:
    seen, ended = parse_transcript(transcript, suite)
    apps = {}
    for app in sorted(suite.apps):
        got = seen.get(app, {}) if app in ended else {}
        apps[app] = {
            "digest": digests[app],
            "cases": {c: got.get(c, UNRESOLVED) for c in sorted(suite.declared(app))},
        }
    entry = {"apps": apps}
    if kernel:
        entry["kernel"] = kernel
    boards = dict(data["boards"])
    boards[board] = entry
    return {"version": 1, "boards": boards}


def outcome(name: str, suite: Suite, digests: dict, board_data: dict) -> tuple:
    """(outcome word, failing case ids) of one interface on one recorded board."""
    naming = [c for c in suite.cases if name in c.ifaces]
    if not naming:
        return "untested", ()
    fresh, stale = [], 0
    for c in naming:
        rec = board_data.get("apps", {}).get(c.app)
        if not rec or rec.get("digest") != digests.get(c.app):
            stale += 1
        else:
            fresh.append((c.id, rec["cases"].get(c.id, UNRESOLVED)))
    failing = tuple(sorted(i for i, r in fresh if r == FAIL))
    if failing:
        return "fail", failing
    if stale:
        return "untested (stale)", ()
    results = {r for _, r in fresh}
    if UNRESOLVED in results:
        return "unresolved", ()
    if UNSUPPORTED in results:
        return "unsupported", ()
    return "pass", ()


def coverage_problems(suite: Suite, rows, levels=("PSE51", "PSE52", "EXT-SOCKETS", "EXT-SPAWN")) -> list:
    """What the suite does not cover, or names that it must not."""
    problems = []
    seen = set()
    for c in suite.cases:
        key = (c.app, c.id)
        if key in seen:
            problems.append(f"case {c.app}/{c.id} is declared twice")
        seen.add(key)
    ids = [c.id for c in suite.cases]
    for dup in sorted({i for i in ids if ids.count(i) > 1}):
        problems.append(f"case id {dup} is not unique across the suite")
    by_name = {r.name: r for r in rows}
    named = set()
    for c in suite.cases:
        for n in c.ifaces:
            row = by_name.get(n)
            if row is None or row.level not in levels:
                problems.append(f"{c.id} names {n}, which is not a row at {', '.join(levels)}")
            elif row.status == "absent":
                problems.append(f"{c.id} names {n}, which the table marks absent")
            named.add(n)
    headers = {}
    for r in rows:
        if r.level not in levels or r.status == "absent":
            continue
        if r.source in ("kernel", "libdune"):
            if r.name not in named and r.name not in EXCLUDED:
                problems.append(f"{r.name} ({r.source}) is named by no case")
        else:
            headers.setdefault(r.header, []).append(r.name)
    for header, names in sorted(headers.items()):
        if not any(n in named for n in names):
            problems.append(f"header <{header}> is covered by no case")
    for name, reason in EXCLUDED.items():
        if not reason.strip():
            problems.append(f"exclusion {name} has no reason")
    return problems


def read_tree(root: Path) -> dict:
    base = root / SUITE_DIR
    return {str(p.relative_to(root)): p.read_text()
            for p in sorted(base.rglob("*")) if p.is_file() and "build" not in p.parts}


def cmd_record(args) -> None:
    from .constants import DUNEOS_ROOT
    root = DUNEOS_ROOT
    if not args.board:
        print("dbt posix --record: --board is required", file=sys.stderr)
        sys.exit(2)
    if not (root / "boards" / args.board / "board.yaml").is_file():
        print(f"dbt posix --record: there is no boards/{args.board}/board.yaml", file=sys.stderr)
        sys.exit(2)
    try:
        transcript = Path(args.record).read_text(errors="replace")
    except OSError as exc:
        print(f"dbt posix --record: cannot read {args.record}: {exc}", file=sys.stderr)
        sys.exit(2)
    files = read_tree(root)
    results_path = Path(args.results) if args.results else root / RESULTS
    try:
        suite = parse_suite(files)
        existing = load_results(results_path.read_text() if results_path.is_file() else "")
        data = record_board(existing, args.board, transcript, suite,
                            app_digests(files, suite), args.kernel or "")
    except (SuiteError, json.JSONDecodeError) as exc:
        print(f"dbt posix --record: {exc}", file=sys.stderr)
        sys.exit(2)
    results_path.write_text(results_text(data))
    apps = data["boards"][args.board]["apps"]
    counts = {n: sum(1 for a in apps.values() for r in a["cases"].values() if r == n)
              for n in RESULT_NAMES}
    print(f"  recorded {args.board}: " + ", ".join(f"{n.lower()} {counts[n]}" for n in RESULT_NAMES))
