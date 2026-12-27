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

from . import profile_groups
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

DRV_WIFI_C = "kernel/duneos_kernel/src/drivers/net/drv_wifi.c"
APP_HEAP_H = "kernel/duneos_kernel/include/duneos/app_heap.h"
_POOL_EXTERNAL_MIN = re.compile(r"#define\s+DUNEOS_POOL_EXTERNAL_MIN\s+(\d+)u?")
_C_SIZE = r"\(?\s*(\d+)(?:\s*\*\s*(\d+))?\s*\)?"


def drv_wifi_constant(name: str, text: str | None = None, root: Path | None = None) -> int:
    """A byte constant of drv_wifi.c (`(55 * 1024)` or a plain number), read from the
    kernel source so the model cannot drift from the pre-flight it models."""
    if text is None:
        text = (Path(root if root is not None else Path(__file__).resolve().parents[2])
                / DRV_WIFI_C).read_text(encoding="utf-8")
    match = re.search(rf"#define\s+{name}\s+{_C_SIZE}\s*$", text, re.MULTILINE)
    if match is None:
        raise ValueError(f"{DRV_WIFI_C}: no {name}")
    return int(match.group(1)) * (int(match.group(2)) if match.group(2) else 1)


# drv_wifi.c WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT and WIFI_INIT_MIN_LARGEST_BLOCK: below either,
# duneos_wifi_init() refuses with -ENOMEM. A board.yaml `wifi_min_free_internal` replaces the
# first, for that board only.
WIFI_MIN_FREE_INTERNAL = drv_wifi_constant("WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT")
WIFI_MIN_LARGEST_BLOCK = drv_wifi_constant("WIFI_INIT_MIN_LARGEST_BLOCK")


def wifi_min_free_internal(board: dict | None) -> int:
    declared = (board or {}).get("wifi_min_free_internal")
    return WIFI_MIN_FREE_INTERNAL if declared is None else int(declared)


LOADER_KCONFIG = "kernel/duneos_loader/Kconfig"


def exec_overflow_floor_net(root: Path | None = None) -> int:
    """What the loader keeps free beside a running radio when it lends an exec overflow
    (DUNEOS_EXEC_OVERFLOW_FLOOR_NET), read from its Kconfig so the model cannot drift."""
    text = (Path(root if root is not None else Path(__file__).resolve().parents[2])
            / LOADER_KCONFIG).read_text(encoding="utf-8")
    match = re.search(r"config DUNEOS_EXEC_OVERFLOW_FLOOR_NET\b.*?\n\s+default\s+(\d+)", text, re.S)
    if match is None:
        raise ValueError(f"{LOADER_KCONFIG}: no DUNEOS_EXEC_OVERFLOW_FLOOR_NET")
    return int(match.group(1))


def _lends_heap(cap: dict) -> bool:
    """The ESP32-S3 loader: an overflow range is a block of the internal heap, refused under a
    floor. The plain ESP32 path (a keep rule, word stores) checks no floor."""
    return bool(cap.get("exec_overflow_max")) and not cap.get("exec_keep")


def overflow_floor(cap: dict, radio_up: bool) -> int:
    """The floor the loader applies (loader.c exec_overflow_floor): the WiFi start watermark
    with the radio down, DUNEOS_EXEC_OVERFLOW_FLOOR_NET with it up."""
    return exec_overflow_floor_net() if radio_up else cap.get("wifi_min_free", WIFI_MIN_FREE_INTERNAL)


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
FIGURES = ("exec_pool", "exec_overflow_max", "exec_keep", "exec_pool_8bit_released", "arena", "captured_pool", "psram",
           "internal_free_at_kernel_ready", "internal_largest_at_kernel_ready")


def _boot_free(cap: dict) -> int | None:
    """The 8-bit free RAM of the measured boot (`wifi_baseline`, else the kernel-ready figure),
    on the exec layout this tree builds: a boot measured while the exec pool still took its block
    from the 8-bit heap earns that block back (`exec_pool_8bit_released`)."""
    base = cap.get("wifi_baseline") or {}
    free0 = base.get("internal_free", cap["internal_free_at_kernel_ready"])
    return None if free0 is None else free0 + (cap.get("exec_pool_8bit_released") or 0)


# An app under this many bytes never spills first (DUNEOS_EXEC_POOL_SPILL_MIN in exec_pool.h).
EXEC_SPILL_MIN = 4096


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
    board_yaml = path.parent / "board.yaml"
    board = None
    if board_yaml.exists():
        board = (yaml.safe_load(board_yaml.read_text(encoding="utf-8")) or {}).get("board")
    cap["wifi_min_free"] = wifi_min_free_internal(board)
    if "wifi_stack" in raw:
        raise ValueError(f"{path}: `wifi_stack` is gone; the station's cost is "
                         f"network.modes.sta (internal_bytes, internal_largest_after)")
    from . import netledger
    errors = netledger.validate_network(raw.get("network") or {}, f"{path}: network")
    if errors:
        raise ValueError("\n".join(errors))
    problems = netledger.board_errors(raw, str(path))
    if problems:
        raise ValueError("\n".join(problems))
    cap["network"] = raw.get("network") or {}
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
    # A daemon stage re-checks the network floor its `NET network` scenario already
    # measures, so that scenario's acknowledgement covers the same figure there.
    covers = [label] + (["NET network"] if label.startswith(DAEMON_LABEL) else [])
    for entry in cap.get("known_shortfalls") or []:
        if entry["profile"] == profile and (entry["row"] == resource
                                            or any(c.startswith(entry["row"]) for c in covers)):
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


NTPD_Q_LABEL = "S3q WiFi up + `ntpd -q` (the wifi app in the launcher's place)"


def ships_wifi(profile: dict) -> bool:
    return any(Path(p).name.startswith("wpa_supplicant") for p in
               [e.get("path", "") for e in profile.get("init_flash", [])]
               + profile_groups.apps_flash(profile))


def boots_wifi(profile: dict) -> bool:
    """Case (a): wpa_supplicant is a boot service, so duneos_wifi_init() runs with the
    boot set resident and must pass its pre-flight."""
    return "wpa_supplicant" in services(profile)


