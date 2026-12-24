"""MEM-01 D7 — the RAM gate of `dbt system size`.

Every ELF and capacity file is built under tmp_path; entry is through the dbt
modules with tools/ on sys.path (`dbt.cli.main`), never `tools/dbt.py`
(CLAUDE.md, LEG-38).
"""

import json
import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, rambudget, system  # noqa: E402


def _index_text(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode("utf-8")

SHT_PROGBITS, SHT_SYMTAB, SHT_STRTAB, SHT_NOBITS = 1, 2, 3, 8
ALLOC = 2

CARDPUTER_CAPACITY = """\
exec_pool: {value: 65536, source: test, date: 2026-12-15}
arena: {value: 65536, source: test, date: 2026-12-15}
captured_pool: {value: 8192, source: test, date: 2026-12-15}
psram: {value: 0, source: test, date: 2026-12-15}
internal_free_at_kernel_ready: {value: 105256, source: test, date: 2026-12-15}
internal_largest_at_kernel_ready: {value: 31744, source: test, date: 2026-12-15}
margins: {internal: 8192, arena: 8192, exec: 4096}
"""


def make_elf(sections, manifest=None):
    """A little-endian ELF32 relocatable with `sections` = [(name, type, flags,
    size)]; NOBITS take no file bytes. A symtab links to the `.strtab` entry."""
    entries = [("", 0, 0, b"", 0)]
    for name, typ, flags, size in sections:
        entries.append((name, typ, flags, b"" if typ == SHT_NOBITS else bytes(size), size))
    if manifest is not None:
        raw = json.dumps(manifest).encode() + b"\0"
        entries.append((".duneos_manifest", SHT_PROGBITS, 0, raw, len(raw)))

    shstr = bytearray(b"\0")
    name_off = [0]
    for entry in entries[1:] + [(".shstrtab",)]:
        name_off.append(len(shstr))
        shstr += entry[0].encode() + b"\0"
    entries.append((".shstrtab", SHT_STRTAB, 0, bytes(shstr), len(shstr)))

    blob = bytearray(52)
    offsets = []
    for entry in entries:
        offsets.append(len(blob))
        blob += entry[3]
    shoff = len(blob)
    strtab_idx = next((i for i, e in enumerate(entries) if e[0] == ".strtab"), 0)
    for i, (_name, typ, flags, _data, size) in enumerate(entries):
        link = strtab_idx if typ == SHT_SYMTAB else 0
        blob += struct.pack("<IIIIIIIIII", name_off[i], typ, flags, 0,
                            offsets[i], size, link, 0, 1, 0)
    ident = b"\x7fELF" + bytes([1, 1, 1]) + bytes(9)
    blob[:52] = ident + struct.pack("<HHIIIIIHHHHHH", 1, 94, 1, 0, 0, shoff, 0,
                                    52, 0, 0, 40, len(entries), len(entries) - 1)
    return bytes(blob)


def app_elf(text=1000, rodata=200, bss=300, symtab=400, strtab=300, heap=0,
            stack=4096, extra=()):
    sections = [(".text", SHT_PROGBITS, ALLOC | 4, text),
                (".rodata", SHT_PROGBITS, ALLOC, rodata),
                (".bss", SHT_NOBITS, ALLOC, bss),
                (".symtab", SHT_SYMTAB, 0, symtab),
                (".strtab", SHT_STRTAB, 0, strtab)]
    return make_elf(sections + list(extra),
                    {"name": "x", "heap_size": heap, "stack_size": stack})


def write_board(root: Path, capacity=CARDPUTER_CAPACITY, board="b"):
    d = root / "boards" / board
    d.mkdir(parents=True)
    (d / "ram_budget.yaml").write_text(capacity, encoding="utf-8")


def profile(services, apps_flash=()):
    return {"name": "p", "board": "b",
            "init_flash": [{"path": f"/bin/{n}.dap", "restart": "always"} for n in services],
            "apps_flash": list(apps_flash)}


def run(tmp_path, prof, elfs, **kw):
    lines = []
    root = tmp_path / "root"
    if not (root / "boards").exists():
        write_board(root)
    files = {}
    for name, blob in elfs.items():
        path = tmp_path / f"{name}.elf"
        path.write_bytes(blob)
        files[name] = path
    rc = rambudget.check_profile(prof, root=root, locate=files.get, out=lines.append, **kw)
    return rc, "\n".join(lines)


# --- the model --------------------------------------------------------------

def test_the_footprint_is_read_from_section_headers():
    app = rambudget.read_app("x", app_elf(text=1001, rodata=10, bss=5, symtab=400,
                                          strtab=300, heap=8192, stack=5728))
    assert app.exec == 1004
    assert app.data == 12 + 8
    assert (app.heap, app.stack) == (8192, 5728)
    assert app.transient_blocks["symtab"] == 400
    assert app.transient_blocks["strtab"] == 301
    assert app.transient_blocks["relocation chunk"] == rambudget.RELA_CHUNK_BYTES


def test_the_transient_peak_is_the_larger_of_the_manifest_and_symbol_phases():
    app = rambudget.read_app("x", app_elf(symtab=4000, strtab=3000))
    blocks = app.transient_blocks
    tables = blocks["section headers"] + blocks["section names"]
    assert app.transient == tables + 4000 + 3001 + rambudget.RELA_CHUNK_BYTES

    small = rambudget.read_app("x", app_elf(symtab=40, strtab=30))
    phase = small.manifest_raw + 1 + rambudget.MANIFEST_TREE_BYTES
    assert small.transient == (small.transient_blocks["section headers"]
                               + small.transient_blocks["section names"] + phase)
    assert phase > 40 + 31 + rambudget.RELA_CHUNK_BYTES


def test_a_manifest_without_stack_takes_the_supervisor_default():
    assert rambudget.read_app("x", app_elf(stack=0)).stack == rambudget.DEFAULT_STACK


def test_services_are_the_resident_init_entries():
    prof = {"init_flash": [{"path": "/bin/splash.dap", "restart": "no"},
                           {"path": "/bin/launcher.dap", "restart": "always", "after": "splash"},
                           {"path": "/bin/syslogd.dap"}]}
    assert rambudget.services(prof) == ["launcher"]


def test_an_unquoted_restart_no_parses_as_false_and_is_not_resident():
    import yaml
    prof = yaml.safe_load("init_flash:\n- path: /bin/splash.dap\n  restart: no\n"
                          "- path: /bin/launcher.dap\n  restart: always\n")
    assert prof["init_flash"][0]["restart"] is False
    assert rambudget.services(prof) == ["launcher"]


# --- AC9 (a)-(e) ------------------------------------------------------------

def test_a_fitting_profile_passes_and_prints_each_headroom(tmp_path):
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    assert rc == 0
    assert "S1 boot" in out
    for resource in ("exec pool", "internal RAM + arena", "largest block, arena",
                     "largest block, heap"):
        assert resource in out
    assert out.count("headroom") == 4


def test_an_oversum_names_the_resource_scenario_and_shortfall(tmp_path):
    big = {n: app_elf(heap=60000) for n in "abc"}
    rc, out = run(tmp_path, profile(list(big)), big)
    assert rc >= 1
    assert "internal RAM + arena" in out
    assert "short by" in out and "S1 boot" in out
    assert "largest contributors" in out


def test_one_heap_block_over_the_largest_free_block_fails(tmp_path):
    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf(symtab=30000)})
    assert rc >= 1
    assert "largest block, heap" in out and "a symtab 30000 B" in out
    assert "✗ short by" in out
    assert "internal RAM + arena" in out and "headroom" in out


