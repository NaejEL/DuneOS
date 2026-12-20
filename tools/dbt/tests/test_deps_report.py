"""WIFI-BLOB-01 AC4 — the map parse and the import grouping, on constructed inputs."""

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import deps  # noqa: E402

MAP = """Archive member included to satisfy reference by file (symbol)

esp-idf/esp_event/libesp_event.a(esp_event.c.obj)
                              esp-idf/x/libx.a(y.c.obj) (esp_event_loop_create)

Linker script and memory map

.iram0.text     0x40374404     0xf1e3
 *(.iram1 .iram1.*)
 .iram1.1       0x40374408       0x44 esp-idf/esp_wifi/libesp_wifi.a(esp_adapter.c.obj)
.flash.text     0x42000020    0xce0b6
 .text.wifi_init
                0x42000020      0x2bd esp-idf/esp_wifi/libesp_wifi.a(wifi_init.c.obj)
 .text.ev       0x420002e0       0xaf esp-idf/esp_event/libesp_event.a(esp_event.c.obj)
 .text.ev2      0x42000390       0x10 esp-idf/esp_event/libesp_event.a(esp_event.c.obj)
 .text.zero     0x420003a0        0x0 esp-idf/esp_event/libesp_event.a(esp_event.c.obj)
 .text.own      0x420003a0       0x20 esp-idf/duneos_kernel/libduneos_kernel.a(hal_wifi.c.obj)
.dram0.bss      0x3fc98918     0x91e8
 .bss.q         0x3fc98918        0x8 /sdk/components/esp_wifi/lib/esp32s3/libpp.a(pp.o)
 *fill*         0x3fc98920        0x4
.debug_info     0x00000000     0x1000
 .debug_info    0x00000000      0x100 esp-idf/esp_wifi/libesp_wifi.a(wifi_init.c.obj)
"""


def test_parse_map_reads_both_input_line_shapes_and_skips_debug():
    rows = deps.parse_map(MAP)
    assert ("esp-idf/esp_wifi/libesp_wifi.a", "esp_adapter.c.obj", "iram", 0x44) in rows
    assert ("esp-idf/esp_wifi/libesp_wifi.a", "wifi_init.c.obj", "flash", 0x2bd) in rows
    assert all(region in deps.REGIONS for _a, _m, region, _s in rows)
    assert not any(size == 0 for *_x, size in rows)
    assert len(rows) == 6


def test_per_archive_adds_members_by_region():
    totals = deps.by_basename(deps.per_archive(deps.parse_map(MAP)))
    assert totals["libesp_event.a"] == {"flash": 0xaf + 0x10, "dram": 0, "iram": 0}
    assert totals["libesp_wifi.a"] == {"flash": 0x2bd, "dram": 0, "iram": 0x44}
    assert totals["libpp.a"]["dram"] == 8


def test_blob_archives_are_found_by_their_sdk_directory():
    assert deps.is_blob_archive("/sdk/components/esp_wifi/lib/esp32s3/libpp.a")
    assert not deps.is_blob_archive("esp-idf/esp_wifi/libesp_wifi.a")


def test_member_bytes_names_the_wrapper_objects():
    got = deps.member_bytes(deps.parse_map(MAP), "libesp_wifi.a", deps.WRAPPER_OBJECTS)
    assert set(got) == {"wifi_init", "esp_adapter"}
    assert got["esp_adapter"]["iram"] == 0x44


def test_imports_are_grouped_with_libc_first_then_adapter_then_rom():
    groups = deps.classify_imports(
        {"memcpy", "g_wifi_osi_funcs", "ets_delay_us", "esp_event_post", "__adddf3"},
        libc={"memcpy", "ets_delay_us", "__adddf3"}, rom={"ets_delay_us", "memcpy", "ets_x"})
    assert groups["libc/libgcc"] == ["__adddf3", "ets_delay_us", "memcpy"]
    assert groups["adapter-table"] == ["g_wifi_osi_funcs"]
    assert groups["ROM-resolved"] == []
    assert groups["SDK-source"] == ["esp_event_post"]
    rom_only = deps.classify_imports({"ets_x"}, libc=set(), rom={"ets_x"})
    assert rom_only["ROM-resolved"] == ["ets_x"]


def test_nm_and_ld_parsers():
    nm = "libpp.a:pp.o:                 U memcpy\nlibpp.a:pp.o: 00000000 T pp_init\n"
    assert deps.parse_nm_names(nm, "U") == {"memcpy"}
    assert deps.parse_nm_names(nm, "T") == {"pp_init"}
    ld = "PROVIDE ( ets_delay_us = 0x40000600 );\nr_foo = 0x40001000;\n"
    assert deps.parse_rom_ld(ld) == {"ets_delay_us", "r_foo"}


def test_adapter_member_count():
    header = ("typedef struct wifi_osi_funcs_t {\n    int32_t _version;\n"
              "    void (*_a)(int x);\n    int (* _b)(void);\n"
              "    int (* _c)(int, int (* cb)(int));\n} wifi_osi_funcs_t;\n")
    assert deps.count_adapter_members(header) == 3


def test_format_prints_zero_for_an_absent_archive():
    lines = deps.format_sizes({}, ["libesp_event.a"])
    assert lines[-1].split() == ["libesp_event.a", "0", "0", "0"]
