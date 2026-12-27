"""Static rules of the M5 exec placement and the per-board WiFi thresholds. Reads the git index
(LEG-38) and builds what it asserts against in memory.
"""

import importlib.util
import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

ALLOC_CALL = re.compile(r"\b(malloc|calloc|realloc|heap_caps_\w+|osal_mem_\w+|duneos_\w*alloc\w*|"
                        r"pool_alloc\w*)\s*\(")


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def exec_sized_allocations(source: str) -> list[str]:
    """Statements that call an allocator with `exec_total` in an argument."""
    found = []
    for stmt in re.split(r"[;{}]", source):
        if "exec_total" not in stmt:
            continue
        for call in ALLOC_CALL.finditer(stmt):
            tail = stmt[call.end():]
            if "exec_total" in tail:
                found.append(" ".join(stmt.split()))
                break
    return found


def test_the_loader_allocates_nothing_sized_by_the_exec_total_outside_the_pool():
    source = _show("kernel/duneos_loader/src/loader.c")
    allowed = ("exec_pool_take", "exec_psram_place", "exec_psram_round_size")
    left = [s for s in exec_sized_allocations(source) if not any(a in s for a in allowed)]
    assert left == []


def test_a_staging_allocation_sized_by_the_exec_total_is_caught():
    bad = "uint8_t *scratch = malloc(exec_total);\n"
    assert exec_sized_allocations(bad) == ["uint8_t *scratch = malloc(exec_total)"]
    assert exec_sized_allocations("size_t n = exec_total + 4;\nmalloc(data_total);") == []


def test_the_word_only_build_has_no_staging_copy_left():
    source = _show("kernel/duneos_loader/src/loader.c")
    assert "s_build_scratch_owned" not in source
    assert "build_install_exec" not in source
    assert "exec_write.h" in source


def _bspgen():
    spec = importlib.util.spec_from_file_location("duneos_bspgen", REPO_ROOT / "tools/duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BOARD = {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8, "wifi": True,
         "uart": [{"id": 0, "tx_pin": 43, "rx_pin": 44, "default_baud": 115200}]}


def test_a_declared_largest_block_reaches_board_config_and_an_omitted_one_emits_nothing():
    bspgen = _bspgen()
    header = bspgen.generate(dict(BOARD, wifi_min_largest_block=20480))
    assert re.search(r"#define DUNEOS_WIFI_MIN_LARGEST_BLOCK\s+20480", header)
    assert "DUNEOS_WIFI_MIN_LARGEST_BLOCK" not in bspgen.generate(dict(BOARD))


@pytest.mark.parametrize("key,value", [("wifi_min_largest_block", 0),
                                       ("wifi_min_largest_block", "big"),
                                       ("wifi_static_rx_buffers", 0),
                                       ("wifi_static_rx_buffers", 1),
                                       ("wifi_static_rx_buffers", 17),
                                       ("wifi_static_rx_buffers", True)])
def test_a_bad_threshold_is_refused_by_name(key, value):
    bspgen = _bspgen()
    with pytest.raises(SystemExit):
        bspgen.validate(dict(BOARD, **{key: value}), Path("board.yaml"))


def test_a_threshold_on_a_board_without_wifi_is_refused():
    bspgen = _bspgen()
    board = dict(BOARD, wifi_static_rx_buffers=2)
    del board["wifi"]
    with pytest.raises(SystemExit):
        bspgen.validate(board, Path("board.yaml"))


def test_the_static_rx_buffer_count_reaches_the_kconfig_fragment_only_when_declared():
    bspgen = _bspgen()
    assert "CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=2" in bspgen.generate_sdkconfig_board(
        dict(BOARD, wifi_static_rx_buffers=2))
    assert "STATIC_RX_BUFFER_NUM" not in bspgen.generate_sdkconfig_board(dict(BOARD))