def test_one_arena_block_over_the_arena_fails(tmp_path):
    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf(heap=55000)})
    assert rc >= 1
    assert "largest block, arena" in out and "a heap pool 55000 B" in out


def test_an_unbuilt_service_fails_the_gate(tmp_path):
    rc, out = run(tmp_path, profile(["a", "ghost"]), {"a": app_elf()})
    assert rc >= 1
    assert "ghost: unbuilt" in out


def test_an_unmeasured_figure_prints_not_measured(tmp_path):
    capacity = CARDPUTER_CAPACITY.replace(
        "internal_free_at_kernel_ready: {value: 105256,",
        "internal_free_at_kernel_ready: {value: null,")
    write_board(tmp_path / "root", capacity)
    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf()})
    assert rc == 0
    assert "not measured" in out


def test_a_board_without_a_capacity_file_passes(tmp_path):
    (tmp_path / "root" / "boards").mkdir(parents=True)
    rc, out = run(tmp_path, profile(["a"]), {})
    assert rc == 0
    assert "RAM budget: board not measured" in out


# --- AC9 (f): the gate that would have stopped ICONS-02 ----------------------

def launcher_elf():
    """The c7a27f7 launcher: sizes from the 2026-12-15 campaign."""
    return app_elf(text=21848, rodata=3514, bss=11948, symtab=5120, strtab=4071,
                   heap=8192, stack=5728)


def test_the_icons_02_launcher_fails_with_a_whole_section_buffer(tmp_path):
    rc, out = run(tmp_path, profile(["launcher"]), {"launcher": launcher_elf()},
                  rela_buffer=33000)
    assert rc >= 1
    assert "launcher relocation buffer 33000 B" in out


def test_the_same_launcher_fits_with_the_bounded_chunk(tmp_path):
    rc, out = run(tmp_path, profile(["launcher"]), {"launcher": launcher_elf()})
    assert rc == 0
    assert "✗" not in out


# --- iconcache scenarios ------------------------------------------------------

def test_the_background_scenario_is_reported_and_does_not_gate(tmp_path):
    elfs = {"launcher": launcher_elf(),
            "usb_shell": app_elf(stack=20480, text=9000),
            "big": app_elf(heap=48000),
            "iconcache": app_elf(heap=26624, stack=10240, text=9000)}
    prof = profile(["launcher", "usb_shell", "big"], apps_flash=["iconcache"])
    rc, out = run(tmp_path, prof, elfs)
    assert "S2a background" in out and "S2b handoff" in out
    assert "the launcher will hand off" in out
    assert rc == 0


def test_a_handoff_that_does_not_fit_gates(tmp_path):
    elfs = {"launcher": launcher_elf(), "iconcache": app_elf(heap=200000, stack=10240)}
    prof = profile(["launcher"], apps_flash=["iconcache"])
    rc, out = run(tmp_path, prof, elfs)
    assert rc >= 1
    assert "S2b handoff" in out


def test_a_psram_board_counts_heap_pools_against_internal_ram(tmp_path):
    capacity = CARDPUTER_CAPACITY.replace("psram: {value: 0,", "psram: {value: 8388608,")
    write_board(tmp_path / "root", capacity)
    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf(heap=8192, rodata=90000)})
    assert rc == 0
    assert "heap pools + stacks + load transient" in out

    many = [f"s{i}" for i in range(14)]
    rc, out = run(tmp_path, profile(many),
                  {n: app_elf(heap=rambudget.pool_external_min()) for n in many})
    assert rc == 1
    assert "✗ short by" in out
    assert "internal RAM (heap pools + stacks + load transient)" in out


def test_a_pool_above_the_external_threshold_is_not_charged_to_internal_ram(tmp_path):
    threshold = rambudget.pool_external_min()
    header = (REPO_ROOT / "kernel/duneos_kernel/include/duneos/app_heap.h").read_text()
    assert f"#define DUNEOS_POOL_EXTERNAL_MIN {threshold}u" in header
    capacity = CARDPUTER_CAPACITY.replace("psram: {value: 0,", "psram: {value: 8388608,")
    write_board(tmp_path / "root", capacity)

    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf(heap=60000, rodata=90000)})
    assert rc == 0
    assert "a heap pool 60000 B" not in out
    assert "PSRAM (heap pools above the internal threshold)" in out

    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf(heap=threshold)})
    assert "PSRAM (heap pools" not in out        # at the threshold the pool is internal

    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf(heap=8388608 + 1)})
    assert rc == 1                               # PSRAM is a resource too
    assert "PSRAM (heap pools above the internal threshold)" in out


def test_the_wifi_floor_does_not_charge_a_psram_pool(tmp_path):
    base = (CARDPUTER_CAPACITY.replace("psram: {value: 0,", "psram: {value: 8388608,")
            + "wifi_baseline: {internal_free: 184259, internal_largest: 110592, apps: []}\n")
    write_board(tmp_path / "root", base)
    prof = wifi_boot_profile(["launcher"])

    def floor(heap):
        _, out = run(tmp_path, prof, {"launcher": app_elf(heap=heap),
                                      "wpa_supplicant": app_elf()})
        return [ln for ln in out.splitlines() if "WiFi floor: internal free" in ln]

    assert floor(548864) and floor(548864) == floor(0)
    assert floor(6144) != floor(0)


