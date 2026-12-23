"""NET-RAM-01: the network RAM ledger.

The figures live in `boards/<board>/ram_budget.yaml` under `network:`; this module
validates their shape, attributes a board's linker map to the components of
`net_ram_components.yaml` (`dbt ram-ledger static`), and renders the table that
`project/net-ram-ledger.md` embeds (`dbt ram-ledger table`).

A figure is `{value, source, date, commit}`; `source` is one of FIGURE_SOURCES and an
`estimate` carries a `basis` in place of the commit.
"""

import datetime
import fnmatch
import re
from pathlib import Path

from .constants import DUNEOS_ROOT

COMPONENTS_FILE = Path(__file__).with_name("net_ram_components.yaml")
FIGURE_SOURCES = ("map", "measured", "computed", "estimate")
MODES = ("sta", "ap", "apsta", "eth")
MODE_FIELDS = ("internal_bytes", "internal_largest_after")
UNITS = ("udp_socket", "tcp_socket", "tcp_connection", "ap_station", "in_flight", "shell_job")
FLOORS = ("internal_free", "internal_largest", "idle_free_min", "sta_free_min", "sta_largest_min",
          "bala_remote_free_min", "bala_remote_largest_min")
REGIONS = ("dram", "iram")
COMMIT_RE = re.compile(r"[0-9a-f]{7,40}")
PSRAM_VALUES =("yes", "no", "unknown")
SECTIONS = ("static", "modes", "per_unit", "permanent", "per_cycle", "residue", "floor", "psram", "services")
# What an app that serves over the network costs beyond its ELF (BALA-02): `static_app` is the
# growth of its exec + data + bss the service caused; `idle`, `one_client` and `driving` the kernel-side
# bytes it holds listening, with one client and while driving; `budget` the bound `driving` must keep.
SERVICES = ("bala_remote",)
SERVICE_FIELDS = ("static_app", "idle", "one_client", "driving", "budget")
# What stopping WiFi cannot return (NET-RAM-02): lwIP has no way to stop its TCP/IP thread, and NVS and
# the default event loop stay for the other services that may use them, and the supervisor's slot list
# only grows.
PERMANENT = ("lwip_tcpip_thread", "nvs_and_event_loop", "supervisor_app_slots")
# The teardown residue of a board (NET-RAM-03 AC10): the measured fresh-boot-minus-stopped figure
# and what the named `permanent` rows leave of it, recomputed by the test and never fitted.
RESIDUE = ("measured_fresh_minus_stop", "open_remainder")
PLACEHOLDER_WORDS = ("not attributed", "unattributed", "unknown", "tbd", "placeholder")

# The growth a component may show over its recorded value before `--check` fails. Beyond
# it the PR updates network.static, which puts the cost in front of the reviewer.
TOLERANCE = 256

# Archives (by stem) that carry the radio and its stack: an input from one of them that no
# component claims fails `--check`, so a new blob object cannot be linked unaccounted.
BLOB_PATTERNS = ("lib*wifi*", "libnet80211", "libpp", "libphy", "libcore", "libwpa*")

TABLE_BEGIN = "<!-- ram-ledger:table:begin -->"
TABLE_END = "<!-- ram-ledger:table:end -->"


def load_components(path: Path | None = None) -> list[dict]:
    import yaml
    raw = yaml.safe_load((path or COMPONENTS_FILE).read_text(encoding="utf-8")) or {}
    comps = raw.get("components") or []
    seen = set()
    for comp in comps:
        if not comp.get("id") or comp.get("kind") not in ("static", "placeholder"):
            raise ValueError(f"{COMPONENTS_FILE}: component {comp!r} needs an id and a kind")
        if comp["id"] in seen:
            raise ValueError(f"{COMPONENTS_FILE}: duplicate component {comp['id']}")
        seen.add(comp["id"])
    return comps


# --- figures ----------------------------------------------------------------

def _date_ok(value) -> bool:
    if isinstance(value, datetime.date):
        return True
    try:
        datetime.date.fromisoformat(str(value))
    except ValueError:
        return False
    return True