def test_the_bring_up_probe_is_built_only_with_the_probe_environment():
    sources = _show("kernel/duneos_kernel/sources.cmake")
    block = re.search(r"if\(CONFIG_DUNEOS_DRV_WIFI AND[^\n]*DUNEOS_NET_RAM_PROBE[^\n]*\)\n(.*?)endif\(\)",
                      sources, re.S).group(1)
    assert "set(DUNEOS_NET_BRINGUP_PROBE ON)" in block
    assert sources.count("DUNEOS_NET_BRINGUP_PROBE") == 1
    cmake = _show("kernel/duneos_kernel/CMakeLists.txt")
    assert re.search(r"if\(DUNEOS_NET_BRINGUP_PROBE\)\s+target_compile_definitions\([^)]*NETMEM_BRINGUP_PROBE=1",
                     cmake)
    overlay = _show("kconfig/sdkconfig.net-ram-probe")
    assert "CONFIG_HEAP_USE_HOOKS=y" in overlay
    assert "HEAP_USE_HOOKS" not in _show("sdkconfig.defaults")


def _capacity(**extra):
    cap = {"exec_pool": 40960, "margins": {"exec": 4096}, "exec_overflow_max": 12288}
    cap.update(extra)
    return cap


def _rambudget():
    import sys
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    from dbt import rambudget
    return rambudget


def _exec(cap, sizes):
    ram = _rambudget()
    apps = [ram.AppRam(n, exec=e) for n, e in sizes]
    rows, spill, held = ram._exec_rows(cap, apps)
    return {r[0]: r for r in rows}, spill, held


def _fits(rows):
    return all(have is not None and need <= have for _, need, have, _ in rows.values())


def test_an_exec_need_inside_the_iram_only_part_spills_nothing():
    rows, spill, held = _exec(_capacity(), [("a", 20000), ("b", 10000)])
    assert spill == 0 and held == 0 and _fits(rows)


def test_an_app_that_does_not_fit_the_iram_only_part_goes_to_the_overflow_whole_and_charges_its_size():
    rows, spill, held = _exec(_capacity(), [("a", 30000), ("b", 8000)])
    assert spill == 8000 and held == 8000 and _fits(rows)
    assert rows["exec pool overflow"][1] == 8000


def test_an_app_above_the_overflow_bound_that_fits_no_extent_fails_whatever_the_sum():
    rows, spill, _ = _exec(_capacity(), [("a", 30000), ("big", 20000)])
    assert not _fits(rows) and "exec pool placement of big" in rows
    assert sum([30000, 20000]) <= 36864 + 12288 + 4096


def test_the_apps_beside_the_biggest_one_are_placed_in_load_order_not_summed():
    sizes = [("shell", 19496), ("btn", 432), ("battery", 1252), ("wifi", 5948), ("bala", 47212)]
    plain = _capacity(exec_pool=68832)
    rows, _, _ = _exec(plain, sizes)
    assert not _fits(rows) and "exec pool placement of bala" in rows
    rows, spill, held = _exec(_capacity(exec_pool=68832, exec_keep=47216), sizes)
    assert _fits(rows) and held == 5948
    assert spill == held + 4096
    assert rows["exec pool"][1] == 19496 + 432 + 1252 + 47212
    assert rows["exec pool overflow"][1] == 5948 + 4096


def test_the_boot_set_holds_nothing_in_the_overflow_and_the_station_target_charges_none():
    sizes = [("shell", 19496), ("btn", 432), ("battery", 1252), ("launcher", 19972)]
    rows, _, held = _exec(_capacity(exec_pool=68832, exec_keep=47216), sizes)
    assert held == 0 and _fits(rows)
    ram = _rambudget()
    floor = {"idle_free_min": {"value": 1, "source": "measured", "date": "2026-12-21"}}
    cap = _capacity(exec_pool=68832, exec_keep=47216, internal_free_at_kernel_ready=100000,
                    network={"floor": floor})
    apps = [ram.AppRam(n, exec=e) for n, e in sizes]
    (row,) = [r for r in ram._target_rows(cap, apps) if r[0] == "Target: idle internal free"]
    assert row[2] == 100000 - ram._charged(cap, apps)[0]