def test_elfs_built_for_another_board_are_refused(tmp_path):
    write_board(tmp_path / "root")
    (tmp_path / "root" / ".duneos_board").write_text("other\n", encoding="utf-8")
    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf()})
    assert rc == 1
    assert "built ELFs are for 'other'" in out

    (tmp_path / "root" / ".duneos_board").write_text("b\n", encoding="utf-8")
    rc, _ = run(tmp_path, profile(["a"]), {"a": app_elf()})
    assert rc == 0


# --- through the CLI ----------------------------------------------------------

def test_system_size_exits_non_zero_when_the_ram_does_not_fit(tmp_path, monkeypatch, capsys):
    write_board(tmp_path / "root")
    elf = tmp_path / "a.elf"
    elf.write_bytes(app_elf(heap=200000))
    prof = profile(["a"])
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", prof))
    monkeypatch.setattr(system, "compute_image_sizes", lambda p: {
        "kernel_size": 0, "kernel_max": 0, "per_app_flash": [], "per_app_sd": [],
        "sd_total": 0, "flash_max": 0, "flash_total": 0})
    monkeypatch.setattr(system, "check_profile_sysbin", lambda p: 0)
    monkeypatch.setattr(rambudget, "DUNEOS_ROOT", tmp_path / "root")
    monkeypatch.setattr(rambudget, "locate_elf", lambda name: elf)

    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "size", "--profile", "p"])
    assert exc.value.code == 1
    assert "short by" in capsys.readouterr().out


# --- the WiFi floor (MEM-01 board run 1, finding 4) ---------------------------

WIFI_BASELINE = """\
wifi_baseline:
  internal_free: 60000
  internal_largest: null
  apps: [a, b]
"""


def wifi_boot_profile(services, **kw):
    """Case (a): wpa_supplicant is one of the boot services."""
    return profile(list(services) + ["wpa_supplicant"], **kw)


def wifi_later_profile(services, **kw):
    """Case (b): wpa_supplicant ships but is started from the wifi app."""
    prof = profile(services, **kw)
    prof["apps_flash"] = list(prof["apps_flash"]) + ["wpa_supplicant"]
    return prof


def wifi_elfs(names):
    return {n: app_elf() for n in list(names) + ["wpa_supplicant"]}


def test_the_measured_boot_set_reports_its_margin_over_the_wifi_floor(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + STA_ESTIMATE + WIFI_BASELINE.replace(
        "[a, b]", "[a, b, wpa_supplicant]"))
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b"]), wifi_elfs("ab"))
    assert rc == 0
    line = next(l for l in out.splitlines() if "WiFi floor: internal free" in l)
    assert f"headroom {60000 - rambudget.WIFI_MIN_FREE_INTERNAL} B" in line
    assert "WiFi floor: internal largest" in out and "not measured" in out


def test_an_added_boot_service_that_pushes_free_under_the_wifi_floor_fails(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_BASELINE)
    elfs = {n: app_elf(heap=8192, stack=4096) for n in "abc"}
    elfs["wpa_supplicant"] = app_elf()
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b", "c"]), elfs)
    assert rc >= 1
    assert "✗ short by" in out
    assert "WiFi floor: internal free" in out and "c 14" in out


def test_a_profile_without_a_wifi_boot_service_has_no_wifi_floor_row(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + STA_ESTIMATE + WIFI_BASELINE)
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    assert rc == 0 and "WiFi floor" not in out
    rc, out = run(tmp_path, wifi_later_profile(["a", "b"]), wifi_elfs("ab"))
    assert rc == 0 and "WiFi floor" not in out


def test_an_unmeasured_wifi_baseline_prints_not_measured(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + STA_ESTIMATE)
    rc, out = run(tmp_path, wifi_boot_profile(["a"]), wifi_elfs("a"))
    assert rc == 0
    assert "WiFi floor: internal free" in out and "not measured" in out


def test_a_measured_boot_under_the_wifi_floor_fails_by_the_exact_shortfall(tmp_path):
    under = rambudget.WIFI_MIN_FREE_INTERNAL - 252
    below = WIFI_BASELINE.replace("60000", str(under)).replace("[a, b]", "[a, b, wpa_supplicant]")
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + below)
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b"]), wifi_elfs("ab"))
    assert rc >= 1
    assert "short by 252 B" in out


TARGET_FLOOR = """\
network:
  modes:
    sta:
      internal_bytes: {value: 41100, source: estimate, date: 2026-12-16, basis: test}
      internal_largest_after: {value: 20000, source: measured, date: 2026-12-16, commit: "5937e080"}
  floor:
    idle_free_min: {value: 50000, source: computed, date: 2026-12-20, commit: "5937e080"}
    sta_free_min: {value: 10000, source: computed, date: 2026-12-20, commit: "5937e080"}
    sta_largest_min: {value: 16384, source: computed, date: 2026-12-20, commit: "5937e080"}
"""


def test_the_network_floor_targets_gate_the_measured_boot(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + TARGET_FLOOR + WIFI_BASELINE)
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    assert rc == 0
    assert "Target: idle internal free" in out and "Target: station internal free" in out
    assert "Target: station internal largest" in out and "✗" not in out


def test_a_station_target_over_an_estimated_cost_is_marked_an_estimate(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + TARGET_FLOOR + WIFI_BASELINE)
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    assert "Target: station internal free (estimate)" in out
    assert "Target: station internal largest (estimate)" not in out
    measured = TARGET_FLOOR.replace("41100, source: estimate, date: 2026-12-16, basis: test",
                                    '41100, source: measured, date: 2026-12-16, commit: "5937e080"')
    (tmp_path / "root" / "boards" / "b" / "ram_budget.yaml").write_text(
        CARDPUTER_CAPACITY + measured + WIFI_BASELINE, encoding="utf-8")
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    assert "Target: station internal free (estimate)" not in out


def test_a_boot_under_the_idle_target_fails_by_the_exact_shortfall(tmp_path):
    below = WIFI_BASELINE.replace("60000", "49748")
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + TARGET_FLOOR + below)
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    assert rc >= 1
    line = next(l for l in out.splitlines() if "Target: idle internal free" in l)
    assert "short by 252 B" in line


def test_an_unmeasured_boot_reads_not_measured_against_the_targets(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + TARGET_FLOOR)
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    line = next(l for l in out.splitlines() if "Target: idle internal free" in l)
    assert "not measured" in line or "headroom" in line


STA_ESTIMATE = """\
network:
  modes:
    sta:
      internal_bytes: {value: 41100, source: estimate, date: 2026-12-16, basis: test}
"""

WIFI_STACK = """\
network:
  modes:
    sta:
      internal_bytes: {value: %d, source: measured, date: 2026-12-16, commit: abc1234}
      internal_largest_after: {value: %s, source: measured, date: 2026-12-16, commit: abc1234}
"""