def figure_errors(fig, where: str, kind: str = "bytes") -> list[str]:
    """Why `fig` is not a well-formed figure ([] when it is). `kind` is `bytes` (a
    non-negative integer) or `choice` (the PSRAM verdict)."""
    if not isinstance(fig, dict):
        return [f"{where}: a figure is a mapping with value, source, date and commit"]
    errors = []
    if "value" not in fig or fig["value"] is None:
        errors.append(f"{where}: no value (leave an unmeasured figure out)")
    elif kind == "choice":
        if fig["value"] not in PSRAM_VALUES:
            errors.append(f"{where}: value {fig['value']!r} is not one of {', '.join(PSRAM_VALUES)}")
    elif isinstance(fig["value"], bool) or not isinstance(fig["value"], int) or fig["value"] < 0:
        errors.append(f"{where}: value {fig['value']!r} is not a non-negative integer")
    source = fig.get("source")
    if source not in FIGURE_SOURCES:
        errors.append(f"{where}: source {source!r} is not one of {', '.join(FIGURE_SOURCES)}")
    if not _date_ok(fig.get("date")):
        errors.append(f"{where}: date {fig.get('date')!r} is not a date")
    if source == "estimate":
        if not str(fig.get("basis") or "").strip():
            errors.append(f"{where}: an estimate names its basis")
    elif not str(fig.get("commit") or "").strip():
        errors.append(f"{where}: no commit")
    elif not COMMIT_RE.fullmatch(str(fig["commit"]).strip()):
        errors.append(f"{where}: commit {fig['commit']!r} is not a git commit hash")
    return errors


def _walk(network: dict):
    """(path, figure, kind) for every figure of a network section."""
    for comp, regions in (network.get("static") or {}).items():
        for region, fig in (regions or {}).items():
            yield f"static.{comp}.{region}", fig, "bytes"
    for mode, fields in (network.get("modes") or {}).items():
        for field, fig in (fields or {}).items():
            yield f"modes.{mode}.{field}", fig, "bytes"
    for unit, fig in (network.get("per_unit") or {}).items():
        yield f"per_unit.{unit}", fig, "bytes"
    for part, fig in (network.get("permanent") or {}).items():
        yield f"permanent.{part}", fig, "bytes"
    for part, fig in (network.get("per_cycle") or {}).items():
        yield f"per_cycle.{part}", fig, "bytes"
    for part, fig in (network.get("residue") or {}).items():
        yield f"residue.{part}", fig, "bytes"
    for floor, fig in (network.get("floor") or {}).items():
        yield f"floor.{floor}", fig, "bytes"
    for comp, fig in (network.get("psram") or {}).items():
        yield f"psram.{comp}", fig, "choice"
    for svc, fields in (network.get("services") or {}).items():
        for field, fig in (fields or {}).items():
            yield f"services.{svc}.{field}", fig, "bytes"