NETWORK_KEYS = ("modes", "tcp_connections", "sockets", "ap_stations", "with")
NETWORK_COUNTS = ("tcp_connections", "sockets", "ap_stations")
NETWORK_MODES = ("sta", "ap", "apsta", "eth")
NETWORK_LABEL = "NET network up"
# An app that serves over the network runs in the launcher's place (ADR 031), beside the
# station stack: `network.with` names it and the figures of its `services` entry are charged.
SERVICE_LABEL = "NET bala remote"
SERVICE_APPS = {"bala": "bala_remote"}
AP_APPS = ("ap_daemon", "ap_smoke", "hostapd")


def network_decl(profile: dict) -> dict:
    """The validated `network:` key of a profile: `{modes, tcp_connections, sockets,
    ap_stations}`, absent keys defaulted. Raises ValueError naming what is wrong."""
    raw = profile.get("network")
    name = profile.get("name", "?")
    if raw is None:
        raw = {}
    if not isinstance(raw, dict):
        raise ValueError(f"profile '{name}': network must be a mapping")
    for key in raw:
        if key not in NETWORK_KEYS:
            raise ValueError(f"profile '{name}': unknown network key '{key}' "
                             f"(allowed: {', '.join(NETWORK_KEYS)})")
    modes = raw.get("modes") or []
    if not isinstance(modes, list):
        raise ValueError(f"profile '{name}': network.modes must be a list")
    for mode in modes:
        if mode not in NETWORK_MODES:
            raise ValueError(f"profile '{name}': unknown network mode '{mode}' "
                             f"(allowed: {', '.join(NETWORK_MODES)})")
    out = {"modes": list(modes)}
    apps = raw.get("with") or []
    if not isinstance(apps, list) or not all(isinstance(a, str) and a for a in apps):
        raise ValueError(f"profile '{name}': network.with must be a list of app names")
    out["with"] = list(apps)
    for key in NETWORK_COUNTS:
        value = raw.get(key, 0)
        if isinstance(value, bool) or not isinstance(value, int) or value < 0:
            raise ValueError(f"profile '{name}': network.{key} must be a non-negative integer")
        out[key] = value
    return out


def _ships(profile: dict, names: tuple[str, ...]) -> bool:
    paths = ([e.get("path", "") for e in profile.get("init_flash", [])]
             + profile_groups.apps_flash(profile) + profile_groups.apps_sd(profile)
             + [e.get("path", "") for e in profile.get("init_sd", [])])
    return any(Path(p).name.removesuffix(".dap") in names for p in paths)


def network_modes(profile: dict) -> list[str]:
    """The modes a profile can bring up: the inference of what it ships (wpa_supplicant
    gives `sta`, an AP app `ap`, both `apsta`) plus the declaration, which only adds.
    A station and an AP together are `apsta`, whose own figure is charged."""
    decl = network_decl(profile)
    found = set(decl["modes"])
    if ships_wifi(profile):
        found.add("sta")
    if _ships(profile, AP_APPS):
        found.add("ap")
    if "sta" in found and "ap" in found:
        found |= {"apsta"}
    if "apsta" in found:
        found -= {"sta", "ap"}
    return [m for m in NETWORK_MODES if m in found]


def network_label(profile: dict) -> str:
    return f"{NETWORK_LABEL} ({'+'.join(network_modes(profile))})"


def service_apps(profile: dict) -> list[str]:
    """The `network.with` apps that have a service ledger entry."""
    return [a for a in network_decl(profile)["with"] if a in SERVICE_APPS]


def service_label(profile: dict) -> str:
    return f"{SERVICE_LABEL} ({'+'.join(network_modes(profile))})"


S4_LABEL = "S4 script (sh and one command beside the boot set)"


def _is_bin(name: str) -> bool:
    from .system import _app_entry
    entry = _app_entry(name)
    return entry is not None and entry[0].parent.name == "bin"


def ships_sh(profile: dict) -> bool:
    return "sh" in profile_groups.apps_flash(profile) + profile_groups.apps_sd(profile)


def s4_candidates(profile: dict, is_bin=None) -> list[str]:
    """The flash bins a script line may start beside `sh`: every bin of the profile's
    flash image that is not already resident."""
    is_bin = _is_bin if is_bin is None else is_bin
    s1 = services(profile)
    return [n for n in profile_groups.apps_flash(profile)
            if n != "sh" and n not in s1 and is_bin(n)]


DAEMON_LABEL = "NET daemon"
# One radio, one network daemon at a time on a board without PSRAM (BENCH-FIX-01): the
# daemon and the mode whose cost it brings. hostapd counts as an access-point app.
NETWORK_DAEMONS = {"wpa_supplicant": "sta", "hostapd": "ap"}
# What can be on screen beside a resident daemon; `recover` is the fallback screen.
FOREGROUND_APPS = ("launcher", "settings", "wifi", "recover")


def daemon_stages(profile: dict, sizes: dict[str, int] | None = None) -> list[tuple[str, list[str], bool]]:
    """One gating stage per network daemon: the boot services (syslogd included), the daemon,
    and the largest of the foreground apps the profile ships. hostapd is staged for every
    profile with a launcher: the documentation has the person copy it to the card (it is
    optional there: a tree that has not built it skips it). Without `sizes` every foreground
    app is listed, so the caller builds them all."""
    s1 = services(profile)
    if "launcher" not in s1:
        return []
    shipped = [a for a in FOREGROUND_APPS if a != "launcher"
               and _ships(profile, (a,))]
    boot = [n for n in s1 if n != "launcher"]
    daemons = [d for d in NETWORK_DAEMONS if _ships(profile, (d,)) or d == "hostapd"]
    out = []
    for daemon in daemons:
        if sizes is None:
            fg = ["launcher"] + shipped
        else:
            known = [a for a in ["launcher"] + shipped if a in sizes]
            fg = [max(known, key=lambda a: (sizes[a], a))] if known else []
        names = boot + ([daemon] if daemon not in boot else []) + [a for a in fg if a not in boot]
        out.append((f"{DAEMON_LABEL} {daemon} ({NETWORK_DAEMONS[daemon]})", names, True))
    return out