def test_the_spill_floor_matches_the_loaders():
    header = _show("kernel/duneos_loader/include/duneos/exec_pool.h")
    value = int(re.search(r"DUNEOS_EXEC_POOL_SPILL_MIN\s+(\d+)u", header).group(1))
    assert value == _rambudget().EXEC_SPILL_MIN


def test_a_kept_extent_that_leaves_the_overflow_no_room_for_the_small_apps_fails():
    sizes = [("shell", 19496), ("a", 6000), ("b", 6000), ("c", 6000), ("bala", 47212)]
    rows, _, _ = _exec(_capacity(exec_pool=68832, exec_keep=47216), sizes)
    assert not _fits(rows)


def test_what_a_later_command_needs_beyond_the_bound_is_said_and_fails():
    """The M5Stack Core of 2026-12-27: wpa_supplicant 8276 B and wpa_migrate 4312 B in 12544 B."""
    sizes = [("uart_shell", 21984), ("battery", 1164), ("wpa_supplicant", 8276), ("bala", 48072)]
    cap = _capacity(exec_pool=72960, exec_keep=48080, exec_overflow_max=12544, margins={"exec": 4312})
    rows, spill, held = _exec(cap, sizes)
    assert rows["exec pool overflow"][1:3] == (12588, 12544) and not _fits(rows)
    assert held == 8276
    assert spill == 12544               # the loader never lends more
    sizes[2] = ("wpa_supplicant", 8232)
    rows, _, _ = _exec(cap, sizes)
    assert rows["exec pool overflow"][1:3] == (12544, 12544) and _fits(rows)


def test_the_later_command_counts_as_built_and_only_where_an_extent_is_kept(tmp_path, monkeypatch):
    ram = _rambudget()
    elf = tmp_path / "app.elf"
    elf.write_bytes(b"")
    monkeypatch.setattr(ram, "read_app", lambda name, blob: ram.AppRam(name, exec=4313))
    keeps = _capacity(exec_keep=48080)
    assert ram._with_built_exec_margin(keeps, {"wpa_migrate": elf}.get)["margins"]["exec"] == 4316
    assert keeps["margins"]["exec"] == 4096
    assert ram._with_built_exec_margin(keeps, {}.get) is keeps
    plain = _capacity()
    assert ram._with_built_exec_margin(plain, {"wpa_migrate": elf}.get) is plain


def test_a_board_with_no_overflow_figure_keeps_one_pool_and_spills_nothing():
    rows, spill, _ = _exec(_capacity(exec_overflow_max=None), [("a", 50000)])
    assert spill == 0 and rows["exec pool"][2] == 36864
    rows, spill, _ = _exec(_capacity(exec_pool=None), [("a", 1)])
    assert rows["exec pool"][2] is None


def _two_part_capacity(tmp_path, **figures):
    import yaml
    raw = {
        "exec_pool": {"value": 40960, "source": "computed", "date": "2026-12-21"},
        "exec_overflow_max": {"value": 12288, "source": "computed", "date": "2026-12-21"},
        "arena": {"value": 65536, "source": "computed", "date": "2026-12-21"},
        "captured_pool": {"value": 8192, "source": "computed", "date": "2026-12-21"},
        "psram": {"value": 0, "source": "computed", "date": "2026-12-21"},
        "internal_free_at_kernel_ready": {"value": 100000, "source": "computed", "date": "2026-12-21"},
        "internal_largest_at_kernel_ready": {"value": 40000, "source": "computed", "date": "2026-12-21"},
    }
    raw.update(figures)
    path = tmp_path / "ram_budget.yaml"
    path.write_text(yaml.safe_dump(raw), encoding="utf-8")
    return _rambudget().load_capacity(path)


def _app(name, exec_bytes):
    return _rambudget().AppRam(name, exec=exec_bytes, data=100, stack=1024, transient_blocks={
        "section headers": 0, "section names": 0, "manifest buffer": 0, "symtab": 0,
        "strtab": 0, "relocation chunk": 0})


def _rows(cap, apps):
    return {r[0]: r for r in _rambudget()._scenario_checks(cap, apps)}