def validate_network(network, where: str = "network") -> list[str]:
    """Every shape error of a `network:` section, each prefixed with `where`."""
    if not isinstance(network, dict):
        return [f"{where}: must be a mapping"]
    errors = [f"{where}: unknown section '{k}' (allowed: {', '.join(SECTIONS)})"
              for k in network if k not in SECTIONS]
    for section, allowed, label in (("modes", MODES, "mode"), ("per_unit", UNITS, "unit"),
                                    ("permanent", PERMANENT, "permanent part"),
                                    ("per_cycle", None, "per-cycle loss"),
                                    ("residue", RESIDUE, "residue part"),
                                    ("floor", FLOORS, "floor")):
        for key in network.get(section) or {}:
            if allowed is None:
                continue
            if key not in allowed:
                errors.append(f"{where}.{section}: unknown {label} '{key}' (allowed: {', '.join(allowed)})")
    for mode, fields in (network.get("modes") or {}).items():
        if not fields:
            errors.append(f"{where}.modes.{mode}: records no field")
        for field in fields or {}:
            if field not in MODE_FIELDS:
                errors.append(f"{where}.modes.{mode}: unknown field '{field}' "
                              f"(allowed: {', '.join(MODE_FIELDS)})")
    for svc, fields in (network.get("services") or {}).items():
        if svc not in SERVICES:
            errors.append(f"{where}.services: unknown service '{svc}' (allowed: {', '.join(SERVICES)})")
        if not fields:
            errors.append(f"{where}.services.{svc}: records no field")
        for field in fields or {}:
            if field not in SERVICE_FIELDS:
                errors.append(f"{where}.services.{svc}: unknown field '{field}' "
                              f"(allowed: {', '.join(SERVICE_FIELDS)})")
    for comp, regions in (network.get("static") or {}).items():
        if not regions:
            errors.append(f"{where}.static.{comp}: records no region")
        for region in regions or {}:
            if region not in REGIONS:
                errors.append(f"{where}.static.{comp}: unknown region '{region}'")
    for path, fig, kind in _walk(network):
        errors += figure_errors(fig, f"{where}.{path}", kind)
    errors += per_cycle_errors(network, where)
    return errors


def permanent_total(network: dict) -> int | None:
    """The sum of the `permanent` figures, or None when the board records none."""
    figs = (network or {}).get("permanent") or {}
    return sum(f["value"] for f in figs.values()) if figs else None


def missing_components(network: dict, components: list[dict]) -> list[str]:
    """The components of the components file that a board's `network.static` lacks."""
    have = network.get("static") or {}
    return [c["id"] for c in components if c["id"] not in have]


# --- the linker map ---------------------------------------------------------

_OUT_SECTION = re.compile(r"^(\.\S+)")
_NAME_ONLY = re.compile(r"^ (\S+)\s*$")
_INLINE = re.compile(r"^ (\S+)\s+0x[0-9a-fA-F]+\s+(0x[0-9a-fA-F]+)\s+(\S.*?)\s*$")
_CONT = re.compile(r"^\s+0x[0-9a-fA-F]+\s+(0x[0-9a-fA-F]+)\s+(\S.*?)\s*$")
_ARCHIVE_MEMBER = re.compile(r"^(.*\.a)\((.+)\)$")
_DRAM_INPUT = (".data", ".bss", ".dram", ".noinit", "COMMON")


def _region(output: str | None, name: str) -> str | None:
    if name.startswith(".iram"):
        return "iram"
    if name.startswith(_DRAM_INPUT) and (output or "").startswith(".dram"):
        return "dram"
    if output and output.startswith(".iram0") and not output.endswith("_end"):
        return "iram"
    if output and output.startswith(".dram0") and not output.endswith(("dummy", "heap_start")):
        return "dram"
    return None


def parse_map(text: str) -> list[tuple[str, str, str, int]]:
    """(archive path, member, region, size) for each input section of a GNU ld map
    that lands in internal DRAM or IRAM. A member listed several times (one entry
    per input section) yields one row each."""
    rows = []
    in_map = False
    output = None
    pending = None
    for line in text.splitlines():
        if not in_map:
            in_map = line.startswith("Linker script and memory map")
            continue
        if line and not line[0].isspace():
            top = _OUT_SECTION.match(line)
            output = top.group(1) if top else output
            pending = None
            continue
        name = origin = size = None
        inline = _INLINE.match(line)
        if inline:
            name, size, origin = inline.group(1), int(inline.group(2), 16), inline.group(3)
        else:
            cont = _CONT.match(line)
            if cont and pending:
                name, size, origin = pending, int(cont.group(1), 16), cont.group(2)
            else:
                only = _NAME_ONLY.match(line)
                pending = only.group(1) if only else None
                continue
        pending = None
        found = _ARCHIVE_MEMBER.match(origin)
        region = _region(output, name)
        if found is None or region is None or size == 0:
            continue
        rows.append((found.group(1), found.group(2), region, size))
    return rows


def _glob_any(value: str, patterns) -> bool:
    return any(fnmatch.fnmatchcase(value, p) for p in patterns)