def scenarios(profile: dict, sizes: dict[str, int] | None = None,
              is_bin=None, exclusive: bool = False) -> list[tuple[str, list[str], bool]]:
    """(label, resident apps, gating). `sizes` maps an app to its exec bytes: with it
    the S4 scenario adds the flash bin of the largest exec (ties go to the name
    that sorts first); without it S4 lists `sh` alone. `exclusive`: the board has no PSRAM,
    so one network daemon runs at a time and each has a stage of its own."""
    s1 = services(profile)
    out = [("S1 boot", s1, True)]
    if "iconcache" in profile_groups.apps_flash(profile):
        out.append(("S2a background (launcher + iconcache)", s1 + ["iconcache"], False))
        out.append(("S2b handoff (iconcache in the launcher's place)",
                    [n for n in s1 if n != "launcher"] + ["iconcache"], True))
    if ships_wifi(profile) and "launcher" in s1:
        # Case (b): WiFi started from the wifi app, the user goes home, and the
        # launcher (never resident while a child runs, ADR 031) loads again with
        # wpa_supplicant and the WiFi stack still up.
        out.append((WIFI_UP_LABEL,
                    s1 + (["wpa_supplicant"] if "wpa_supplicant" not in s1 else []), True))
    if (ships_wifi(profile) and "ntpd" not in s1
            and "ntpd" in profile_groups.apps_flash(profile) + profile_groups.apps_sd(profile)):
        # Without a resident ntpd the daemon runs `ntpd -q` right after the link comes up,
        # while the wifi app that joined it is still the foreground child: the launcher is
        # not resident then (ADR 031). Not gating: a pool that cannot take it leaves the
        # clock unset, which the report must say.
        wifi_app = [] if "wifi" in s1 or "wifi" not in profile_groups.apps_flash(profile) else ["wifi"]
        base = [n for n in s1 if n != "launcher"] if wifi_app else s1
        out.append((NTPD_Q_LABEL, base + wifi_app
                    + ([] if "wpa_supplicant" in s1 else ["wpa_supplicant"]) + ["ntpd"], False))
    if network_modes(profile):
        out.append((network_label(profile),
                    s1 + (["wpa_supplicant"] if ships_wifi(profile) and "wpa_supplicant" not in s1
                          else []), True))
    if network_modes(profile) and service_apps(profile):
        out.append((service_label(profile),
                    [n for n in s1 if n != "launcher"]
                    + (["wpa_supplicant"] if ships_wifi(profile) and "wpa_supplicant" not in s1 else [])
                    + [a for a in service_apps(profile) if a not in s1], True))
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
    if exclusive:
        out += daemon_stages(profile, sizes)
    return out


def _figure(cap: dict, *path):
    """A network figure of the capacity file ({value, source, ...}), or None."""
    node = cap.get("network") or {}
    for key in path:
        node = node.get(key) if isinstance(node, dict) else None
        if node is None:
            return None
    return node


def _with_wifi_stack(cap: dict) -> dict:
    """The capacity left once the station stack is resident. Its cost is the measured
    (or estimated) `network.modes.sta`; a missing figure leaves the internal-RAM
    figures it would reduce unmeasured, never silently unchanged."""
    held = _figure(cap, "modes", "sta", "internal_bytes")
    left = _figure(cap, "modes", "sta", "internal_largest_after")
    out = dict(cap)
    free = cap["internal_free_at_kernel_ready"]
    out["internal_free_at_kernel_ready"] = (
        None if held is None or free is None else free - held["value"])
    out["internal_largest_at_kernel_ready"] = left["value"] if left is not None else None
    return out


def _charged(cap: dict, apps: list[AppRam], owned: tuple[str, ...] = (),
             handed_off: dict[str, AppRam] | None = None) -> tuple[int, str]:
    """What the apps cost beyond the measured boot (`wifi_baseline.apps`): their slot
    and every pool, as if all of it landed in internal RAM. `owned` names apps whose
    resident cost is already inside a measured network figure (not charged twice);
    `handed_off` are measured-boot apps the scenario stops (ADR 031), whose charge is
    returned."""
    base = cap.get("wifi_baseline") or {}
    psram, ext = bool(cap.get("psram")), pool_external_min()
    added = [a for a in apps if a.name not in set(base.get("apps") or []) and a.name not in owned]

    def charge(a: AppRam) -> int:
        return SLOT_OVERHEAD + a.data + internal_heap(a, psram, ext) + a.stack

    back = [a for a in (handed_off or {}).values()]
    return (sum(charge(a) for a in added) - sum(charge(a) for a in back),
            ", ".join(f"{a.name} {charge(a)} B" for a in added)
            or "no app beyond the measured boot")


def _wifi_rows(cap: dict, apps: list[AppRam]) -> list[tuple[str, int | None, int | None, str]]:
    """What is left of INTERNAL RAM once the boot set runs, against the floor
    duneos_wifi_init() demands. Anchored on a boot measured on the board
    (`wifi_baseline`): an app in the set but not in the measurement is charged its
    slot and every pool, as if all of it landed in the general heap (conservative);
    an app measured but absent earns no credit. With the measured set itself the
    prediction is the measurement."""
    base = cap.get("wifi_baseline") or {}
    cost, who = _charged(cap, apps)
    rows = []
    for label, key, floor in (("WiFi floor: internal free", "internal_free",
                               cap.get("wifi_min_free", WIFI_MIN_FREE_INTERNAL)),
                              ("WiFi floor: internal largest", "internal_largest", WIFI_MIN_LARGEST_BLOCK)):
        measured = base.get(key)
        have = None if measured is None else measured - cost
        rows.append((label, floor, have, who))
    return rows


def _target_rows(cap: dict, apps: list[AppRam]) -> list[tuple[str, int | None, int | None, str]]:
    """The measured target of `network.floor` (`idle_free_min`, `sta_free_min`,
    `sta_largest_min`) against the measured boot, charged like `_wifi_rows`: the boot set
    with no WiFi, then with the station stack resident. A figure not measured yet reads
    `not measured`, never a pass."""
    idle = _figure(cap, "floor", "idle_free_min")
    sta_free = _figure(cap, "floor", "sta_free_min")
    sta_largest = _figure(cap, "floor", "sta_largest_min")
    free0 = _boot_free(cap)
    cost, who = _charged(cap, apps)
    resident = 0
    if not cap.get("exec_in_data_pool") and cap.get("exec_pool") is not None:
        resident = _exec_rows(cap, apps)[2]
    have_idle = None if free0 is None else free0 - cost - resident
    held = _figure(cap, "modes", "sta", "internal_bytes")
    left = _figure(cap, "modes", "sta", "internal_largest_after")
    have_sta = None if have_idle is None or held is None else have_idle - held["value"]
    rows = []
    if idle:
        rows.append(("Target: idle internal free", idle["value"], have_idle, who))
    if sta_free:
        tag = " (estimate)" if held is not None and held["source"] == "estimate" else ""
        rows.append((f"Target: station internal free{tag}", sta_free["value"], have_sta, who))
    if sta_largest:
        tag = " (estimate)" if left is not None and left["source"] == "estimate" else ""
        rows.append((f"Target: station internal largest{tag}", sta_largest["value"],
                     None if left is None else left["value"], who))
    return rows