def test_the_launcher_beside_a_running_wifi_stack_is_its_own_scenario(tmp_path):
    names = ["a", "launcher"]
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + STA_ESTIMATE)
    rc, out = run(tmp_path, wifi_later_profile(names), wifi_elfs(names))
    assert rc == 0
    assert "S3 WiFi up" in out and "not measured" in out.split("S3 WiFi up")[1]


def test_a_wifi_stack_that_leaves_no_room_for_the_launcher_fails(tmp_path):
    names = ["a", "launcher"]
    big = WIFI_STACK % (90000, "9000")
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + big)
    rc, out = run(tmp_path, wifi_later_profile(names), wifi_elfs(names))
    assert rc >= 1
    assert "short by" in out.split("S3 WiFi up")[1]


def test_a_measured_wifi_stack_that_leaves_room_passes(tmp_path):
    names = ["a", "launcher"]
    small = WIFI_STACK % (20000, "20000")
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + small)
    rc, out = run(tmp_path, wifi_later_profile(names), wifi_elfs(names))
    assert rc == 0
    assert "short by" not in out


def test_a_profile_that_ships_no_wifi_has_no_wifi_up_scenario(tmp_path):
    rc, out = run(tmp_path, profile(["a", "launcher"]), {n: app_elf() for n in ["a", "launcher"]})
    assert rc == 0 and "S3 WiFi up" not in out


def test_the_floor_is_checked_against_free_before_the_wifi_stack_not_after(tmp_path):
    # duneos_wifi_init() reads free memory before it builds the stack; a wifi_stack cost
    # larger than the margin over the floor must not turn the S1 floor row red.
    both = (CARDPUTER_CAPACITY
            + WIFI_BASELINE.replace("[a, b]", "[a, b, wpa_supplicant]")
            + WIFI_STACK % (41100, "29696"))
    write_board(tmp_path / "root", both)
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b"]), wifi_elfs("ab"))
    line = next(l for l in out.splitlines() if "WiFi floor: internal free" in l)
    assert f"of   60000 B  headroom {60000 - rambudget.WIFI_MIN_FREE_INTERNAL} B" in line
    assert "✗" not in line


def test_an_app_measured_in_the_baseline_but_absent_earns_no_credit(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_BASELINE.replace(
        "[a, b]", "[a, b, c, wpa_supplicant]"))
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b"]), wifi_elfs("ab"))
    line = next(l for l in out.splitlines() if "WiFi floor: internal free" in l)
    assert "of   60000 B" in line


SHORTFALL = """\
known_shortfalls:
  - profile: %s
    row: "S3 WiFi up"
    reason: "WiFi init is refused while the launcher is resident"
    tracked_by: SHELL-SPAWN-01
    measured: "42012 free, 31744 largest"
  - profile: %s
    row: "NET network"
    reason: "the station stack leaves no room beside the launcher"
    tracked_by: SHELL-SPAWN-01
    measured: "42012 free, 31744 largest"
"""


def _s3_short(tmp_path, shortfall, big=90000, largest="9000"):
    names = ["a", "launcher"]
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_STACK % (big, largest) + shortfall)
    return run(tmp_path, wifi_later_profile(names), wifi_elfs(names))


def test_an_acknowledged_shortfall_warns_with_its_reason_and_passes(tmp_path):
    rc, out = _s3_short(tmp_path, SHORTFALL % ("p", "p"))
    assert rc == 0, out
    assert "⚠ short by" in out and "✗ short by" not in out
    assert "SHELL-SPAWN-01" in out and "42012 free, 31744 largest" in out
    assert "no longer applies" not in out


def test_an_unacknowledged_shortfall_still_fails(tmp_path):
    rc, out = _s3_short(tmp_path, SHORTFALL % ("another-profile", "another-profile"))
    assert rc >= 1
    assert "✗ short by" in out and "⚠" not in out


def test_an_acknowledgement_whose_row_now_passes_asks_to_be_removed(tmp_path):
    rc, out = _s3_short(tmp_path, SHORTFALL % ("p", "p"), big=1000, largest="31744")
    assert rc == 0
    assert "no longer applies" in out and "SHELL-SPAWN-01" in out


def test_an_acknowledgement_without_its_tracking_id_is_refused(tmp_path):
    bad = SHORTFALL.replace("    tracked_by: SHELL-SPAWN-01\n", "") % ("p", "p")
    with pytest.raises(ValueError, match="tracked_by"):
        _s3_short(tmp_path, bad)


# --- PORT-P4-01 AC10: no exec pool on a cpu that carves none ------------------

PSRAM_NO_EXEC_POOL = (CARDPUTER_CAPACITY
                      .replace("exec_pool: {value: 65536,", "exec_pool: {value: null,")
                      .replace("arena: {value: 65536,", "arena: {value: null,")
                      .replace("psram: {value: 0,", "psram: {value: 33554432,"))


def _with_cpu(tmp_path, cpu):
    root = tmp_path / "root"
    write_board(root, PSRAM_NO_EXEC_POOL)
    if cpu is not None:
        (root / "boards" / "b" / "board.yaml").write_text(
            f"board:\n  name: b\n  cpu: {cpu}\n", encoding="utf-8")
    return run(tmp_path, profile(["a"]), {"a": app_elf(text=2000)})


def test_a_riscv_board_reports_code_in_the_data_pool_not_an_unmeasured_exec_pool(tmp_path):
    rc, out = _with_cpu(tmp_path, "esp32p4")
    exec_lines = [line for line in out.splitlines() if "exec pool" in line]
    assert exec_lines and all("not measured" not in line for line in exec_lines)
    assert all("code is in the data pool (PSRAM)" in line for line in exec_lines)
    assert rc == 0


def test_an_xtensa_board_with_a_null_exec_pool_still_prints_not_measured(tmp_path):
    rc, out = _with_cpu(tmp_path, "esp32s3")
    rc_none, out_none = _with_cpu(tmp_path / "none", None)
    assert out == out_none and rc == rc_none
    exec_lines = [line for line in out.splitlines() if "exec pool" in line]
    assert exec_lines and all("not measured" in line for line in exec_lines)