def _listed(value) -> list[str]:
    return [value] if isinstance(value, str) else list(value or [])


def component_of(archive: str, member: str, components: list[dict]) -> str | None:
    arch, mem = Path(archive).name, Path(member).name
    for comp in components:
        for rule in comp.get("match") or []:
            if not _glob_any(arch, _listed(rule.get("archive"))):
                continue
            members = _listed(rule.get("member"))
            if not members or _glob_any(mem, members):
                return comp["id"]
    return None


def is_blob_archive(archive: str) -> bool:
    return _glob_any(Path(archive).name.removesuffix(".a"), BLOB_PATTERNS)


def attribute(rows, components: list[dict]):
    """({component: {dram, iram}}, [rows of a blob-pattern archive no component claims])."""
    totals = {c["id"]: dict.fromkeys(REGIONS, 0) for c in components if c["kind"] == "static"}
    unattributed = []
    for archive, member, region, size in rows:
        comp = component_of(archive, member, components)
        if comp is not None:
            totals[comp][region] += size
        elif is_blob_archive(archive):
            unattributed.append((archive, member, region, size))
    return totals, unattributed


def static_problems(totals: dict, unattributed: list, network: dict | None) -> list[str]:
    """Why `--check` fails: no record, a component over its recorded figure, an
    unattributed blob input. A recorded `estimate` is not compared with a map."""
    problems = []
    recorded = (network or {}).get("static")
    if not recorded:
        problems.append("the board has no network.static record in ram_budget.yaml")
    else:
        for comp, regions in sorted(totals.items()):
            for region in REGIONS:
                fig = ((recorded.get(comp) or {}).get(region))
                if fig is None:
                    if regions[region] > TOLERANCE:
                        problems.append(f"{comp}.{region}: {regions[region]} B in the map, "
                                        f"no recorded figure")
                    continue
                if fig.get("source") == "estimate":
                    continue
                if regions[region] > fig["value"] + TOLERANCE:
                    problems.append(f"{comp}.{region}: {regions[region]} B in the map exceeds the "
                                    f"recorded {fig['value']} B by more than {TOLERANCE} B")
    for archive, member, region, size in unattributed:
        problems.append(f"unattributed blob input {Path(archive).name}({member}) "
                        f"{region} {size} B: add it to net_ram_components.yaml")
    return problems


def run_static(board: str, *, check: bool, root: Path | None = None, out=print) -> int:
    from .builddir import kernel_build_dir
    from .rambudget import load_capacity

    root = DUNEOS_ROOT if root is None else Path(root)
    maps = sorted(kernel_build_dir(board).glob("*.map"))
    if not maps:
        out(f"ERROR: no linker map under {kernel_build_dir(board)}; "
            f"build first: dbt flash kernel --build-only")
        return 2
    components = load_components()
    totals, unattributed = attribute(parse_map(maps[0].read_text(errors="replace")), components)
    cap = load_capacity(root / "boards" / board / "ram_budget.yaml")
    network = (cap or {}).get("network") or {}

    out(f"# dbt ram-ledger static --board {board} ({maps[0].name})")
    out(f"{'component':<22} {'DRAM B':>8} {'IRAM B':>8}")
    for comp in components:
        if comp["kind"] == "static":
            got = totals[comp["id"]]
            out(f"{comp['id']:<22} {got['dram']:>8} {got['iram']:>8}")
    for archive, member, region, size in unattributed:
        out(f"unattributed: {Path(archive).name}({member}) {region} {size} B")
    if not check:
        return 0
    problems = static_problems(totals, unattributed, network)
    for problem in problems:
        out(f"  ✗ {problem}")
    if not problems:
        out("  ✓ every component is within its recorded figure")
    return 1 if problems else 0


# --- the table --------------------------------------------------------------

def _meta(fig: dict) -> str:
    stamp = str(fig.get("commit") or fig.get("basis") or "")
    return f"{fig['source']} | {fig['date']} | {stamp}"