COST_UNKNOWN = object()
NOT_MEASURED_YET = object()
CODE_IN_DATA_POOL = object()

# The per-unit figures and the profile counts they multiply.
_UNIT_OF = (("tcp_connections", "tcp_connection"), ("ap_stations", "ap_station"))


def _unit_cost(cap: dict, count_key: str, decl: dict):
    """(unit name, per-unit figure) a count is charged at; sockets take the dearer of the
    UDP and TCP figures present."""
    if count_key == "sockets":
        figs = [(u, _figure(cap, "per_unit", u)) for u in ("udp_socket", "tcp_socket")]
        figs = [(u, f) for u, f in figs if f is not None]
        return max(figs, key=lambda uf: uf[1]["value"]) if figs else ("tcp_socket", None)
    unit = dict(_UNIT_OF)[count_key]
    return unit, _figure(cap, "per_unit", unit)


def _ap_is_hostapd_only(profile: dict) -> bool:
    """The access point comes only from the hostapd the profile ships: no AP app and no
    declared mode adds it, so its largest-block figure may still be unmeasured."""
    return (_ships(profile, ("hostapd",)) and not _ships(profile, ("ap_daemon", "ap_smoke"))
            and not network_decl(profile)["modes"])


def _network_rows(profile: dict, cap: dict, apps: list[AppRam], serving: bool = False,
                  built_apps: dict[str, AppRam] | None = None, modes: list[str] | None = None,
                  unmeasured_ok: bool = False, handoff: bool = False,
                  placement_overflow: int = 0):
    """The NET scenario: what the declared modes and units hold, against what is left of
    the measured boot, and the largest block each mode leaves. A figure that is only an
    estimate is charged and labelled; a mode or unit with none is `cost unknown`."""
    modes = network_modes(profile) if modes is None else modes
    unmeasured_ok = unmeasured_ok or _ap_is_hostapd_only(profile)
    decl = network_decl(profile)
    built_apps = built_apps or {}
    margin = cap["margins"]["internal"]
    floor_free = _figure(cap, "floor", "internal_free")
    floor_free = floor_free["value"] if floor_free else margin
    floor_largest = _figure(cap, "floor", "internal_largest")
    floor_largest = floor_largest["value"] if floor_largest else WIFI_MIN_LARGEST_BLOCK

    items: list[tuple[str, int]] = []
    unknown: list[str] = []
    estimate = False
    largest: list[int | None] = []
    for mode in modes:
        held = _figure(cap, "modes", mode, "internal_bytes")
        if held is None:
            unknown.append(f"mode {mode}")
        else:
            items.append((f"mode {mode}", held["value"]))
            estimate |= held["source"] == "estimate"
        left = _figure(cap, "modes", mode, "internal_largest_after")
        largest.append(None if left is None else left["value"])
        estimate |= left is not None and left["source"] == "estimate"

    traffic = decl["tcp_connections"] or decl["sockets"]
    for key in ("tcp_connections", "sockets", "ap_stations"):
        count = decl[key]
        if not count:
            continue
        unit, fig = _unit_cost(cap, key, decl)
        if fig is None:
            unknown.append(f"unit {unit}")
            continue
        items.append((f"{unit} x{count}", count * fig["value"]))
        estimate |= fig["source"] == "estimate"
    if traffic:
        flight = _figure(cap, "per_unit", "in_flight")
        if flight is None:
            unknown.append("unit in_flight")
        else:
            items.append(("in_flight", flight["value"]))
            estimate |= flight["source"] == "estimate"

    if serving:
        for app in service_apps(profile):
            svc = SERVICE_APPS[app]
            driving = _figure(cap, "services", svc, "driving")
            if driving is None:
                unknown.append(f"service {svc}")
                continue
            items.append((f"{svc} driving", driving["value"]))
            estimate |= driving["source"] == "estimate"

    free0 = _boot_free(cap)
    owned: tuple[str, ...] = ()
    handed_off = None
    if serving or handoff:
        owned = ("wpa_supplicant",) if modes and serving else ()
        present = {a.name for a in apps}
        handed_off = {n: built_apps[n] for n in (cap.get("wifi_baseline") or {}).get("apps") or []
                      if n not in present and n in built_apps}
    cost, _who = _charged(cap, apps, owned, handed_off)
    have_free = None if free0 is None else free0 - cost
    need_free = sum(v for _, v in items) + floor_free
    exec_rows: list = []
    overflowed: list = []
    spill = 0
    if not cap.get("exec_in_data_pool"):
        placed, spill, _held, overflowed = _exec_place(cap, apps)
        if serving:
            exec_rows = placed
        need_free += spill + max(0, placement_overflow - spill)
        if (spill or placement_overflow) and _lends_heap(cap):
            # The loader refuses an overflow that leaves the heap under the radio-up floor.
            need_free += max(0, exec_overflow_floor_net() - floor_free)

    named = sorted(items, key=lambda kv: -kv[1])
    per_unit = [kv for kv in named if not kv[0].startswith("mode ")]
    who = ", ".join(f"{n} {v} B" for n, v in named[:3])
    who = f"modes {'+'.join(modes)}; " + who
    if per_unit:
        who += f"; largest per-unit: {per_unit[0][0]}"
    tag = " (estimate)" if estimate else ""

    rows = list(exec_rows)
    if unknown:
        rows.append(("Network cost", 0, COST_UNKNOWN, "cost unknown: " + ", ".join(unknown)))
    rows.append((f"Network floor: internal free{tag}", need_free, have_free, who))
    no_largest = [m for m, v in zip(modes, largest) if v is None and "ap" in m]
    if no_largest and unmeasured_ok:
        have_largest = NOT_MEASURED_YET
        who_largest = "largest block left by mode " + ", ".join(no_largest)
    elif no_largest:
        have_largest = COST_UNKNOWN
        who_largest = "cost unknown: largest block left by mode " + ", ".join(no_largest)
    else:
        have_largest = (None if not largest or None in largest else min(largest))
        who_largest = f"modes {'+'.join(modes)}"
    rows.append((f"Network floor: internal largest{tag}", floor_largest, have_largest,
                 who_largest))
    if overflowed and not cap.get("exec_keep") and have_largest is not None:
        # One range of the heap is one contiguous block: the biggest app beside the network must
        # find it in the largest block the stack leaves.
        block = max(_round4(a.exec) for a in overflowed)
        rows.append((f"Network floor: exec overflow block{tag}", block, have_largest,
                     f"{max(overflowed, key=lambda a: a.exec).name} in one block of the internal heap"))
    if serving:
        rows += _remote_target_rows(cap, have_free, items, spill, have_largest, tag)
    return rows


