"""The exec overflow bounds the loader compiles are the figures the size gate reads."""

import re
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[3]


def _figure(board: str) -> int:
    data = yaml.safe_load((ROOT / "boards" / board / "ram_budget.yaml").read_text(encoding="utf-8"))
    return data["exec_overflow_max"]["value"]


def test_the_cardputer_gate_reads_the_kconfig_default_of_the_s3_overflow():
    kconfig = (ROOT / "kernel/duneos_loader/Kconfig").read_text(encoding="utf-8")
    block = kconfig[kconfig.index("config DUNEOS_EXEC_OVERFLOW_KB"):]
    default = int(re.search(r"default (\d+)", block).group(1))
    assert _figure("m5stack-cardputer") == default * 1024


def test_the_m5_core_gate_reads_the_loaders_overflow_bound():
    loader = (ROOT / "kernel/duneos_loader/src/loader.c").read_text(encoding="utf-8")
    bound = int(re.search(r"#define EXEC_OVERFLOW_MAX\s+(\d+)u", loader).group(1))
    assert _figure("m5stack-core") == bound


def test_the_gate_places_the_app_the_pool_cannot_hold_in_one_overflow_block():
    from dbt import rambudget as ram

    cap = {"exec_pool": 61440 + 4096, "margins": {"exec": 4096}, "exec_overflow_max": 32768}
    apps = [ram.AppRam("usb_shell", exec=23108), ram.AppRam("launcher", exec=27636),
            ram.AppRam("wpa_supplicant", exec=8128), ram.AppRam("settings", exec=28936)]
    rows, charge, held, over = ram._exec_place(cap, apps)
    assert [a.name for a in over] == ["settings"]
    assert charge == 28936 and held == 28936
    assert any(r[0] == "exec pool overflow" for r in rows)


def _s3_cap(**extra):
    fig = {"source": "measured", "date": "2026-12-24"}
    cap = {"exec_pool": 61440 + 4096, "margins": {"exec": 4096, "internal": 8192, "arena": 8192},
           "exec_overflow_max": 32768, "internal_free_at_kernel_ready": 150000,
           "internal_largest_at_kernel_ready": 100000, "arena": 65536, "captured_pool": 8192,
           "psram": 0, "wifi_min_free": 44144,
           "network": {"modes": {"ap": {"internal_bytes": dict(value=41136, **fig)}}}}
    cap.update(extra)
    return cap


def _s3_apps():
    from dbt import rambudget as ram
    tr = {"section headers": 0, "section names": 0, "symbol table": 0, "string table": 0}
    return [ram.AppRam(n, exec=e, transient_blocks=dict(tr)) for n, e in
            (("usb_shell", 23108), ("launcher", 27636), ("wpa_supplicant", 8128), ("settings", 28936))]


def _rows(rows):
    return {r[0]: r for r in rows}


def test_a_daemon_stage_charges_the_overflow_and_says_the_block_is_not_measured_yet():
    from dbt import rambudget as ram
    prof = {"name": "p", "network": {"modes": ["ap"]}}
    rows = _rows(ram._network_rows(prof, _s3_cap(), _s3_apps(), modes=["ap"], unmeasured_ok=True))
    free = rows["Network floor: internal free"]
    without = _rows(ram._network_rows(prof, _s3_cap(exec_overflow_max=0), _s3_apps(), modes=["ap"],
                                      unmeasured_ok=True))["Network floor: internal free"]
    assert free[1] - without[1] >= 28936
    block = rows["Network floor: exec overflow block"]
    assert block[1] == 28936 and block[2] is ram.NOT_MEASURED_YET


def test_the_block_row_is_measured_when_the_mode_leaves_a_known_largest_block():
    from dbt import rambudget as ram
    cap = _s3_cap()
    cap["network"]["modes"]["ap"]["internal_largest_after"] = {
        "value": 20000, "source": "measured", "date": "2026-12-24"}
    prof = {"name": "p", "network": {"modes": ["ap"]}}
    rows = _rows(ram._network_rows(prof, cap, _s3_apps(), modes=["ap"], unmeasured_ok=True))
    block = rows["Network floor: exec overflow block"]
    assert block[2] == 20000 and block[1] > block[2]


def test_the_radio_up_floor_is_the_kconfig_value_and_the_down_floor_the_wifi_watermark():
    from dbt import rambudget as ram
    assert ram.exec_overflow_floor_net() == 32768
    assert ram.overflow_floor(_s3_cap(), radio_up=True) == 32768
    assert ram.overflow_floor(_s3_cap(), radio_up=False) == 44144


def test_a_stage_refuses_an_overflow_the_loader_would_refuse():
    from dbt import rambudget as ram
    cap = _s3_cap(internal_free_at_kernel_ready=44144 + 28936 - 4)
    rows = _rows(ram._scenario_checks(cap, _s3_apps()))
    row = rows["internal heap kept by the exec overflow"]
    assert row[1] > row[2]
    ok = _rows(ram._scenario_checks(_s3_cap(internal_free_at_kernel_ready=200000), _s3_apps()))
    assert ok["internal heap kept by the exec overflow"][1] <= 200000
    up = _rows(ram._scenario_checks(_s3_cap(), _s3_apps(), radio_up=True))
    down = _rows(ram._scenario_checks(_s3_cap(), _s3_apps(), radio_up=False))
    assert (down["internal heap kept by the exec overflow"][1]
            - up["internal heap kept by the exec overflow"][1]) == 44144 - 32768