def _cell(fig) -> str:
    return "-" if fig is None else str(fig["value"])


def render_table(budgets: dict[str, dict], components: list[dict]) -> str:
    """The ledger as markdown, from the parsed ram_budget.yaml files ({board: raw}).
    Deterministic: boards sorted, components in the components file's order."""
    boards = sorted(b for b, raw in budgets.items() if (raw or {}).get("network"))
    lines = [TABLE_BEGIN, ""]

    def section(title: str, header: str, rows: list[str]) -> None:
        columns = header.strip("| ").split(" | ")
        lines.extend([f"#### {title}", "", header, "| " + " | ".join("---" for _ in columns) + " |"])
        lines.extend(rows or ["| (none recorded) |"])
        lines.append("")

    rows = []
    for board in boards:
        static = budgets[board]["network"].get("static") or {}
        for comp in components:
            entry = static.get(comp["id"])
            if entry is None:
                continue
            dram, iram = entry.get("dram"), entry.get("iram")
            first = dram or iram
            rows.append(f"| {board} | {comp['id']} | {_cell(dram)} | {_cell(iram)} | {_meta(first)} |")
    section("Static internal RAM, bytes (DRAM .data + .bss, IRAM)",
            "| Board | Component | DRAM | IRAM | Source | Date | Commit or basis |", rows)

    rows = []
    for board in boards:
        network = budgets[board]["network"]
        kept = permanent_total(network)
        for mode, fields in (network.get("modes") or {}).items():
            held, largest = fields.get("internal_bytes"), fields.get("internal_largest_after")
            first = held or largest
            returned = "-" if held is None or kept is None else str(max(held["value"] - kept, 0))
            rows.append(f"| {board} | {mode} | {_cell(held)} | {_cell(largest)} | {returned} | "
                        f"{'-' if kept is None else kept} | {_meta(first)} |")
    section("Modes: internal bytes held, largest block left, returned on teardown and permanent",
            "| Board | Mode | Held | Largest left | Returned on teardown | Permanent | Source | Date "
            "| Commit or basis |", rows)

    rows = []
    for board in boards:
        for part, fig in (budgets[board]["network"].get("permanent") or {}).items():
            rows.append(f"| {board} | {part} | {_cell(fig)} | {_meta(fig)} |")
    section("Permanent: what stopping WiFi does not return, bytes",
            "| Board | Part | Bytes | Source | Date | Commit or basis |", rows)

    rows = []
    for board in boards:
        for unit, fig in (budgets[board]["network"].get("per_unit") or {}).items():
            rows.append(f"| {board} | {unit} | {_cell(fig)} | {_meta(fig)} |")
    section("Per unit, bytes", "| Board | Unit | Bytes | Source | Date | Commit or basis |", rows)

    rows = []
    for board in boards:
        for floor, fig in (budgets[board]["network"].get("floor") or {}).items():
            rows.append(f"| {board} | {floor} | {_cell(fig)} | {_meta(fig)} |")
    section("Floor that must remain with the declared network up",
            "| Board | Floor | Bytes | Source | Date | Commit or basis |", rows)

    rows = []
    for board in boards:
        for comp, fig in (budgets[board]["network"].get("psram") or {}).items():
            rows.append(f"| {board} | {comp} | {fig['value']} | {_meta(fig)} |")
    section("Dynamic part in PSRAM", "| Board | Component | In PSRAM | Source | Date | Commit or basis |", rows)

    rows = []
    for board in boards:
        for svc, fields in (budgets[board]["network"].get("services") or {}).items():
            for field, fig in fields.items():
                rows.append(f"| {board} | {svc} | {field} | {_cell(fig)} | {_meta(fig)} |")
    section("Services: what an app that serves over the network costs, bytes",
            "| Board | Service | Figure | Bytes | Source | Date | Commit or basis |", rows)

    lines.extend(render_idle(budgets))
    lines.append(TABLE_END)
    return "\n".join(lines) + "\n"


