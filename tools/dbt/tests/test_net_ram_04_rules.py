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
    overlay = _show("sdkconfig.net-ram-probe")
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


def test_an_exec_need_inside_the_iram_only_part_spills_nothing():
    have, spill = _rambudget()._exec_capacity(_capacity(), 30000)
    assert (have, spill) == (36864 + 12288, 0)


def test_an_exec_need_above_the_iram_only_part_is_charged_to_dram_up_to_the_bound():
    budget = _rambudget()
    have, spill = budget._exec_capacity(_capacity(), 36864 + 5000)
    assert spill == 5000 and have == 36864 + 12288
    have, spill = budget._exec_capacity(_capacity(), 36864 + 20000)
    assert spill == 12288
    assert 36864 + 20000 > have


def test_a_board_with_no_overflow_figure_keeps_one_pool_and_spills_nothing():
    budget = _rambudget()
    assert budget._exec_capacity(_capacity(exec_overflow_max=None), 50000) == (36864, 0)
    assert budget._exec_capacity(_capacity(exec_pool=None), 1) == (None, 0)