def test_only_the_tracked_non_xtensa_boards_lose_the_exec_pool_row():
    from dbt.constants import XTENSA_CPUS
    import yaml
    for board_yaml in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        cpu = (yaml.safe_load(board_yaml.read_text(encoding="utf-8"))["board"]).get("cpu")
        assert rambudget.exec_in_data_pool(board_yaml) == (cpu not in XTENSA_CPUS), board_yaml
    assert rambudget.exec_in_data_pool(REPO_ROOT / "boards/guition-jc4880p443c/board.yaml")
    assert not rambudget.exec_in_data_pool(REPO_ROOT / "boards/lilygo-t-embed-cc1101/board.yaml")

# --- SCRIPT-04: a script beside the boot set ---------------------------------

def _all_bins(name):
    return name not in ("usb_shell", "sh")


def test_the_script_scenario_holds_the_services_sh_and_the_largest_flash_bin():
    prof = profile(["usb_shell"], apps_flash=["usb_shell", "sh", "ls", "grep", "sed"])
    sizes = {"ls": 3000, "grep": 5000, "sed": 5000, "sh": 21000}
    s4 = [s for s in rambudget.scenarios(prof, sizes, _all_bins) if s[0] == rambudget.S4_LABEL]
    assert s4 == [(rambudget.S4_LABEL, ["usb_shell", "sh", "grep"], True)]


def test_without_sizes_the_script_scenario_lists_sh_alone():
    prof = profile(["usb_shell"], apps_flash=["usb_shell", "sh", "ls"])
    s4 = [s for s in rambudget.scenarios(prof, None, _all_bins) if s[0] == rambudget.S4_LABEL]
    assert s4 == [(rambudget.S4_LABEL, ["usb_shell", "sh"], True)]


def test_a_profile_without_sh_has_no_script_scenario():
    prof = profile(["usb_shell"], apps_flash=["usb_shell", "ls"])
    assert all(s[0] != rambudget.S4_LABEL for s in rambudget.scenarios(prof))


def test_sh_on_the_sd_card_still_makes_the_scenario():
    prof = dict(profile(["usb_shell"], apps_flash=["usb_shell", "ls"]), apps_sd=["sh"])
    assert any(s[0] == rambudget.S4_LABEL for s in rambudget.scenarios(prof))


def test_a_bin_that_is_already_resident_is_not_added_twice():
    prof = profile(["usb_shell", "ls"], apps_flash=["sh", "ls", "grep"])
    sizes = {"ls": 9000, "grep": 100}
    (s4,) = [s for s in rambudget.scenarios(prof, sizes, _all_bins) if s[0] == rambudget.S4_LABEL]
    assert s4[1] == ["usb_shell", "ls", "sh", "grep"]


def test_the_script_scenario_gates_on_the_arena(tmp_path):
    elfs = {"usb_shell": app_elf(stack=6656), "sh": app_elf(stack=11264, bss=7000),
            "ls": app_elf(stack=8192)}
    prof = profile(["usb_shell"], apps_flash=["usb_shell", "sh", "ls"])
    rc, out = run(tmp_path, prof, elfs, is_bin=_all_bins)
    assert rc == 0
    assert "S4 script (sh and one command beside the boot set)" in out

    huge = dict(elfs, sh=app_elf(stack=11264, bss=60000))
    rc, out = run(tmp_path / "x", prof, huge, is_bin=_all_bins)
    assert rc >= 1
    assert "in S4 script" in out


# --- NET-RAM-01: the network section, the profile key and the NET scenario ---

def _fig(value, source="measured"):
    stamp = "basis: test" if source == "estimate" else "commit: abc1234"
    return f"{{value: {value}, source: {source}, date: 2026-12-20, {stamp}}}"


def network_capacity(sta=None, ap=None, apsta=None, largest=None, units=None, floor=None,
                     sources=None):
    """A capacity file with the given `network` figures; `sta`, `ap`, `apsta` are the internal
    bytes a mode holds, `largest` what the station leaves, `units` {name: bytes}, `floor` {name: bytes}."""
    sources = sources or {}
    lines = ["network:", "  modes:"]
    for mode, held in (("sta", sta), ("ap", ap), ("apsta", apsta)):
        if held is None:
            continue
        lines.append(f"    {mode}:")
        lines.append(f"      internal_bytes: {_fig(held, sources.get(mode, 'measured'))}")
        if mode == "sta" and largest is not None:
            lines.append(f"      internal_largest_after: {_fig(largest)}")
    if units:
        lines.append("  per_unit:")
        lines += [f"    {u}: {_fig(v, sources.get(u, 'measured'))}" for u, v in units.items()]
    if floor:
        lines.append("  floor:")
        lines += [f"    {u}: {_fig(v)}" for u, v in floor.items()]
    return CARDPUTER_CAPACITY + "\n".join(lines) + "\n"


# Two apps charged beside the measured kernel-ready mark: each holds its data (500 B), its
# stack (4096 B) and a slot (2048 B), so 105256 - 2 * 6644 is left for the network.
NET_LEFT = 105256 - 2 * (500 + 4096 + 2048)
NET_FLOOR = 8192


def net_run(tmp_path, capacity, prof=None, **kw):
    write_board(tmp_path / "root", capacity)
    prof = prof or wifi_later_profile(["a"])
    rc, out = run(tmp_path, prof, wifi_elfs("a"), **kw)
    section = out.split("NET network up", 1)[1] if "NET network up" in out else ""
    return rc, out, section


def test_load_capacity_reads_the_network_section(tmp_path):
    path = tmp_path / "ram_budget.yaml"
    path.write_text(network_capacity(sta=41100, largest=31744, units={"tcp_connection": 6144},
                                     floor={"internal_free": 9000}), encoding="utf-8")
    cap = rambudget.load_capacity(path)
    assert cap["network"]["modes"]["sta"]["internal_bytes"]["value"] == 41100
    assert cap["network"]["modes"]["sta"]["internal_largest_after"]["value"] == 31744
    assert cap["network"]["per_unit"]["tcp_connection"]["value"] == 6144
    assert cap["network"]["floor"]["internal_free"]["value"] == 9000


def test_a_file_still_carrying_wifi_stack_is_refused_naming_the_new_key(tmp_path):
    path = tmp_path / "ram_budget.yaml"
    path.write_text(CARDPUTER_CAPACITY + "wifi_stack:\n  internal_bytes: 41100\n", encoding="utf-8")
    with pytest.raises(ValueError, match=r"network\.modes\.sta"):
        rambudget.load_capacity(path)