def embedded_table(doc: str) -> str | None:
    """The generated table inside a document, markers included, or None."""
    begin, end = doc.find(TABLE_BEGIN), doc.find(TABLE_END)
    if begin < 0 or end < begin:
        return None
    return doc[begin:end + len(TABLE_END)] + "\n"


def run_table(root: Path | None = None, out=lambda text: print(text, end="")) -> int:
    import yaml
    root = DUNEOS_ROOT if root is None else Path(root)
    budgets = {}
    for path in sorted((root / "boards").glob("*/ram_budget.yaml")):
        budgets[path.parent.name] = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    errors = [e for board, raw in sorted(budgets.items()) if (raw or {}).get("network")
              for e in validate_network(raw["network"], f"{board}: network") + board_errors(raw, board)]
    if errors:
        out("".join(f"ERROR: {e}\n" for e in errors))
        return 2
    out(render_table(budgets, load_components()))
    return 0


# --- pre-flight constant against the ledger ---------------------------------

def ap_increment_violations(budgets: dict[str, dict], constant: int) -> list[str]:
    """Boards without PSRAM whose measured AP increment (modes.ap - modes.sta) exceeds
    the soft-AP pre-flight constant of drv_wifi.c. Only measured figures count: an
    estimate cannot overrule the kernel."""
    problems = []
    for board, raw in sorted(budgets.items()):
        if ((raw or {}).get("psram") or {}).get("value") != 0:
            continue
        modes = ((raw.get("network") or {}).get("modes") or {})
        ap = (modes.get("ap") or {}).get("internal_bytes")
        sta = (modes.get("sta") or {}).get("internal_bytes")
        if not ap or not sta or "measured" not in (ap["source"], sta["source"]) \
                or "estimate" in (ap["source"], sta["source"]):
            continue
        increment = ap["value"] - sta["value"]
        if constant < increment:
            problems.append(f"{board}: the AP costs {increment} B over the station, above the "
                            f"pre-flight WIFI_AP_MIN_FREE_INTERNAL {constant} B")
    return problems


# --- the idle itemisation and the reclaim decisions (NET-RAM-03) ------------

IDLE_STATUSES = ("pending_board_run", "measured")
IDLE_SOURCES = ("map", "measured", "computed")
PENDING = "pending"
# Every consumer of the internal RAM a board holds at idle that stock ESP-IDF does not (AC1). A
# consumer that does not apply carries 0 and the basis saying why.
IDLE_CONSUMERS = (
    "kernel_static", "app_arena", "exec_pool", "display_buffers", "klog_ring", "tmp_files",
    "task_stacks", "freertos_idf_statics", "iram_displaced_dram", "bt_controller",
    "netmem_ledger", "heap_overhead",
)
UNATTRIBUTED_MAX = 4096
LEVERS = (
    "bt_controller_mem", "app_arena", "captured_pool", "exec_pool", "task_stacks", "iram_to_flash",
    "rtc_memory", "lazy_daemons", "wifi_preflight_watermark", "kconfig_choices",
    "netmem_ledger_shipped", "daemon_tmp_files", "exec_pool_iram_only", "exec_staging",
    "bala_heap_size", "remote_network_mode", "dcache",
)
DECISIONS = ("adopted", "rejected")
LEVER_PENDING = "pending_board_run"
RAM02_WORDS = ("no IRAM ISR", "flash cache")


def _row_errors(row, where: str, allow_pending: bool) -> list[str]:
    if not isinstance(row, dict):
        return [f"{where}: a row is a mapping with value, source, date and commit or basis"]
    source = row.get("source")
    if source == PENDING:
        if not allow_pending:
            return [f"{where}: a measured itemisation has no pending row"]
        if row.get("value") is not None or not str(row.get("hook") or "").strip():
            return [f"{where}: a pending row has no value and names its hook"]
        return [] if _date_ok(row.get("date")) else [f"{where}: date {row.get('date')!r} is not a date"]
    errors = []
    if source not in IDLE_SOURCES:
        errors.append(f"{where}: source {source!r} is not one of {', '.join(IDLE_SOURCES)} (no estimate)")
    value = row.get("value")
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        errors.append(f"{where}: value {value!r} is not a non-negative integer")
    if not _date_ok(row.get("date")):
        errors.append(f"{where}: date {row.get('date')!r} is not a date")
    if value == 0 and not str(row.get("basis") or "").strip():
        errors.append(f"{where}: a 0 names its basis (why it does not apply)")
    if value != 0 and not (str(row.get("commit") or "").strip() or str(row.get("basis") or "").strip()):
        errors.append(f"{where}: no commit or basis")
    commit = str(row.get("commit") or "").strip()
    if commit and not COMMIT_RE.fullmatch(commit):
        errors.append(f"{where}: commit {commit!r} is not a git commit hash")
    return errors


