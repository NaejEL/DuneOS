"""MEM-01 D7 — the RAM gate of `dbt system size`.

Every ELF and capacity file is built under tmp_path; entry is through the dbt
modules with tools/ on sys.path (`dbt.cli.main`), never `tools/dbt.py`
(CLAUDE.md, LEG-38).
"""

import json
import struct
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, rambudget, system  # noqa: E402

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
                           {"path": "/bin/logd.dap"}]}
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
                                      "wifi_daemon": app_elf()})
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
    """Case (a): wifi_daemon is one of the boot services."""
    return profile(list(services) + ["wifi_daemon"], **kw)


def wifi_later_profile(services, **kw):
    """Case (b): wifi_daemon ships but is started from the wifi app."""
    prof = profile(services, **kw)
    prof["apps_flash"] = list(prof["apps_flash"]) + ["wifi_daemon"]
    return prof


def wifi_elfs(names):
    return {n: app_elf() for n in list(names) + ["wifi_daemon"]}


def test_the_measured_boot_set_reports_its_margin_over_the_wifi_floor(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_BASELINE.replace(
        "[a, b]", "[a, b, wifi_daemon]"))
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b"]), wifi_elfs("ab"))
    assert rc == 0
    line = next(l for l in out.splitlines() if "WiFi floor: internal free" in l)
    assert f"headroom {60000 - rambudget.WIFI_MIN_FREE_INTERNAL} B" in line
    assert "WiFi floor: internal largest" in out and "not measured" in out


def test_an_added_boot_service_that_pushes_free_under_the_wifi_floor_fails(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_BASELINE)
    elfs = {n: app_elf(heap=8192, stack=4096) for n in "abc"}
    elfs["wifi_daemon"] = app_elf()
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b", "c"]), elfs)
    assert rc >= 1
    assert "✗ short by" in out
    assert "WiFi floor: internal free" in out and "c 14" in out


def test_a_profile_without_a_wifi_boot_service_has_no_wifi_floor_row(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_BASELINE)
    rc, out = run(tmp_path, profile(["a", "b"]), {"a": app_elf(), "b": app_elf()})
    assert rc == 0 and "WiFi floor" not in out
    rc, out = run(tmp_path, wifi_later_profile(["a", "b"]), wifi_elfs("ab"))
    assert rc == 0 and "WiFi floor" not in out


def test_an_unmeasured_wifi_baseline_prints_not_measured(tmp_path):
    rc, out = run(tmp_path, wifi_boot_profile(["a"]), wifi_elfs("a"))
    assert rc == 0
    assert "WiFi floor: internal free" in out and "not measured" in out


def test_a_measured_boot_under_the_wifi_floor_fails_by_the_exact_shortfall(tmp_path):
    below = WIFI_BASELINE.replace("60000", "56068").replace("[a, b]", "[a, b, wifi_daemon]")
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + below)
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b"]), wifi_elfs("ab"))
    assert rc >= 1
    assert f"short by {rambudget.WIFI_MIN_FREE_INTERNAL - 56068} B" in out


WIFI_STACK = """\
wifi_stack:
  internal_bytes: %d
  internal_largest_after: %s
"""


def test_the_launcher_beside_a_running_wifi_stack_is_its_own_scenario(tmp_path):
    names = ["a", "launcher"]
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
            + WIFI_BASELINE.replace("[a, b]", "[a, b, wifi_daemon]")
            + WIFI_STACK % (41100, "29696"))
    write_board(tmp_path / "root", both)
    rc, out = run(tmp_path, wifi_boot_profile(["a", "b"]), wifi_elfs("ab"))
    line = next(l for l in out.splitlines() if "WiFi floor: internal free" in l)
    assert f"of   60000 B  headroom {60000 - rambudget.WIFI_MIN_FREE_INTERNAL} B" in line
    assert "✗" not in line


def test_an_app_measured_in_the_baseline_but_absent_earns_no_credit(tmp_path):
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_BASELINE.replace(
        "[a, b]", "[a, b, c, wifi_daemon]"))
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
"""


def _s3_short(tmp_path, shortfall, big=90000, largest="9000"):
    names = ["a", "launcher"]
    write_board(tmp_path / "root", CARDPUTER_CAPACITY + WIFI_STACK % (big, largest) + shortfall)
    return run(tmp_path, wifi_later_profile(names), wifi_elfs(names))


def test_an_acknowledged_shortfall_warns_with_its_reason_and_passes(tmp_path):
    rc, out = _s3_short(tmp_path, SHORTFALL % "p")
    assert rc == 0
    assert "⚠ short by" in out and "✗ short by" not in out
    assert "SHELL-SPAWN-01" in out and "42012 free, 31744 largest" in out
    assert "no longer applies" not in out


def test_an_unacknowledged_shortfall_still_fails(tmp_path):
    rc, out = _s3_short(tmp_path, SHORTFALL % "another-profile")
    assert rc >= 1
    assert "✗ short by" in out and "⚠" not in out


def test_an_acknowledgement_whose_row_now_passes_asks_to_be_removed(tmp_path):
    rc, out = _s3_short(tmp_path, SHORTFALL % "p", big=1000, largest="31744")
    assert rc == 0
    assert "no longer applies" in out and "SHELL-SPAWN-01" in out


def test_an_acknowledgement_without_its_tracking_id_is_refused(tmp_path):
    bad = SHORTFALL.replace("    tracked_by: SHELL-SPAWN-01\n", "") % "p"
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