def _remote_target_rows(cap, have_free, items, spill, have_largest, tag):
    """The measured target of the served remote (`network.floor.bala_remote_free_min` and
    `bala_remote_largest_min`): what is left after the modes, units and services, and the
    exec overflow the load holds, against the figure the 30 minute run must keep at each sample
    (steady state: the `in_flight` worst case is charged by the network floor row, not here)."""
    free_min = _figure(cap, "floor", "bala_remote_free_min")
    largest_min = _figure(cap, "floor", "bala_remote_largest_min")
    rows = []
    if free_min:
        steady = sum(v for name, v in items if name != "in_flight")
        left = None if have_free is None else have_free - steady - spill
        rows.append((f"Target: remote internal free{tag}", free_min["value"], left,
                     "what the network, the remote and the exec overflow leave; the in-flight worst case is the floor row above"))
    if largest_min and have_largest is not COST_UNKNOWN and have_largest is not NOT_MEASURED_YET:
        rows.append((f"Target: remote internal largest{tag}", largest_min["value"],
                     have_largest, "the largest block the station leaves"))
    return rows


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


def _exec_rows(cap: dict, apps: list[AppRam]):
    """The three figures of `_exec_place`; see there."""
    return _exec_place(cap, apps)[:3]


def _exec_place(cap: dict, apps: list[AppRam]):
    """(rows, 8-bit bytes the scenario may hold, 8-bit bytes its apps hold resident) of the exec
    pool check. With one pool the apps' code is summed against it less its margin. With the
    plain ESP32's IRAM-only range plus overflow ranges, each app is placed whole, in the order
    given (the order they load in), by the loader's rule: a block never straddles two ranges,
    only an app within `exec_overflow_max` goes to the overflow (one 8-bit heap range sized to
    the app, held while it lives), and with `exec_keep` (CONFIG_DUNEOS_EXEC_KEEP_BYTES) an app
    of at least EXEC_SPILL_MIN bytes that would leave the IRAM-only range without an extent of that size goes there first. An
    app that fits neither range whole is a row of its own. The IRAM-only range is taken as one
    extent: an app stopped before a bigger one loads is assumed to sit at the end of the used
    part (the launcher, loaded last of the boot set, is the case that matters). The second
    figure is what the scenario can hold at most, with the margin a command that loads later may
    take; the third is held at rest, what the apps alone put there."""
    need = sum(a.exec for a in apps)
    top = _top(apps, lambda a: a.exec)
    margin = cap["margins"]["exec"]
    if cap["exec_pool"] is None:
        return [("exec pool", need, None, top)], 0, 0, []
    bound = cap.get("exec_overflow_max") or 0
    if not bound:
        return [("exec pool", need, cap["exec_pool"] - margin, top)], 0, 0, []

    keep = cap.get("exec_keep") or 0
    iram_have = cap["exec_pool"] - (0 if keep else margin)
    free1, ov = iram_have, 0
    iram, over, lost = [], [], []
    for a in apps:
        s = a.exec
        if s == 0:
            continue
        spill_first = keep and EXEC_SPILL_MIN <= s <= bound and s <= free1 and free1 - s < keep
        if spill_first and ov + _round4(s) <= bound:
            ov += _round4(s)
            over.append(a)
        elif s <= free1:
            free1 -= s
            iram.append(a)
        elif s <= bound and ov + _round4(s) <= bound:
            ov += _round4(s)
            over.append(a)
        else:
            lost.append(a)
    # Commands that load later take the margin: from the overflow when the rule sends small apps
    # there, from the IRAM-only range otherwise. The row says all they need; what they can hold
    # stops at the bound.
    charge = ov + (margin if keep else 0)
    rows = [("exec pool", sum(a.exec for a in iram), iram_have, _top(iram, lambda a: a.exec))]
    if over or keep:
        rows.append(("exec pool overflow", charge, bound, _top(over, lambda a: a.exec) or "no app"))
    for a in lost:
        rows.append((f"exec pool placement of {a.name}", a.exec, max(free1, bound - ov),
                     f"{a.name} fits no range whole (IRAM-only extent {free1} B, overflow bound "
                     f"{bound} B with {ov} B taken)"))
    return rows, (min(bound, charge) if over or keep else 0), ov, over


def _with_built_exec_margin(cap: dict, locate) -> dict:
    """On a board that keeps an extent for its biggest app, the command that loads later is
    wpa_migrate, for a save_config: its size as built, not the figure of ram_budget.yaml."""
    elf = locate("wpa_migrate") if cap.get("exec_keep") else None
    if not elf:
        return cap
    size = read_app("wpa_migrate", Path(elf).read_bytes()).exec
    return {**cap, "margins": {**cap["margins"], "exec": _round4(size)}}


def _top(apps: list[AppRam], pick) -> str:
    rows = sorted(((pick(a), a.name) for a in apps), reverse=True)[:3]
    return ", ".join(f"{n} {v} B" for v, n in rows)