def idle_errors(idle, where: str = "idle_itemized") -> list[str]:
    """Why `idle_itemized` is malformed ([] when it is well formed). While the board run that
    fills it is pending (`status: pending_board_run`) a row may be `source: pending` with a hook;
    once `status: measured` every row is a measurement and the arithmetic must close."""
    if not isinstance(idle, dict):
        return [f"{where}: must be a mapping"]
    status = idle.get("status")
    if status not in IDLE_STATUSES:
        return [f"{where}: status {status!r} is not one of {', '.join(IDLE_STATUSES)}"]
    pending = status == "pending_board_run"
    errors = []
    caps = str(idle.get("heap_caps") or "")
    if "MALLOC_CAP_INTERNAL" not in caps or "MALLOC_CAP_8BIT" not in caps:
        errors.append(f"{where}.heap_caps: names the heap caps both figures are read with "
                      f"(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)")
    for key in ("stock_boot_free", "duneos_idle_free"):
        errors += _row_errors(idle.get(key), f"{where}.{key}", pending)
    consumers = idle.get("consumers") or {}
    for key in IDLE_CONSUMERS:
        if key not in consumers:
            errors.append(f"{where}.consumers: no row for {key}")
            continue
        errors += _row_errors(consumers[key], f"{where}.consumers.{key}", pending)
    errors += [f"{where}.consumers: unknown consumer '{k}'" for k in consumers if k not in IDLE_CONSUMERS]
    errors += _row_errors(idle.get("unattributed"), f"{where}.unattributed", pending)
    if errors or pending:
        return errors
    gap = idle["stock_boot_free"]["value"] - idle["duneos_idle_free"]["value"]
    parts = sum(c["value"] for c in consumers.values()) + idle["unattributed"]["value"]
    if parts != gap:
        errors.append(f"{where}: consumers + unattributed = {parts} B, but stock_boot_free - "
                      f"duneos_idle_free = {gap} B")
    if idle["unattributed"]["value"] > UNATTRIBUTED_MAX:
        errors.append(f"{where}.unattributed: {idle['unattributed']['value']} B is above "
                      f"{UNATTRIBUTED_MAX} B")
    return errors


