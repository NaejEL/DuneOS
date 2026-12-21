"""Rules the BALA-NET-01 changes rest on, read from the tracked tree (the git index)."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_the_heap_block_tracing_is_compiled_only_in_the_probe_build():
    sources = _show("kernel/duneos_kernel/sources.cmake")
    at = sources.index("heap_blocks_probe.c")
    guard = sources[sources.rindex("if(", 0, at):at]
    assert 'NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL ""' in guard
    assert sources.count("heap_blocks") == 2
    overlay = _show("sdkconfig.net-ram-probe")
    assert "CONFIG_HEAP_TRACING_STANDALONE=y" in overlay
    assert "HEAP_TRACING" not in _show("sdkconfig.defaults")


def test_every_caller_of_the_heap_block_log_sits_behind_the_probe_switch():
    for path in ("kernel/duneos_boot/duneos_boot.c", "kernel/duneos_kernel/src/supervisor.c",
                 "kernel/duneos_kernel/src/drivers/net/drv_wifi.c"):
        text = _show(path)
        for m in re.finditer(r"duneos_heap_blocks_(?:log|start)\(|heap_blocks_probe\.h", text):
            opener = text.rfind("#if", 0, m.start())
            closer = text.rfind("#endif", 0, m.start())
            assert opener > closer, (path, m.group(0))
            assert text.startswith("#ifdef CONFIG_DUNEOS_HEAP_REGION_DUMP", opener), (path, m.group(0))


def test_the_new_kernel_units_are_in_the_source_list():
    sources = _show("kernel/duneos_kernel/sources.cmake")
    for unit in ("src/app_logline.c", "src/thread_place.c"):
        assert f'"{unit}"' in sources, unit


def test_bala_asks_for_a_priority_and_the_other_core_and_the_kernel_bounds_it():
    run = _show("apps/user/bala/bala_run.c")
    assert "bala_place_thread(&a)" in run
    sup = _show("kernel/duneos_kernel/src/supervisor.c")
    assert "(int)osal_max_priority() - 2" in sup


def test_a_resident_service_does_not_write_the_flash_log_for_a_failed_sntp():
    daemon = _show("apps/system/wifi_daemon/wifi_daemon.c")
    assert 'DLOGW_SD("sntp %s failed' in daemon
    assert 'DLOGW("sntp' not in daemon


def test_the_app_libc_layout_records_where_schedparam_sits():
    layout = _show("tools/dbt/libc_layout.json")
    assert layout.count('"pthread_attr_t_schedparam"') == 2