def test_a_capacity_file_with_a_two_part_pool_passes_a_need_inside_the_iram_only_part(tmp_path):
    cap = _two_part_capacity(tmp_path)
    _, need, have, _ = _rows(cap, [_app("a", 30000)])["exec pool"]
    assert need <= have


def test_a_need_above_the_iram_only_part_is_charged_to_the_8_bit_heap_and_fails_above_the_bound(tmp_path):
    cap = _two_part_capacity(tmp_path)
    roomy = _two_part_capacity(tmp_path, exec_pool={"value": 100000, "source": "computed", "date": "2026-12-21"})
    apps = [_app("a", 30000), _app("b", 12288)]
    spilled = _rows(cap, apps)["internal RAM + arena"][1]
    assert spilled - _rows(roomy, apps)["internal RAM + arena"][1] == 12288
    rows = _rows(cap, apps)
    assert rows["exec pool overflow"][1] <= rows["exec pool overflow"][2]
    rows = _rows(cap, [_app("a", 36864 + 12288)])
    assert any(name.startswith("exec pool placement") for name in rows)


def test_a_boot_measured_with_the_pool_in_the_8_bit_heap_earns_its_block_back(tmp_path):
    baseline = {"internal_free": 50000, "apps": []}
    plain = _two_part_capacity(tmp_path, wifi_baseline=baseline)
    released = _two_part_capacity(
        tmp_path, wifi_baseline=baseline,
        exec_pool_8bit_released={"value": 65536, "source": "computed", "date": "2026-12-21"})
    ram = _rambudget()
    assert ram._boot_free(released) - ram._boot_free(plain) == 65536


def test_the_new_levers_are_decided_with_the_figures_the_spec_names():
    import yaml
    reclaim = yaml.safe_load(_show("boards/m5stack-core/ram_budget.yaml"))["reclaim"]
    for name in ("exec_pool_iram_only", "exec_staging", "remote_network_mode", "kconfig_choices"):
        assert reclaim[name]["decision"] == "adopted", name
        assert isinstance(reclaim[name]["bytes"], int), name
        assert reclaim[name]["bytes_source"] in ("map", "measured", "computed"), name
        assert reclaim[name]["cost"].strip() and reclaim[name]["reason"].strip(), name
    assert reclaim["kconfig_choices"]["bytes"] == 3372
    assert "station" in reclaim["remote_network_mode"]["reason"]
    assert reclaim["bala_heap_size"]["decision"] == "pending_board_run"
    assert "AC18" in reclaim["bala_heap_size"]["hook"]
    assert reclaim["task_stacks"]["decision"] == "adopted"
    assert reclaim["task_stacks"]["bytes"] == 20480 - 11264
    assert "uart_shell 20480 B -> 11264 B" in reclaim["task_stacks"]["reason"]
    manifest = yaml.safe_load(_show("apps/system/uart_shell/duneos.yaml"))
    assert manifest["stack_size"] == 11264


def test_the_m5_gate_carries_no_acknowledged_shortfall_and_the_remote_floors():
    import yaml
    raw = yaml.safe_load(_show("boards/m5stack-core/ram_budget.yaml"))
    assert not raw.get("known_shortfalls")
    floor = raw["network"]["floor"]
    assert floor["bala_remote_free_min"]["value"] == 32768
    assert floor["bala_remote_largest_min"]["value"] == 16384
    assert floor["idle_free_min"]["value"] >= 98304 and floor["sta_free_min"]["value"] >= 33792
    assert floor["sta_largest_min"]["value"] >= 16384


def test_the_idle_itemisation_names_the_heap_caps_both_figures_are_read_with():
    import sys
    import yaml
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    from dbt import netledger
    idle = yaml.safe_load(_show("boards/m5stack-core/ram_budget.yaml"))["idle_itemized"]
    assert "MALLOC_CAP_INTERNAL" in idle["heap_caps"] and "MALLOC_CAP_8BIT" in idle["heap_caps"]
    assert any("heap_caps" in e for e in netledger.idle_errors(dict(idle, heap_caps="")))