def _scenario_checks(cap: dict, apps: list[AppRam],
                     radio_up: bool = False) -> list[tuple[str, int | None, int | None, str]]:
    """(resource, need, have, contributors); have None when not measured."""
    m = cap["margins"]
    psram = bool(cap.get("psram"))
    ext = pool_external_min()
    rows = []

    exec_need = sum(a.exec for a in apps)
    spill = 0
    if cap.get("exec_in_data_pool"):
        rows.append(("exec pool", exec_need, CODE_IN_DATA_POOL, _top(apps, lambda a: a.exec)))
    else:
        exec_rows, spill, _held = _exec_rows(cap, apps)
        rows += exec_rows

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
        need = sum(a.data + a.heap + a.stack + SLOT_OVERHEAD for a in apps) + peak + spill
        have = (None if None in (free, arena, captured)
                else free + arena - captured - m["arena"])
        rows.append(("internal RAM + arena", need, have,
                     _top(apps, lambda a: a.data + a.heap + a.stack)
                     + (f", load transient of {peak_app.name} {peak} B" if peak_app else "")))

    if spill and _lends_heap(cap):
        floor = overflow_floor(cap, radio_up)
        rows.append(("internal heap kept by the exec overflow", floor + spill + peak,
                     free, f"floor {floor} B ({'radio up' if radio_up else 'WiFi start watermark'}) + "
                     f"overflow {spill} B + load transient {peak} B"))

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

    for label, names, gating in scenarios(profile, sizes, is_bin, exclusive=not cap.get("psram")):
        apps = [built[n] for n in names if n in built]
        if label.startswith(DAEMON_LABEL) and not any(a.name in NETWORK_DAEMONS for a in apps):
            out(f"  RAM budget — {label}: the daemon is not built in this tree, not checked")
            continue
        out(f"  RAM budget — {label}: {len(apps)} app(s)")
        scenario_failed = False
        if label.startswith(DAEMON_LABEL):
            rows = _daemon_rows(profile, cap, apps, label, sizes or {}, built,
                                [a for a in FOREGROUND_APPS if a in (sizes or {})])
        elif label.startswith(NETWORK_LABEL) or label.startswith(SERVICE_LABEL):
            rows = _network_rows(profile, cap, apps, serving=label.startswith(SERVICE_LABEL),
                                 built_apps=built)
        else:
            wifi_up = label in (WIFI_UP_LABEL, NTPD_Q_LABEL)
            rows = _scenario_checks(_with_wifi_stack(cap) if wifi_up else cap, apps,
                                    radio_up=wifi_up or boots_wifi(profile))
        if label == "S1 boot" and boots_wifi(profile):
            rows += _wifi_rows(cap, apps)
        if label == "S1 boot":
            rows += _target_rows(cap, apps)
        for resource, need, have, contributors in rows:
            if have is COST_UNKNOWN:
                ack = _acknowledgement(cap, profile["name"], label, resource)
                if ack is not None:
                    used.add(id(ack))
                    out(f"    {resource:<40} ⚠ {contributors} in {label} "
                        f"(known, tracked by {ack['tracked_by']})")
                    out(f"      reason: {ack['reason']}")
                    out(f"      measured: {ack['measured']}")
                    continue
                scenario_failed = True
                out(f"    {resource:<40} ✗ {contributors} in {label}")
                continue
            if have is CODE_IN_DATA_POOL:
                out(f"    {resource:<40} need {need:>7} B   none on this cpu: code is in the data pool (PSRAM)")
                continue
            if have is NOT_MEASURED_YET:
                out(f"    {resource:<40} need {need:>7} B   not measured yet — the board run records it")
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
                out("      does not fit — " + ("`ntpd -q` cannot load there: the clock stays unset"
                                    if label == NTPD_Q_LABEL else "the launcher will hand off"))
        elif not gating:
            out("      fits")
    for ack in cap.get("known_shortfalls") or []:
        if ack["profile"] == profile["name"] and id(ack) not in used:
            out(f"  RAM budget notice: the known shortfall '{ack['row']}' of "
                f"'{ack['profile']}' (tracked by {ack['tracked_by']}) no longer applies — "
                f"remove it from ram_budget.yaml known_shortfalls")
    return failures


EXEC_POOL_H = "kernel/duneos_loader/include/duneos/exec_pool.h"
EXEC_ALIGN = 4
EXEC_MAX_EXTENTS = 32


def exec_pool_constant(name: str, root: Path | None = None) -> int:
    """A constant of exec_pool.h, read from the header the C allocator is built from."""
    text = (Path(root or DUNEOS_ROOT) / EXEC_POOL_H).read_text(encoding="utf-8")
    match = re.search(rf"#define\s+{name}\s+(\d+)u?\b", text)
    if match is None:
        raise ValueError(f"{EXEC_POOL_H}: no {name}")
    return int(match.group(1))


