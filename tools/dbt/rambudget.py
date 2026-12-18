"""MEM-01 D7: does a profile's boot set fit the board's RAM?

`dbt system size` was flash-only; ICONS-02 grew the CardPuter launcher by 4 KiB of
code and the board stopped starting it, with every flash gate green. This reads
the sizes of each built app ELF (section headers and the embedded manifest, no
toolchain) and checks them against `boards/<board>/ram_budget.yaml`, the
measured capacity of the board.

It is a tripwire, not a proof: fragmentation is modelled as "no block larger
than the largest free block minus a margin". `null` in the capacity file means
unmeasured, and prints `not measured` — never a silent pass.
"""

import json
import re
import struct
from dataclasses import dataclass, field
from pathlib import Path

from .constants import DUNEOS_ROOT, XTENSA_CPUS

SHT_SYMTAB = 2
SHT_NOBITS = 8
SHF_ALLOC = 2
SHDR_SIZE = 40

# kernel/duneos_loader/src/loader.c RELA_CHUNK_BYTES: the one relocation buffer.
RELA_CHUNK_BYTES = 1020
# kernel/duneos_loader/src/loader.c MANIFEST_TREE_BYTES: the cJSON tree allowance.
MANIFEST_TREE_BYTES = 2048
# duneos_app_t + section table + app_slot_t (TCB, mailbox), kernel heap: < 2048.
SLOT_OVERHEAD = 2048
# kernel/duneos_kernel/include/duneos/supervisor.h DUNEOS_APP_DEFAULT_STACK.
DEFAULT_STACK = 8192

# kernel/duneos_kernel/src/drivers/net/drv_wifi.c WIFI_INIT_MIN_FREE_INTERNAL and
# WIFI_INIT_MIN_LARGEST_BLOCK: below either, duneos_wifi_init() refuses with -ENOMEM.
WIFI_MIN_FREE_INTERNAL = 55 * 1024
WIFI_MIN_LARGEST_BLOCK = 16 * 1024

APP_HEAP_H = "kernel/duneos_kernel/include/duneos/app_heap.h"
_POOL_EXTERNAL_MIN = re.compile(r"#define\s+DUNEOS_POOL_EXTERNAL_MIN\s+(\d+)u?")


def pool_external_min(root: Path | None = None) -> int:
    """The size above which a heap pool of a PSRAM board is placed in PSRAM
    (HEAP-PSRAM-01), read from the kernel header so the model cannot drift from it.
    The header is the one of this checkout, whatever tree the profile is read from."""
    text = (Path(root if root is not None else Path(__file__).resolve().parents[2])
            / APP_HEAP_H).read_text(encoding="utf-8")
    match = _POOL_EXTERNAL_MIN.search(text)
    if match is None:
        raise ValueError(f"{APP_HEAP_H}: no DUNEOS_POOL_EXTERNAL_MIN")
    return int(match.group(1))


def internal_heap(app: "AppRam", psram: bool, external_min: int) -> int:
    """The part of an app's heap pool that is charged to internal RAM: none when
    the pool is routed to PSRAM."""
    return 0 if psram and app.heap > external_min else app.heap


DEFAULT_MARGINS = {"internal": 8192, "arena": 8192, "exec": 4096}
FIGURES = ("exec_pool", "arena", "captured_pool", "psram",
           "internal_free_at_kernel_ready", "internal_largest_at_kernel_ready")


def _round4(n: int) -> int:
    return (n + 3) & ~3


@dataclass
class AppRam:
    name: str
    exec: int = 0
    data: int = 0
    heap: int = 0
    stack: int = 0
    transient_blocks: dict = field(default_factory=dict)
    manifest_raw: int = 0

    @property
    def transient(self) -> int:
        """loader.c load_transient_peak: the manifest is parsed and freed before the
        symbol tables are read, so the peak is the section tables plus the larger of
        the two phases."""
        tables = (self.transient_blocks["section headers"]
                  + self.transient_blocks["section names"])
        symbols = sum(v for k, v in self.transient_blocks.items()
                      if k not in ("section headers", "section names", "manifest buffer"))
        manifest = self.manifest_raw + 1 + MANIFEST_TREE_BYTES if self.manifest_raw else 0
        return tables + max(manifest, symbols)