def _function(source: str, name: str) -> str:
    start = source.index(f"{name}(")
    start = source.rfind("\n", 0, start) + 1
    depth, i = 0, source.index("{", start)
    first = i
    while True:
        depth += source[i] == "{"
        depth -= source[i] == "}"
        i += 1
        if depth == 0 and i > first:
            return source[start:i]


GLUE = {
    "the floor comes from the radio state": ("exec_overflow_floor", r"duneos_wifi_radio_up\(\)"),
    "the heap is asked before the block is taken": ("exec_overflow_open",
                                                    r"duneos_exec_overflow_admit\(heap\.total_free, need, floor\)"),
    "the block is checked against the D/IRAM window": ("exec_overflow_open",
                                                      r"duneos_exec_overflow_block_ok\([^;]*SOC_DIRAM_IRAM_LOW, SOC_DIRAM_IRAM_HIGH"),
    "the heap is read again once the block is taken": ("exec_overflow_open",
                                                       r"alloc\(16, need, OSAL_MEM_EXEC\);.*osal_mem_info\(OSAL_MEM_INTERNAL, &heap\);\s+if \(heap\.total_free < floor\)"),
    "the take is the pure one": ("exec_pool_take", r"duneos_exec_pool_take_lending\("),
}


def _missing(loader: str) -> list[str]:
    return [what for what, (fn, pattern) in GLUE.items()
            if not re.search(pattern, _function(loader, fn), re.S)]


def test_the_loader_glue_calls_the_floor_the_window_and_the_second_check():
    loader = (ROOT / "kernel/duneos_loader/src/loader.c").read_text(encoding="utf-8")
    assert _missing(loader) == []


def test_removing_any_call_of_the_loader_glue_is_seen():
    loader = (ROOT / "kernel/duneos_loader/src/loader.c").read_text(encoding="utf-8")
    for what, (fn, pattern) in GLUE.items():
        body = _function(loader, fn)
        cut = re.sub(pattern, "removed", body, count=1, flags=re.S)
        assert cut != body
        assert what in _missing(loader.replace(body, cut)), what


def _replay_sizes():
    return {"kb_iomatrix": 2000, "usb_shell": 23400, "syslogd": 2500, "splash": 3000,
            "networking": 3000, "launcher": 20564, "settings": 28936, "wpa_supplicant": 8128,
            "hostapd": 5500, "wifi": 9000}


def _replay_cap(bound, pool=61440):
    return {"exec_pool": pool, "margins": {"exec": 4096}, "exec_overflow_max": bound}


def _profile():
    return {"name": "p", "init_flash": [
        {"path": f"/bin/{n}.dap", "restart": "always"} for n in ("kb_iomatrix", "usb_shell", "syslogd", "launcher")]}


def test_a_placement_the_pool_refuses_takes_an_overflow_range_and_says_so():
    from dbt import rambudget as ram
    sizes = _replay_sizes()
    prof = _profile()
    tight = 23400 + 2000 + 2500 + 28936 + 8128 - 36
    without = ram.daemon_placement(prof, _replay_cap(0, tight), sizes, "wpa_supplicant", ["settings"])
    peaks = []
    with_ovf = ram.daemon_placement(prof, _replay_cap(32768, tight), sizes, "wpa_supplicant",
                                    ["settings"], peaks)
    assert without[1] > without[2] and "finds no extent" in without[3]
    assert with_ovf[2] >= with_ovf[1] and "overflow range of the heap held 8128 B" in with_ovf[3]
    assert max(peaks) == 8128


def test_a_replayed_overflow_is_charged_to_the_stage_heap():
    from dbt import rambudget as ram
    prof = {"name": "p", "network": {"modes": ["ap"]}}
    base = _s3_cap()
    apps = [a for a in _s3_apps() if a.name != "settings"]
    plain = _rows(ram._network_rows(prof, base, apps, modes=["ap"], unmeasured_ok=True))
    lent = _rows(ram._network_rows(prof, base, apps, modes=["ap"], unmeasured_ok=True,
                                   placement_overflow=8128))
    assert (lent["Network floor: internal free"][1] - plain["Network floor: internal free"][1]) >= 8128


def test_the_pool_replay_holds_at_most_the_bound_in_two_ranges():
    from dbt import rambudget as ram
    pool = ram.ExecPool(4096, overflow=10000)
    assert pool.alloc(4096) is not None
    a = pool.alloc(6000)
    assert a is not None and a >= pool.size
    assert pool.alloc(6000) is None
    assert pool.alloc(3000) is not None and pool.ov_peak == 9000
    pool.release(a, 6000)
    assert pool.ov_held == 3000