def reclaim_errors(reclaim, idle, where: str = "reclaim") -> list[str]:
    """Why `reclaim` is malformed: one key per lever, each with bytes, cost, decision and reason.
    A lever that waits for the itemisation's board run is `pending_board_run`, allowed only while
    `idle_itemized` is itself pending."""
    if not isinstance(reclaim, dict):
        return [f"{where}: must be a mapping"]
    idle_pending = isinstance(idle, dict) and idle.get("status") == "pending_board_run"
    errors = [f"{where}: no lever {k}" for k in LEVERS if k not in reclaim]
    errors += [f"{where}: unknown lever '{k}'" for k in reclaim if k not in LEVERS]
    for key in LEVERS:
        lever = reclaim.get(key)
        if lever is None:
            continue
        at = f"{where}.{key}"
        if not isinstance(lever, dict):
            errors.append(f"{at}: a lever is a mapping")
            continue
        decision = lever.get("decision")
        waiting = decision == LEVER_PENDING
        if decision not in DECISIONS and not (waiting and idle_pending):
            errors.append(f"{at}: decision {decision!r} is not one of {', '.join(DECISIONS)}"
                          + (f" ({LEVER_PENDING} only while idle_itemized is pending)" if waiting else ""))
        for field in ("cost", "reason"):
            if not str(lever.get(field) or "").strip():
                errors.append(f"{at}: no {field}")
        bytes_ = lever.get("bytes")
        if waiting:
            if bytes_ is not None or not str(lever.get("hook") or "").strip():
                errors.append(f"{at}: a pending lever has no bytes and names its hook")
        elif isinstance(bytes_, bool) or not isinstance(bytes_, int) or bytes_ < 0:
            errors.append(f"{at}: bytes {bytes_!r} is not a non-negative integer")
        elif lever.get("bytes_source") not in IDLE_SOURCES:
            errors.append(f"{at}: bytes_source {lever.get('bytes_source')!r} is not one of "
                          f"{', '.join(IDLE_SOURCES)} (never an estimate)")
        if key == "iram_to_flash" and not all(w in str(lever.get("cost") or "") for w in RAM02_WORDS):
            errors.append(f"{at}: the cost names the RAM-02 constraint "
                          f"({' and '.join(RAM02_WORDS)})")
    return errors


def per_cycle_errors(network, where: str = "network") -> list[str]:
    """A per-cycle row names the call or component that loses the bytes, never a placeholder."""
    errors = []
    for key, fig in ((network or {}).get("per_cycle") or {}).items():
        if not isinstance(fig, dict):
            continue
        component = str(fig.get("component") or "").strip()
        if not component:
            errors.append(f"{where}.per_cycle.{key}: names its component")
        elif any(w in component.lower() for w in PLACEHOLDER_WORDS):
            errors.append(f"{where}.per_cycle.{key}: component is a placeholder, name the call")
    return errors


def _idle_value(row) -> str:
    return "pending" if row.get("source") == PENDING else str(row["value"])


def _idle_meta(row) -> str:
    stamp = row.get("commit") or row.get("basis") or row.get("hook") or ""
    return f"{row['source']} | {row['date']} | {stamp}"


def render_idle(budgets: dict[str, dict]) -> list[str]:
    """The itemisation and the lever decisions of the boards that record them, as markdown lines."""
    lines: list[str] = []
    for board in sorted(budgets):
        raw = budgets[board] or {}
        idle, reclaim = raw.get("idle_itemized"), raw.get("reclaim")
        if idle:
            lines += [f"#### Idle itemisation, {board} (status: {idle['status']})", "",
                      "| Row | Bytes | Source | Date | Commit, basis or hook |", "| --- | --- | --- | --- | --- |"]
            rows = [("stock_boot_free", idle["stock_boot_free"]), ("duneos_idle_free", idle["duneos_idle_free"])]
            rows += list((idle.get("consumers") or {}).items())
            rows.append(("unattributed", idle["unattributed"]))
            for name, row in rows:
                lines.append(f"| {name} | {_idle_value(row)} | {_idle_meta(row)} |")
            lines.append("")
        if reclaim:
            lines += [f"#### Reclaim levers, {board}", "",
                      "| Lever | Bytes | Decision | Cost | Reason |", "| --- | --- | --- | --- | --- |"]
            for name in LEVERS:
                lever = reclaim.get(name)
                if lever is None:
                    continue
                size = "pending" if lever.get("bytes") is None else f"{lever['bytes']} ({lever['bytes_source']})"
                lines.append(f"| {name} | {size} | {lever['decision']} | {lever['cost']} | {lever['reason']} |")
            lines.append("")
    return lines


def board_errors(raw: dict, board: str) -> list[str]:
    """The idle itemisation and reclaim sections of one ram_budget.yaml, each prefixed with the board."""
    errors = []
    if "idle_itemized" in raw:
        errors += idle_errors(raw["idle_itemized"], f"{board}: idle_itemized")
    if "reclaim" in raw:
        errors += reclaim_errors(raw["reclaim"], raw.get("idle_itemized"), f"{board}: reclaim")
    return errors