class ExecPool:
    """kernel/duneos_loader/src/exec_pool.c for a pool of one range, rule for rule. Where
    an app lands decides whether a bigger one can load later, and the sum of the apps' code
    cannot see that: BENCH-FIX-01 found a CardPuter with exec to spare that refused Settings
    because two daemons cut the free space in two. `zoned` is the loader's rule (an app of
    DUNEOS_EXEC_POOL_TOP_MAX bytes or less goes to the high end); off, it is the best fit
    from the low end the loader used before. tests/host/test_exec_replay.c runs the shipped
    C on the same trace and test_rambudget.py checks both give the same offsets."""

    def __init__(self, size: int, zoned: bool = True, top: int | None = None, overflow: int = 0):
        self.size = size & ~(EXEC_ALIGN - 1)
        # EXEC-OVERFLOW-S3: a load no extent serves takes one range of the heap sized to it, held
        # until its block is freed, at most `overflow` bytes in all and two ranges. Offsets past
        # the pool's end name those ranges. `ov_peak` is what the heap lent at the most.
        self.overflow, self.ov, self.ov_held, self.ov_peak, self.ov_next = overflow, {}, 0, 0, self.size
        self.zoned = zoned
        self.top = exec_pool_constant("DUNEOS_EXEC_POOL_TOP_MAX") if top is None else top
        self.free_list = [[0, self.size]] if self.size else []
        self.live = 0

    @staticmethod
    def _round(n: int) -> int:
        return (n + EXEC_ALIGN - 1) & ~(EXEC_ALIGN - 1)

    def _alloc_low(self, length: int) -> int | None:
        if length > self.size or self.live + 1 >= EXEC_MAX_EXTENTS:
            return None
        best = None
        for i, (_off, n) in enumerate(self.free_list):
            if n >= length and (best is None or n < self.free_list[best][1]):
                best = i
        if best is None:
            return None
        off = self.free_list[best][0]
        self.free_list[best][0] += length
        self.free_list[best][1] -= length
        if self.free_list[best][1] == 0:
            del self.free_list[best]
        self.live += 1
        return off

    def _alloc_top(self, length: int) -> int | None:
        if self.live + 1 >= EXEC_MAX_EXTENTS:
            return None
        at = None
        for i, (_off, n) in enumerate(self.free_list):
            if n >= length:
                at = i
        if at is None:
            return None
        off = self.free_list[at][0] + self.free_list[at][1] - length
        self.free_list[at][1] -= length
        if self.free_list[at][1] == 0:
            del self.free_list[at]
        self.live += 1
        return off

    def alloc(self, length: int) -> int | None:
        length = self._round(length)
        if self.zoned and length <= self.top:
            off = self._alloc_top(length)
            if off is not None:
                return off
        off = self._alloc_low(length)
        if off is None and self.overflow and len(self.ov) < 2 and length <= self.overflow - self.ov_held:
            off = self.ov_next
            self.ov_next += EXEC_ALIGN * 1024
            self.ov[off] = length
            self.ov_held += length
            self.ov_peak = max(self.ov_peak, self.ov_held)
        return off

    def overflow_room(self) -> int:
        return 0 if len(self.ov) >= 2 else self.overflow - self.ov_held

    def release(self, off: int, length: int) -> None:
        length = self._round(length)
        if off in self.ov:
            self.ov_held -= self.ov.pop(off)
            return
        at = 0
        while at < len(self.free_list) and self.free_list[at][0] < off:
            at += 1
        prev = self.free_list[at - 1] if at > 0 else None
        nxt = self.free_list[at] if at < len(self.free_list) else None
        joins_prev = prev is not None and prev[0] + prev[1] == off
        joins_next = nxt is not None and off + length == nxt[0]
        if joins_prev and joins_next:
            prev[1] += length + nxt[1]
            del self.free_list[at]
        elif joins_prev:
            prev[1] += length
        elif joins_next:
            nxt[0] = off
            nxt[1] += length
        else:
            self.free_list.insert(at, [off, length])
        if self.live > 0:
            self.live -= 1

    def largest(self) -> int:
        return max((n for _o, n in self.free_list), default=0)


EXEC_BOOT = [("load", n) for n in ("kb_iomatrix", "usb_shell", "syslogd", "splash", "networking")] + [
    ("unload", "splash"), ("unload", "networking"), ("load", "launcher")]

# Settings starts hostapd and the wifi app starts wpa_supplicant; the app that started a daemon
# leaves it resident. Going to another app is: the one on screen leaves, the next loads.
_TO_SETTINGS = [("unload", "launcher"), ("load", "settings")]
_SETTINGS_HOME = [("unload", "settings"), ("load", "launcher")]
_TO_WIFI = [("unload", "launcher"), ("load", "wifi")]
_WIFI_HOME = [("unload", "wifi"), ("load", "launcher")]

_SEQ_A = _TO_SETTINGS + [("load", "hostapd")] + _SETTINGS_HOME + _TO_SETTINGS
_SEQ_B = _TO_WIFI + [("load", "wpa_supplicant")] + _WIFI_HOME + _TO_SETTINGS + _SETTINGS_HOME

EXEC_SEQUENCES = {
    "a": _SEQ_A,
    "b": _SEQ_B,
    "c": _SEQ_A + [("unload", "settings"), ("load", "wifi"), ("unload", "hostapd"),
                   ("load", "wpa_supplicant"), ("unload", "wifi"), ("load", "settings"),
                   ("unload", "settings"), ("load", "launcher")],
    "d": _SEQ_B + _TO_SETTINGS + [("unload", "wpa_supplicant"), ("load", "hostapd")]
         + _SETTINGS_HOME + _TO_WIFI + _WIFI_HOME,
}

# What the bench did: both daemons resident, Settings asked back.
EXEC_BENCH = (_TO_SETTINGS + [("load", "hostapd"), ("unload", "settings"), ("load", "wifi"),
                              ("load", "wpa_supplicant"), ("unload", "wifi"), ("load", "settings")])


def init_sequence(profile: dict) -> list[tuple[str, bool]]:
    """The init_flash apps in boot order, with whether each stays resident."""
    out = []
    for entry in profile.get("init_flash", []):
        stem = Path(entry.get("path", "")).name
        stem = stem[:-4] if stem.endswith(".dap") else stem
        out.append((stem, entry.get("restart", "no") not in ("no", False)))
    return out


def profile_boot(profile: dict, sizes: dict[str, int]) -> list[tuple[str, str]]:
    """The loads and unloads of the profile's own boot, in its init order: every service,
    then the ones that leave (splash, networking), then the launcher that waited for them."""
    boot = [("load", n) for n, _stays in init_sequence(profile)
            if n != "launcher" and n in sizes]
    boot += [("unload", n) for n, stays in init_sequence(profile) if not stays and n in sizes]
    boot.append(("load", "launcher"))
    return boot


def _overflow_bound(cap: dict) -> int:
    """What the replayed pool may lend from the heap: the ESP32-S3's overflow (the plain ESP32's
    word-store path keeps its own rule in `_exec_place`)."""
    return int(cap.get("exec_overflow_max") or 0) if _lends_heap(cap) else 0