BAD_FIGURES = {
    "static": "network:\n  static:\n    lwip:\n      dram: {value: 1, source: map, date: 2026-12-20}\n",
    "modes": "network:\n  modes:\n    sta:\n      internal_bytes: {value: -4, source: measured, "
             "date: 2026-12-20, commit: a}\n",
    "per_unit": "network:\n  per_unit:\n    tcp_socket: {value: 4, source: guess, date: 2026-12-20, "
                "commit: a}\n",
    "floor": "network:\n  floor:\n    internal_free: {source: measured, date: 2026-12-20, commit: a}\n",
    "psram": "network:\n  psram:\n    lwip: {value: maybe, source: measured, date: 2026-12-20, "
             "commit: a}\n",
}


@pytest.mark.parametrize("kind", sorted(BAD_FIGURES))
def test_a_malformed_figure_of_each_kind_is_refused(tmp_path, kind):
    path = tmp_path / "ram_budget.yaml"
    path.write_text(CARDPUTER_CAPACITY + BAD_FIGURES[kind], encoding="utf-8")
    with pytest.raises(ValueError, match=f"network.{kind}"):
        rambudget.load_capacity(path)


def test_the_tracked_capacity_files_load_and_keep_their_measured_values(tmp_path):
    caps = {}
    for b in ("m5stack-cardputer", "lilygo-t-embed-cc1101", "guition-jc4880p443c",
              "m5stack-core"):
        staged = tmp_path / b / "ram_budget.yaml"
        staged.parent.mkdir()
        staged.write_text(_index_text(f"boards/{b}/ram_budget.yaml"), encoding="utf-8")
        caps[b] = rambudget.load_capacity(staged)
    sta = {b: c["network"]["modes"]["sta"] for b, c in caps.items()}
    assert sta["m5stack-cardputer"]["internal_bytes"]["value"] == 41304
    assert sta["m5stack-cardputer"]["internal_largest_after"]["value"] == 31744
    assert sta["lilygo-t-embed-cc1101"]["internal_bytes"]["value"] == 51164
    assert sta["lilygo-t-embed-cc1101"]["internal_largest_after"]["value"] == 53248
    assert sta["m5stack-core"]["internal_bytes"]["value"] == 57544
    assert sta["m5stack-core"]["internal_largest_after"]["value"] == 16384
    for board in ("m5stack-cardputer", "lilygo-t-embed-cc1101", "guition-jc4880p443c", "m5stack-core"):
        assert sta[board]["internal_bytes"]["source"] == "measured"
    assert caps["m5stack-core"]["psram"] == 0


# --- the profile key ----------------------------------------------------------

def _load_profile(tmp_path, monkeypatch, text):
    d = tmp_path / "profiles" / "p"
    d.mkdir(parents=True)
    (d / "profile.yaml").write_text(text, encoding="utf-8")
    monkeypatch.setattr(system, "PROFILES_DIR", tmp_path / "profiles")
    return system.load_profile("p")


BASE_PROFILE = "name: p\nboard: b\n"


def test_load_profile_accepts_the_network_key(tmp_path, monkeypatch):
    prof = _load_profile(tmp_path, monkeypatch, BASE_PROFILE +
                         "network: {modes: [sta, ap, apsta, eth], tcp_connections: 2, sockets: 4, "
                         "ap_stations: 1}\n")
    assert rambudget.network_decl(prof) == {
        "modes": ["sta", "ap", "apsta", "eth"], "tcp_connections": 2, "sockets": 4, "ap_stations": 1,
        "with": []}


@pytest.mark.parametrize("decl, named", [
    ("{mode: [sta]}", "mode"),
    ("{modes: [wimax]}", "wimax"),
    ("{tcp_connections: -1}", "tcp_connections"),
    ("{sockets: 2.5}", "sockets"),
    ("{ap_stations: true}", "ap_stations"),
    ("[sta]", "mapping"),
])
def test_load_profile_refuses_a_bad_network_key_by_name(tmp_path, monkeypatch, decl, named):
    with pytest.raises(SystemExit) as exc:
        _load_profile(tmp_path, monkeypatch, BASE_PROFILE + f"network: {decl}\n")
    assert named in str(exc.value)


def test_a_profile_without_a_network_key_declares_nothing():
    assert rambudget.network_decl(profile(["a"])) == {
        "modes": [], "tcp_connections": 0, "sockets": 0, "ap_stations": 0, "with": []}


def test_modes_are_inferred_from_what_the_profile_ships():
    assert rambudget.network_modes(profile(["a"])) == []
    assert rambudget.network_modes(wifi_later_profile(["a"])) == ["sta"]
    ap_only = profile(["a"], apps_flash=["ap_smoke"])
    assert rambudget.network_modes(ap_only) == ["ap"]
    both = wifi_later_profile(["a"])
    both["apps_flash"] += ["ap_smoke"]
    assert rambudget.network_modes(both) == ["apsta"]
    assert rambudget.network_modes(profile(["a"], apps_flash=["ap_daemon"])) == ["ap"]


def test_a_declaration_adds_to_the_inference_and_never_removes():
    prof = wifi_later_profile(["a"])
    prof["network"] = {"modes": ["apsta"]}
    assert rambudget.network_modes(prof) == ["apsta"]
    prof["network"] = {"modes": ["eth"]}
    assert rambudget.network_modes(prof) == ["sta", "eth"]
    prof["network"] = {"modes": ["ap"]}
    assert rambudget.network_modes(prof) == ["apsta"]
    declared_only = profile(["a"])
    declared_only["network"] = {"modes": ["sta"]}
    assert rambudget.network_modes(declared_only) == ["sta"]


# --- the NET scenario ----------------------------------------------------------

def test_exactly_at_the_floor_passes(tmp_path):
    rc, out, net = net_run(tmp_path, network_capacity(sta=NET_LEFT - NET_FLOOR))
    assert rc == 0, out
    line = next(l for l in net.splitlines() if "Network floor: internal free" in l)
    assert "headroom 0 B" in line


def test_one_byte_under_the_floor_fails_naming_the_mode_and_the_largest_unit(tmp_path):
    cap = network_capacity(sta=NET_LEFT - NET_FLOOR + 1 - 2 * 6144 - 100,
                           units={"tcp_connection": 6144, "in_flight": 100})
    prof = wifi_later_profile(["a"])
    prof["network"] = {"tcp_connections": 2}
    rc, out, net = net_run(tmp_path, cap, prof)
    assert rc >= 1
    assert "short by 1 B" in net
    assert "modes sta" in net
    assert "largest per-unit: tcp_connection x2" in net