def _sections(blob: bytes) -> tuple[list[dict], int]:
    if len(blob) < 52 or blob[:4] != b"\x7fELF" or blob[4] != 1:
        raise ValueError("not a 32-bit ELF")
    shoff, = struct.unpack_from("<I", blob, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", blob, 0x2E)
    secs = []
    for i in range(shnum):
        base = shoff + i * shentsize
        name, typ, flags, _addr, off, size, link = struct.unpack_from("<IIIIIII", blob, base)
        secs.append({"name_off": name, "type": typ, "flags": flags,
                     "off": off, "size": size, "link": link})
    names_sec = secs[shstrndx]
    names = blob[names_sec["off"]:names_sec["off"] + names_sec["size"]]
    for sec in secs:
        end = names.find(b"\0", sec["name_off"])
        sec["name"] = names[sec["name_off"]:end].decode("ascii", "replace")
    return secs, names_sec["size"]


def read_app(name: str, blob: bytes, rela_buffer: int | None = None) -> AppRam:
    """The RAM one launch of `blob` takes. `rela_buffer` models a loader that
    reads a whole RELA section at once (the pre-MEM-01 behaviour): the buffer
    replaces the fixed chunk."""
    secs, shstrtab_size = _sections(blob)
    app = AppRam(name)
    manifest = {}
    symtab = strtab = 0
    for sec in secs:
        sname = sec["name"]
        if sname == ".duneos_manifest":
            raw = blob[sec["off"]:sec["off"] + sec["size"]]
            app.manifest_raw = sec["size"]
            manifest = json.loads(raw.split(b"\0")[0].decode("utf-8", "replace") or "{}")
        if sec["type"] == SHT_SYMTAB:
            symtab = sec["size"]
            strtab = secs[sec["link"]]["size"]
        if not sec["flags"] & SHF_ALLOC or sec["size"] == 0:
            continue
        if sname.startswith((".text", ".literal")):
            app.exec += _round4(sec["size"])
        elif sname.startswith((".rodata", ".data", ".bss")):
            app.data += _round4(sec["size"])
    app.heap = int(manifest.get("heap_size", 0) or 0)
    app.stack = int(manifest.get("stack_size", 0) or 0) or DEFAULT_STACK
    app.transient_blocks = {
        "section headers": len(secs) * SHDR_SIZE,
        "section names": shstrtab_size + 1,
        "manifest buffer": app.manifest_raw + 1,
        "symtab": symtab,
        "strtab": strtab + 1,
        ("relocation buffer" if rela_buffer is not None else "relocation chunk"):
            rela_buffer if rela_buffer is not None else RELA_CHUNK_BYTES,
    }
    return app


def load_capacity(path: Path) -> dict | None:
    """The board's capacity, or None when it has no ram_budget.yaml. Each figure
    is `{value, source, date}`; the result maps a figure's name to its value."""
    import yaml
    if not path.exists():
        return None
    raw = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    cap = {key: (raw.get(key) or {}).get("value") for key in FIGURES}
    margins = dict(DEFAULT_MARGINS)
    margins.update(raw.get("margins") or {})
    cap["margins"] = margins
    cap["wifi_baseline"] = raw.get("wifi_baseline") or None
    cap["wifi_stack"] = raw.get("wifi_stack") or {}
    cap["known_shortfalls"] = _known_shortfalls(raw.get("known_shortfalls") or [], path)
    return cap


SHORTFALL_KEYS = ("profile", "row", "reason", "tracked_by", "measured")


def _known_shortfalls(entries: list, path: Path) -> list[dict]:
    """The acknowledged shortfalls of ram_budget.yaml. Every key is mandatory: an
    acknowledgement without its reason, tracking id and board measurement is a mute."""
    for entry in entries:
        missing = [k for k in SHORTFALL_KEYS if not (isinstance(entry, dict) and entry.get(k))]
        if missing:
            raise ValueError(f"{path}: known_shortfalls entry {entry!r} lacks {', '.join(missing)}")
    return entries


def _acknowledgement(cap: dict, profile: str, label: str, resource: str) -> dict | None:
    """The `known_shortfalls` entry covering a failing row: `row` is the resource's
    name (e.g. `WiFi floor: internal free`) or the start of the scenario's label
    (e.g. `S3 WiFi up`)."""
    for entry in cap.get("known_shortfalls") or []:
        if entry["profile"] == profile and (entry["row"] == resource
                                            or label.startswith(entry["row"])):
            return entry
    return None


def services(profile: dict) -> list[str]:
    """S1: every init_flash entry that stays resident (restart other than `no`)."""
    names = []
    for entry in profile.get("init_flash", []):
        # YAML 1.1 reads an unquoted `no` as False; load_profile already maps
        # it to "no", and a profile built by hand may still carry False.
        if entry.get("restart", "no") in ("no", False):
            continue
        stem = Path(entry.get("path", "")).name
        names.append(stem[:-4] if stem.endswith(".dap") else stem)
    return names


WIFI_UP_LABEL = "S3 WiFi up (the launcher loads beside the WiFi stack)"


def ships_wifi(profile: dict) -> bool:
    return any(Path(p).name.startswith("wifi_daemon") for p in
               [e.get("path", "") for e in profile.get("init_flash", [])]
               + list(profile.get("apps_flash", [])))


def boots_wifi(profile: dict) -> bool:
    """Case (a): wifi_daemon is a boot service, so duneos_wifi_init() runs with the
    boot set resident and must pass its pre-flight."""
    return "wifi_daemon" in services(profile)


S4_LABEL = "S4 script (sh and one command beside the boot set)"


def _is_bin(name: str) -> bool:
    from .system import _app_entry
    entry = _app_entry(name)
    return entry is not None and entry[0].parent.name == "bin"


def ships_sh(profile: dict) -> bool:
    return "sh" in list(profile.get("apps_flash", [])) + list(profile.get("apps_sd", []))


def s4_candidates(profile: dict, is_bin=None) -> list[str]:
    """The flash bins a script line may start beside `sh`: every bin of the profile's
    flash image that is not already resident."""
    is_bin = _is_bin if is_bin is None else is_bin
    s1 = services(profile)
    return [n for n in profile.get("apps_flash", [])
            if n != "sh" and n not in s1 and is_bin(n)]


def scenarios(profile: dict, sizes: dict[str, int] | None = None,
              is_bin=None) -> list[tuple[str, list[str], bool]]:
    """(label, resident apps, gating). `sizes` maps an app to its exec bytes: with it
    the S4 scenario adds the flash bin of the largest exec (ties go to the name
    that sorts first); without it S4 lists `sh` alone."""
    s1 = services(profile)
    out = [("S1 boot", s1, True)]
    if "iconcache" in profile.get("apps_flash", []):
        out.append(("S2a background (launcher + iconcache)", s1 + ["iconcache"], False))
        out.append(("S2b handoff (iconcache in the launcher's place)",
                    [n for n in s1 if n != "launcher"] + ["iconcache"], True))
    if ships_wifi(profile) and "launcher" in s1:
        # Case (b): WiFi started from the wifi app, the user goes home, and the
        # launcher (never resident while a child runs, ADR 031) loads again with
        # wifi_daemon and the WiFi stack still up.
        out.append((WIFI_UP_LABEL,
                    s1 + (["wifi_daemon"] if "wifi_daemon" not in s1 else []), True))
    if ships_sh(profile):
        # SCRIPT-04: a resident shell hands a line to /bin/sh, which then starts a
        # command: the boot set, sh and that command are resident at once. On a board
        # with PSRAM the line is any scripting line; on one without, only a SCRIPT-04
        # construct (`( list )`, a job, `wait`), the shell running the rest itself.
        names = s1 + (["sh"] if "sh" not in s1 else [])
        known = [n for n in s4_candidates(profile, is_bin) if sizes and n in sizes]
        if known:
            names.append(sorted(known, key=lambda n: (-sizes[n], n))[0])
        out.append((S4_LABEL, names, True))
    return out


def _with_wifi_stack(cap: dict) -> dict:
    """The capacity left once the WiFi stack is resident. Its cost is a measured
    field of ram_budget.yaml (`wifi_stack`); `null` leaves the internal-RAM
    figures it would reduce unmeasured, never silently unchanged."""
    stack = cap.get("wifi_stack") or {}
    out = dict(cap)
    used = stack.get("internal_bytes")
    free, largest = cap["internal_free_at_kernel_ready"], cap["internal_largest_at_kernel_ready"]
    out["internal_free_at_kernel_ready"] = (
        None if used is None or free is None else free - used)
    left = stack.get("internal_largest_after")
    out["internal_largest_at_kernel_ready"] = left if left is not None else None
    return out


def _wifi_rows(cap: dict, apps: list[AppRam]) -> list[tuple[str, int | None, int | None, str]]:
    """What is left of INTERNAL RAM once the boot set runs, against the floor
    duneos_wifi_init() demands. Anchored on a boot measured on the board
    (`wifi_baseline`): an app in the set but not in the measurement is charged its
    slot and every pool, as if all of it landed in the general heap (conservative);
    an app measured but absent earns no credit. With the measured set itself the
    prediction is the measurement."""
    base = cap.get("wifi_baseline") or {}
    psram, ext = bool(cap.get("psram")), pool_external_min()
    added = [a for a in apps if a.name not in set(base.get("apps") or [])]

    def charge(a: AppRam) -> int:
        return SLOT_OVERHEAD + a.data + internal_heap(a, psram, ext) + a.stack

    cost = sum(charge(a) for a in added)
    who = ", ".join(f"{a.name} {charge(a)} B" for a in added) \
        or "no app beyond the measured boot"
    rows = []
    for label, key, floor in (("WiFi floor: internal free", "internal_free", WIFI_MIN_FREE_INTERNAL),
                              ("WiFi floor: internal largest", "internal_largest", WIFI_MIN_LARGEST_BLOCK)):
        measured = base.get(key)
        have = None if measured is None else measured - cost
        rows.append((label, floor, have, who))
    return rows


CODE_IN_DATA_POOL = object()


def exec_in_data_pool(board_yaml: Path) -> bool:
    """True when the board's cpu carves no exec pool: CONFIG_DUNEOS_EXEC_POOL_KB
    depends on IDF_TARGET_ARCH_XTENSA (kernel/duneos_loader/Kconfig), so on any
    other cpu the loader puts code in the data pool, PSRAM first. The cpu is the
    one bspgen classifies with the same XTENSA_CPUS; no board.yaml reads as Xtensa."""
    import yaml
    if not board_yaml.exists():
        return False
    cpu = ((yaml.safe_load(board_yaml.read_text(encoding="utf-8")) or {})
           .get("board") or {}).get("cpu")
    return cpu is not None and cpu not in XTENSA_CPUS


def _top(apps: list[AppRam], pick) -> str:
    rows = sorted(((pick(a), a.name) for a in apps), reverse=True)[:3]
    return ", ".join(f"{n} {v} B" for v, n in rows)


def _scenario_checks(cap: dict, apps: list[AppRam]) -> list[tuple[str, int | None, int | None, str]]:
    """(resource, need, have, contributors); have None when not measured."""
    m = cap["margins"]
    psram = bool(cap.get("psram"))
    ext = pool_external_min()
    rows = []

    exec_need = sum(a.exec for a in apps)
    if cap.get("exec_in_data_pool"):
        rows.append(("exec pool", exec_need, CODE_IN_DATA_POOL, _top(apps, lambda a: a.exec)))
    else:
        exec_have = None if cap["exec_pool"] is None else cap["exec_pool"] - m["exec"]
        rows.append(("exec pool", exec_need, exec_have, _top(apps, lambda a: a.exec)))

    peak = max((a.transient for a in apps), default=0)
    peak_app = max(apps, key=lambda a: a.transient, default=None)
    free, arena, captured = (cap["internal_free_at_kernel_ready"], cap["arena"],
                             cap["captured_pool"])
    if psram:
        need = sum(internal_heap(a, psram, ext) + a.stack + SLOT_OVERHEAD
                   for a in apps) + peak
        have = None if free is None else free - m["internal"]
        rows.append(("internal RAM (heap pools + stacks + load transient)", need, have,
                     _top(apps, lambda a: internal_heap(a, psram, ext) + a.stack)
                     + (f", load transient of {peak_app.name} {peak} B" if peak_app else "")))
    else:
        need = sum(a.data + a.heap + a.stack + SLOT_OVERHEAD for a in apps) + peak
        have = (None if None in (free, arena, captured)
                else free + arena - captured - m["arena"])
        rows.append(("internal RAM + arena", need, have,
                     _top(apps, lambda a: a.data + a.heap + a.stack)
                     + (f", load transient of {peak_app.name} {peak} B" if peak_app else "")))

    # The arena serves the data pool, heap pool and stack of a no-PSRAM board; the
    # load's transient buffers come from the heap. With no arena (PSRAM board) the
    # stacks and heap pools fall to internal RAM too (supervisor.c
    # duneos_supervisor_arena_alloc); the data pool is in PSRAM.
    arena_blocks, heap_blocks = [], []
    for a in apps:
        stack = (a.stack, f"{a.name} stack")
        (heap_blocks if psram else arena_blocks).append(stack)
        if psram and a.heap and internal_heap(a, psram, ext):
            heap_blocks.append((a.heap, f"{a.name} heap pool"))
        for label, size in a.transient_blocks.items():
            heap_blocks.append((size, f"{a.name} {label}"))
        if not psram:
            arena_blocks.append((a.data, f"{a.name} data pool"))
            if a.heap:
                arena_blocks.append((a.heap, f"{a.name} heap pool"))

    def biggest(blocks):
        top = sorted(blocks, reverse=True)[:3]
        return (top[0][0] if top else 0), ", ".join(f"{n} {v} B" for v, n in top)

    if not psram:
        need, who = biggest(arena_blocks)
        have = None if None in (arena, captured) else arena - captured - m["arena"]
        rows.append(("largest block, arena", need, have, who))
    external = [(a.heap, a.name) for a in apps if psram and a.heap > ext]
    if external:
        rows.append(("PSRAM (heap pools above the internal threshold)",
                     sum(h for h, _ in external), cap["psram"],
                     ", ".join(f"{n} {h} B" for h, n in sorted(external, reverse=True)[:3])))
    largest = cap["internal_largest_at_kernel_ready"]
    need, who = biggest(heap_blocks)
    rows.append(("largest block, heap", need,
                 None if largest is None else largest - m["internal"], who))
    return rows


def check_scenarios(profile: dict, cap: dict, built: dict, unbuilt: list[str],
                    out=print, sizes: dict[str, int] | None = None, is_bin=None) -> int:
    failures = 0
    used: set[int] = set()
    for name in unbuilt:
        out(f"  RAM budget ✗ {name}: unbuilt — build it "
            f"(dbt system build --profile {profile['name']})")
        failures += 1

    for label, names, gating in scenarios(profile, sizes, is_bin):
        apps = [built[n] for n in names if n in built]
        out(f"  RAM budget — {label}: {len(apps)} app(s)")
        scenario_failed = False
        rows = _scenario_checks(_with_wifi_stack(cap) if label == WIFI_UP_LABEL else cap,
                                apps)
        if label == "S1 boot" and boots_wifi(profile):
            rows += _wifi_rows(cap, apps)
        for resource, need, have, contributors in rows:
            if have is CODE_IN_DATA_POOL:
                out(f"    {resource:<40} need {need:>7} B   none on this cpu: code is in the data pool (PSRAM)")
                continue
            if have is None:
                out(f"    {resource:<40} need {need:>7} B   not measured")
                continue
            headroom = have - need
            if headroom >= 0:
                out(f"    {resource:<40} need {need:>7} B  of {have:>7} B  headroom {headroom} B")
                continue
            ack = _acknowledgement(cap, profile["name"], label, resource)
            if ack is not None:
                used.add(id(ack))
                out(f"    {resource:<40} need {need:>7} B  of {have:>7} B  "
                    f"⚠ short by {-headroom} B in {label} (known, tracked by {ack['tracked_by']})")
                out(f"      reason: {ack['reason']}")
                out(f"      measured: {ack['measured']}")
                continue
            scenario_failed = True
            out(f"    {resource:<40} need {need:>7} B  of {have:>7} B  "
                f"✗ short by {-headroom} B in {label}")
            out(f"      largest contributors: {contributors}")
        if scenario_failed:
            if gating:
                failures += 1
            else:
                out("      does not fit — the launcher will hand off")
        elif not gating:
            out("      fits")
    for ack in cap.get("known_shortfalls") or []:
        if ack["profile"] == profile["name"] and id(ack) not in used:
            out(f"  RAM budget notice: the known shortfall '{ack['row']}' of "
                f"'{ack['profile']}' (tracked by {ack['tracked_by']}) no longer applies — "
                f"remove it from ram_budget.yaml known_shortfalls")
    return failures


def locate_elf(name: str) -> Path | None:
    from .system import _app_entry
    entry = _app_entry(name)
    if entry is None:
        return None
    elf = entry[0] / "build" / "app.elf"
    return elf if elf.exists() else None


def check_profile(profile: dict, *, root: Path | None = None, locate=None,
                  rela_buffer: int | None = None, is_bin=None, out=print) -> int:
    """Number of gating failures; prints the report."""
    root = DUNEOS_ROOT if root is None else root
    locate = locate_elf if locate is None else locate
    board = profile["board"]
    cap = load_capacity(Path(root) / "boards" / board / "ram_budget.yaml")
    out(f"\n  RAM budget — profile '{profile['name']}' (board: {board})")
    if cap is None:
        out("  RAM budget: board not measured")
        return 0
    cap["exec_in_data_pool"] = exec_in_data_pool(Path(root) / "boards" / board / "board.yaml")

    board_file = Path(root) / ".duneos_board"
    active = board_file.read_text().strip() if board_file.exists() else None
    if active is not None and active != board:
        out(f"  RAM budget ✗ the built ELFs are for '{active}' (.duneos_board), "
            f"not '{board}' — run `dbt system use {profile['name']}` and "
            f"`dbt system build --profile {profile['name']}`")
        return 1

    needed = []
    for _, names, _ in scenarios(profile):
        needed += [n for n in names if n not in needed]
    built, unbuilt = {}, []
    for name in needed:
        elf = locate(name)
        if elf is None:
            unbuilt.append(name)
            continue
        built[name] = read_app(name, Path(elf).read_bytes(), rela_buffer)
    if ships_sh(profile):
        for name in s4_candidates(profile, is_bin):
            elf = name not in built and locate(name)
            if elf:
                built[name] = read_app(name, Path(elf).read_bytes(), rela_buffer)
    return check_scenarios(profile, cap, built, unbuilt, out,
                           sizes={n: a.exec for n, a in built.items()}, is_bin=is_bin)