def daemon_placement(profile: dict, cap: dict, sizes: dict[str, int], daemon: str,
                     foreground: list[str], peaks: list[int] | None = None):
    """The exec placement row of a daemon stage: boot as the profile boots, then for each
    foreground app that is not the launcher: the launcher leaves, the app loads, starts the
    daemon, leaves, the launcher returns, then asks for the app again. The row is the
    largest extent that load finds against the app's code, or the app that finds none. On a
    board with an exec overflow a load no extent serves takes a range of the heap instead
    (the row says so, and `peaks` collects what the heap lent at the most, which the stage
    charges to its internal free and its floor)."""
    pool_size = cap.get("exec_pool")
    if pool_size is None or daemon not in sizes:
        return None
    boot = profile_boot(profile, sizes)
    bound = _overflow_bound(cap)
    worst = None
    for fg in foreground:
        if fg == "launcher" or fg not in sizes:
            continue
        ops = boot + [("unload", "launcher"), ("load", fg), ("load", daemon), ("unload", fg),
                      ("load", "launcher"), ("unload", "launcher")]
        pool = ExecPool(pool_size, overflow=bound)
        refused = exec_replay(pool, sizes, ops)
        lent = pool.ov_peak
        room = 0
        if refused is None:
            room = pool.largest()
            if room < sizes[fg]:
                probe = pool.alloc(sizes[fg])
                if probe is None:
                    refused = ("load", fg)
                else:
                    lent = max(lent, pool.ov_peak)
                    room = max(room, pool.overflow_room() + ExecPool._round(sizes[fg]))
        if peaks is not None:
            peaks.append(lent)
        if refused is not None:
            lost = refused[1]
            return (f"exec placement of {lost} beside {daemon}", sizes[lost], pool.largest(),
                    f"{lost} finds no extent whole while {fg} is asked back with {daemon} "
                    f"resident: largest {pool.largest()} B"
                    + (f", overflow bound {bound} B exhausted" if bound else ""))
        via = f" (an overflow range of the heap held {lent} B at the most)" if lent else ""
        if worst is None or room - sizes[fg] < worst[2] - worst[1]:
            worst = (f"exec placement of {fg} beside {daemon}", sizes[fg], room,
                     f"the largest extent when {fg} is asked back{via}")
    return worst


def _daemon_rows(profile: dict, cap: dict, apps: list[AppRam], label: str,
                 sizes: dict[str, int], built: dict[str, AppRam], foreground: list[str]):
    daemon = next(d for d in NETWORK_DAEMONS if f" {d} " in label)
    rows = list(_scenario_checks(cap, apps))
    peaks: list[int] = []
    placement = daemon_placement(profile, cap, sizes, daemon, foreground, peaks)
    if placement is not None and not cap.get("exec_in_data_pool"):
        rows.append(placement)
    if daemon == "hostapd" and not cap.get("exec_in_data_pool"):
        rows += sequence_rows(profile, cap, sizes, peaks)
    rows += _network_rows(profile, cap, apps, modes=[NETWORK_DAEMONS[daemon]],
                          unmeasured_ok=True, handoff=True, built_apps=built,
                          placement_overflow=max(peaks, default=0))
    return rows


def sequence_rows(profile: dict, cap: dict, sizes: dict[str, int], peaks: list[int] | None = None):
    """The access-point and Wi-Fi sequences (a) to (d) of the spec, the profile's own boot
    included, replayed through the pool. A load that finds no extent is a row of its own; when every sequence
    passes, one row names the tightest load. A sequence needing an app that is not built is
    left out."""
    pool_size = cap.get("exec_pool")
    if pool_size is None:
        return []
    rows, tightest = [], None
    for key, ops in EXEC_SEQUENCES.items():
        steps = profile_boot(profile, sizes) + ops
        if not all(n in sizes for _op, n in steps):
            continue
        bound = _overflow_bound(cap)
        pool = ExecPool(pool_size, overflow=bound)
        placed: dict[str, int] = {}
        for op, name in steps:
            if op == "unload":
                pool.release(placed.pop(name), sizes[name])
                continue
            before = pool.largest()
            room = before
            if before < sizes[name]:
                room = max(before, pool.overflow_room())
            off = pool.alloc(sizes[name])
            if off is None:
                rows.append((f"exec placement, sequence {key}", sizes[name], before,
                             f"{name} finds no extent whole: largest {before} B"
                             + (f", overflow bound {bound} B exhausted" if bound else "")))
                break
            placed[name] = off
            via = off >= pool.size
            if tightest is None or room - sizes[name] < tightest[2] - tightest[1]:
                tightest = (f"exec placement, sequences a-d (tightest: {name})", sizes[name],
                            room, "the largest extent when it loads"
                            + (" (an overflow range of the heap)" if via else ""))
        if peaks is not None:
            peaks.append(pool.ov_peak)
    if not rows and tightest is not None:
        rows.append(tightest)
    return rows


def exec_replay(pool: ExecPool, sizes: dict[str, int], ops: list[tuple[str, str]],
                trace: list | None = None) -> tuple[str, str] | None:
    """Runs `ops` against `pool`: the first load that finds no extent, as (op, app), or
    None. Each step is appended to `trace` as (op, app, size, offset)."""
    placed: dict[str, int] = {}
    for op, name in ops:
        size = sizes[name]
        if op == "load":
            off = pool.alloc(size)
            if off is None:
                return (op, name)
            placed[name] = off
        else:
            off = placed.pop(name)
            pool.release(off, size)
        if trace is not None:
            trace.append((op, name, size, off))
    return None


def exec_placement_refusals(size: int, sizes: dict[str, int], names: list[str] | None = None,
                            zoned: bool = True) -> list[str]:
    """The sequences of the access-point and Wi-Fi paths that find no extent, as a line
    each, boot order included. A sequence that needs an app not in `sizes` is skipped."""
    out = []
    for key, ops in list(EXEC_SEQUENCES.items()) + [("bench", EXEC_BENCH)]:
        steps = EXEC_BOOT + ops
        if not all(n in sizes for _op, n in steps):
            continue
        refused = exec_replay(ExecPool(size, zoned), sizes, steps)
        if refused is not None:
            out.append(f"sequence {key}: {refused[1]} finds no extent")
    return out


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
    exclusive = not cap.get("psram")
    for _, names, _ in scenarios(profile, exclusive=exclusive):
        needed += [n for n in names if n not in needed]
    built, unbuilt = {}, []
    for name in needed:
        elf = locate(name)
        if elf is None:
            if name not in services(profile) and not _ships(profile, (name,)) and name == "hostapd":
                continue
            unbuilt.append(name)
            continue
        built[name] = read_app(name, Path(elf).read_bytes(), rela_buffer)
    if exclusive:
        replayed = {n for _op, n in EXEC_BOOT + [o for ops in EXEC_SEQUENCES.values() for o in ops]}
        for name in sorted(replayed - set(built)):
            elf = locate(name)
            if elf:
                built[name] = read_app(name, Path(elf).read_bytes(), rela_buffer)
    if ships_sh(profile):
        for name in s4_candidates(profile, is_bin):
            elf = name not in built and locate(name)
            if elf:
                built[name] = read_app(name, Path(elf).read_bytes(), rela_buffer)
    return check_scenarios(profile, _with_built_exec_margin(cap, locate), built, unbuilt, out,
                           sizes={n: a.exec for n, a in built.items()}, is_bin=is_bin)