def test_a_declared_tcp_connection_count_adds_the_per_unit_cost(tmp_path):
    base = NET_LEFT - NET_FLOOR - 2 * 6144
    cap = network_capacity(sta=base, units={"tcp_connection": 6144, "in_flight": 0})
    prof = wifi_later_profile(["a"])
    rc, _, _ = net_run(tmp_path, cap, prof)
    assert rc == 0
    prof["network"] = {"tcp_connections": 2}
    rc, out, net = net_run(tmp_path / "two", cap, prof)
    assert rc == 0, out
    assert "headroom 0 B" in next(l for l in net.splitlines() if "internal free" in l)
    prof["network"] = {"tcp_connections": 3}
    rc, out, net = net_run(tmp_path / "three", cap, prof)
    assert rc >= 1 and "short by 6144 B" in net


def test_a_mode_with_only_an_estimate_passes_with_the_label(tmp_path):
    cap = network_capacity(sta=1000, sources={"sta": "estimate"})
    rc, out, net = net_run(tmp_path, cap)
    assert rc == 0
    assert "Network floor: internal free (estimate)" in net


def test_a_measured_mode_carries_no_estimate_label(tmp_path):
    rc, _, net = net_run(tmp_path, network_capacity(sta=1000))
    assert rc == 0 and "estimate" not in net


def test_a_mode_with_neither_figure_fails_as_cost_unknown(tmp_path):
    rc, out, net = net_run(tmp_path, CARDPUTER_CAPACITY)
    assert rc >= 1
    assert "cost unknown: mode sta" in net


def test_an_ap_mode_without_a_largest_block_figure_fails(tmp_path):
    prof = wifi_later_profile(["a"])
    prof["network"] = {"modes": ["ap"]}
    rc, out, net = net_run(tmp_path, network_capacity(sta=1000, apsta=1000, largest=20000), prof)
    assert rc >= 1
    line = next(l for l in net.splitlines() if "internal largest" in l)
    assert "✗" in line and "cost unknown: largest block left by mode apsta" in line
    assert "not measured" not in line


def test_a_station_only_profile_keeps_the_default_largest_block_floor(tmp_path):
    rc, _, net = net_run(tmp_path, network_capacity(sta=1000))
    assert rc == 0
    assert "not measured" in next(l for l in net.splitlines() if "internal largest" in l)


def test_a_unit_without_a_figure_fails_as_cost_unknown(tmp_path):
    prof = wifi_later_profile(["a"])
    prof["network"] = {"ap_stations": 2}
    rc, _, net = net_run(tmp_path, network_capacity(sta=1000), prof)
    assert rc >= 1 and "cost unknown: unit ap_station" in net


def test_a_known_shortfall_for_the_new_row_is_the_acknowledged_warning(tmp_path):
    shortfall = """\
known_shortfalls:
  - profile: p
    row: "NET network"
    reason: "the AP leaves no room beside the launcher"
    tracked_by: NET-RAM-01
    measured: "18500 free, 16384 largest"
"""
    cap = network_capacity(sta=NET_LEFT) + shortfall
    rc, out, net = net_run(tmp_path, cap)
    assert rc == 0
    assert "⚠ short by" in net and "NET-RAM-01" in net and "✗" not in net

    unknown = CARDPUTER_CAPACITY + shortfall
    rc, out, net = net_run(tmp_path / "unknown", unknown)
    assert rc == 0 and "⚠ cost unknown" in net


def test_the_largest_block_floor_is_the_station_figure(tmp_path):
    cap = network_capacity(sta=1000, largest=rambudget.WIFI_MIN_LARGEST_BLOCK - 1)
    rc, _, net = net_run(tmp_path, cap)
    assert rc >= 1
    line = next(l for l in net.splitlines() if "internal largest" in l)
    assert "short by 1 B" in line
    cap = network_capacity(sta=1000, largest=rambudget.WIFI_MIN_LARGEST_BLOCK)
    rc, _, _ = net_run(tmp_path / "ok", cap)
    assert rc == 0


def test_a_board_that_declares_its_floor_overrides_the_default(tmp_path):
    cap = network_capacity(sta=NET_LEFT - 20000, floor={"internal_free": 30000})
    rc, _, net = net_run(tmp_path, cap)
    assert rc >= 1 and "short by 10000 B" in net


def test_a_profile_that_ships_no_network_has_no_net_scenario(tmp_path):
    rc, out = run(tmp_path, profile(["a"]), {"a": app_elf()})
    assert rc == 0 and "NET network up" not in out


def test_s3_uses_the_station_figure_of_the_network_section(tmp_path):
    names = ["a", "launcher"]
    write_board(tmp_path / "root", network_capacity(sta=90000, largest=9000))
    rc, out = run(tmp_path, wifi_later_profile(names), wifi_elfs(names))
    assert rc >= 1
    s3 = out.split("S3 WiFi up")[1].split("NET network up")[0]
    assert "short by" in s3
    write_board(tmp_path / "ok" / "root", network_capacity(sta=20000, largest=20000))
    rc, out = run(tmp_path / "ok", wifi_later_profile(names), wifi_elfs(names))
    assert rc == 0
    assert "short by" not in out.split("S3 WiFi up")[1]


def test_the_wifi_pre_flight_constants_are_read_from_the_kernel_source():
    text = _index_text(rambudget.DRV_WIFI_C)
    assert rambudget.drv_wifi_constant("WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT", text) == \
        rambudget.WIFI_MIN_FREE_INTERNAL
    assert rambudget.drv_wifi_constant("X", "#define X (3 * 1024)\n") == 3072
    assert rambudget.drv_wifi_constant("X", "#define X 4096\n") == 4096
    with pytest.raises(ValueError, match="no Y"):
        rambudget.drv_wifi_constant("Y", "#define X 1\n")


def test_the_ntpd_q_scenario_puts_the_wifi_app_where_the_launcher_was_and_does_not_gate():
    prof = profile(["usb_shell", "launcher"], apps_flash=["wifi", "wpa_supplicant", "ntpd"])
    found = [(names, gating) for label, names, gating in rambudget.scenarios(prof)
             if label == rambudget.NTPD_Q_LABEL]
    assert found == [(["usb_shell", "wifi", "wpa_supplicant", "ntpd"], False)]


def test_the_ntpd_q_scenario_is_absent_where_ntpd_stays_resident_or_is_not_shipped():
    resident = profile(["usb_shell", "launcher", "ntpd"], apps_flash=["wifi", "wpa_supplicant"])
    assert all(l != rambudget.NTPD_Q_LABEL for l, _, _ in rambudget.scenarios(resident))
    without = profile(["usb_shell", "launcher"], apps_flash=["wifi", "wpa_supplicant"])
    assert all(l != rambudget.NTPD_Q_LABEL for l, _, _ in rambudget.scenarios(without))


def test_a_ntpd_q_that_does_not_fit_is_reported_without_failing_the_profile(tmp_path):
    prof = profile(["a"], apps_flash=["wifi", "wpa_supplicant", "ntpd"])
    elfs = {"a": app_elf(text=1000), "wifi": app_elf(text=1000), "wpa_supplicant": app_elf(text=1000),
            "ntpd": app_elf(text=70000)}
    rc, out = run(tmp_path, prof, elfs)
    assert "cannot load there: the clock stays unset" in out
    assert "S3q" in out


# --- BENCH-FIX-01: one stage per network daemon -------------------------------------

DAEMON_CAPACITY = network_capacity(sta=41304, ap=54324, largest=31744) + (
    "      internal_largest_after: " + _fig(31744, "estimate") + "\n")
SERVICES = ["kb_iomatrix", "usb_shell", "syslogd", "launcher"]


def stage_profile(**kw):
    prof = profile(SERVICES, apps_flash=["settings", "wifi", "hostapd"], **kw)
    prof["init_flash"] += [{"path": "/bin/splash.dap", "restart": "no"}]
    return prof


def stage_elfs(**sizes):
    base = dict(kb_iomatrix=2804, usb_shell=23372, syslogd=1368, launcher=20244, settings=26084,
                wifi=15708, hostapd=5876, splash=5604)
    base.update(sizes)
    return {n: app_elf(text=t) for n, t in base.items()}


def stage_run(tmp_path, elfs, capacity=DAEMON_CAPACITY, prof=None):
    write_board(tmp_path / "root", capacity)
    return run(tmp_path, prof or stage_profile(), elfs)


def stage_section(out, daemon):
    return out.split(f"NET daemon {daemon}", 1)[1].split("RAM budget — ", 1)[0]


def test_the_hostapd_stage_lists_the_boot_services_the_daemon_and_the_largest_app():
    names = {label: n for label, n, _ in rambudget.daemon_stages(
        stage_profile(), {"launcher": 20244, "settings": 26084, "wifi": 15708})}
    assert names["NET daemon hostapd (ap)"] == ["kb_iomatrix", "usb_shell", "syslogd", "hostapd",
                                                "settings"]
    assert "NET daemon wpa_supplicant (sta)" not in names


def test_the_bench_sizes_make_the_hostapd_stage_red(tmp_path):
    elfs = stage_elfs(kb_iomatrix=2086, usb_shell=23344, syslogd=2086, settings=26032, hostapd=8244)
    rc, out = stage_run(tmp_path, elfs)
    stage = stage_section(out, "hostapd")
    assert rc >= 1
    assert "exec pool" in stage and "short by 356 B" in stage


def test_the_measured_sizes_leave_the_hostapd_stage_green(tmp_path):
    rc, out = stage_run(tmp_path, stage_elfs())
    stage = stage_section(out, "hostapd")
    assert "✗" not in stage
    assert "exec placement of settings beside hostapd" in stage


def test_a_daemon_that_fits_by_sum_but_not_by_placement_is_red(tmp_path, monkeypatch):
    monkeypatch.setattr(rambudget, "exec_pool_constant", lambda name, root=None: 0)
    rc, out = stage_run(tmp_path, stage_elfs())
    stage = stage_section(out, "hostapd")
    assert rc >= 1
    sum_row, placement = stage.split("exec placement", 1)
    assert "✗" not in sum_row.split("internal RAM")[0]
    assert "✗" in placement.split("\n")[0]


def test_a_measured_access_point_largest_block_below_the_floor_gates(tmp_path):
    capacity = network_capacity(sta=41304, ap=54324, largest=31744) + (
        "      internal_largest_after: " + _fig(1000) + "\n")
    rc, out = stage_run(tmp_path, stage_elfs(), capacity=capacity)
    stage = stage_section(out, "hostapd")
    assert rc >= 1
    assert "Network floor: internal largest" in stage and "short by" in stage


def test_an_access_point_with_no_largest_block_figure_is_a_visible_non_gating_row(tmp_path):
    capacity = network_capacity(sta=41304, ap=54324, largest=31744)
    rc, out = stage_run(tmp_path, stage_elfs(), capacity=capacity)
    stage = stage_section(out, "hostapd")
    assert "not measured yet \u2014 the board run records it" in stage
    assert "cost unknown" not in stage
    assert "\u2717" not in stage


def test_a_psram_board_has_no_daemon_stage(tmp_path):
    capacity = DAEMON_CAPACITY.replace("psram: {value: 0", "psram: {value: 8388608")
    rc, out = stage_run(tmp_path, stage_elfs(), capacity=capacity)
    assert "NET daemon" not in out


def test_hostapd_is_optional_when_the_tree_has_not_built_it(tmp_path):
    elfs = stage_elfs()
    del elfs["hostapd"]
    prof = stage_profile()
    prof["apps_flash"] = ["settings", "wifi"]
    rc, out = stage_run(tmp_path, elfs, prof=prof)
    assert "not built in this tree" in out
    assert "unbuilt" not in out


def test_the_python_replay_gives_the_offsets_of_the_shipped_allocator():
    """tests/host/test_exec_replay.c replays the same file through exec_pool.c."""
    text = _index_text("tests/host/fixtures/exec_replay.txt")
    size, pool, placed, seen = 0, None, {}, 0
    for line in text.splitlines():
        words = line.split()
        if not words or words[0] == "#":
            continue
        if words[0] == "pool":
            size = int(words[1])
        elif words[0] == "seq":
            pool, placed = rambudget.ExecPool(size, True, 10240), {}
        elif words[0] == "load":
            off = pool.alloc(int(words[2]))
            assert off == int(words[3]), line
            placed[words[1]] = off
            seen += 1
        elif words[0] == "unload":
            pool.release(placed.pop(words[1]), int(words[2]))
        elif words[0] == "refused":
            assert pool.alloc(int(words[2])) is None
    assert seen > 40


def test_the_sequences_find_room_and_the_old_rule_does_not():
    sizes = dict(splash=5604, kb_iomatrix=2804, usb_shell=23372, syslogd=1368, networking=6288,
                 launcher=20244, settings=27636, wifi=16372, wpa_supplicant=6008, hostapd=5876)
    assert rambudget.exec_placement_refusals(65536, sizes) == \
        ["sequence bench: settings finds no extent"]
    old = rambudget.exec_placement_refusals(65536, sizes, zoned=False)
    assert {line.split(":")[0] for line in old} >= {"sequence b", "sequence c",
                                                    "sequence d", "sequence bench"}
