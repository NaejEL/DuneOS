"""NET-RAM-01 AC2 — `dbt ram-ledger static` attributes a linker map to the network components.

The map and the capacity file are built under tmp_path; entry is `dbt.cli.main()` with
tools/ on sys.path, never `tools/dbt.py` (CLAUDE.md, LEG-38).
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builddir, cli, netledger  # noqa: E402

BLOB = "/idf/components/esp_wifi/lib/esp32s3/libnet80211.a"
KERNEL = "esp-idf/duneos_kernel/libduneos_kernel.a"

MAP = f"""\
Memory Configuration

Name             Origin             Length             Attributes
dram0_0_seg      0x3fc88000         0x00060000

Linker script and memory map

.iram0.text     0x40374404     0x1000
 .iram1.1       0x40374404       0x20 {BLOB}(ieee80211.o)
 .text.hot      0x40374424       0x30 esp-idf/lwip/liblwip.a(tcp.c.obj)

.dram0.data     0x3fc93600     0x5000
 .data.s_lock   0x3fc93d30        0x8 {KERNEL}(netmem.c.obj)
 .data.s_rec    0x3fc93d38      0x150 {KERNEL}(netmem.c.obj)
 .data.s_mux    0x3fc93e88        0x8 {KERNEL}(drv_wifi.c.obj)
 .dram1.pp      0x3fc93e90       0x40 {BLOB}(ppTask.o)

.dram0.bss      0x3fc98a88     0x9000
 .bss.s_pool
                0x3fc98a88      0x100 esp-idf/lwip/liblwip.a(memp.c.obj)
 .bss.s_table
                0x3fc98b88       0x10 {KERNEL}(netmem.c.obj)
 COMMON         0x3fc98b98       0x20 /idf/components/esp_event/libesp_event.a(default_event_loop.c.obj)

.flash.text     0x42000020    0x10000
 .text.big      0x42000020     0x9000 esp-idf/lwip/liblwip.a(api_lib.c.obj)
 .text.wifi     0x42009020      0x500 {BLOB}(wifi.o)
"""


def components():
    return netledger.load_components()


def attributed(text=MAP):
    return netledger.attribute(netledger.parse_map(text), components())


def test_dram_and_iram_input_sections_go_to_their_components():
    totals, unattributed = attributed()
    assert totals["wifi_blob"] == {"dram": 0x40, "iram": 0x20}
    assert totals["lwip"] == {"dram": 0x100, "iram": 0x30}
    assert totals["duneos_wifi_driver"]["dram"] == 8
    assert totals["esp_event"]["dram"] == 0x20
    assert unattributed == []


def test_an_archive_member_listed_twice_is_summed():
    totals, _ = attributed()
    assert totals["netmem_ledger"]["dram"] == 0x8 + 0x150 + 0x10


def test_flash_input_sections_are_not_internal_ram():
    totals, _ = attributed()
    assert totals["lwip"]["dram"] == 0x100                 # not the 0x9000 of .flash.text
    assert totals["wifi_blob"]["dram"] == 0x40             # not the 0x500 of the blob's flash text


def test_a_name_on_its_own_line_is_read_with_the_next_line():
    rows = netledger.parse_map(MAP)
    assert ("esp-idf/lwip/liblwip.a", "memp.c.obj", "dram", 0x100) in rows


def test_a_blob_archive_no_component_claims_is_reported():
    text = MAP + f"""\
.dram0.bss      0x3fc9a000     0x100
 .bss.new       0x3fc9a000       0x80 /idf/components/esp_wifi/lib/esp32s3/libnet80211x.a(a.o)
 .bss.fresh     0x3fc9a080       0x40 /idf/components/esp_wifi/lib/esp32s3/libwpa_new.a(b.o)
 .bss.other     0x3fc9a0c0       0x40 /idf/libfoo.a(c.o)
"""
    _, unattributed = attributed(text)
    names = sorted(Path(a).name for a, *_ in unattributed)
    assert names == ["libwpa_new.a"]                       # libfoo.a is nobody's business

    text = text.replace("libnet80211x.a", "libesp_wifi_future.a")
    _, unattributed = attributed(text)
    assert sorted(Path(a).name for a, *_ in unattributed) == ["libwpa_new.a"]


def test_the_components_file_names_every_scope_component():
    ids = {c["id"] for c in components()}
    assert {"wifi_blob", "esp_wifi", "lwip", "esp_netif", "esp_event", "duneos_wifi_driver",
            "netdev_registry", "socket_vfs_bridge", "dhcps_glue", "lwip_start", "soft_ap",
            "netmem_ledger", "tls_session", "mdns", "net_svc_daemons",
            "httpd_connection"} <= ids


# --- the CLI ------------------------------------------------------------------

def _figure(value, source="map"):
    return f"{{value: {value}, source: {source}, date: 2026-12-20, commit: abc1234}}"


def _capacity(static_lines: str) -> str:
    return f"""\
exec_pool: {{value: 65536, source: test, date: 2026-12-15}}
margins: {{internal: 8192, arena: 8192, exec: 4096}}
network:
  static:
{static_lines}"""


GOOD = _capacity("".join(
    f"    {c}:\n      dram: {_figure(v)}\n      iram: {_figure(i)}\n"
    for c, v, i in (("wifi_blob", 0x40, 0x20), ("lwip", 0x100, 0x30),
                    ("duneos_wifi_driver", 8, 0), ("esp_event", 0x20, 0),
                    ("netmem_ledger", 0x168, 0))))


def _run(tmp_path, monkeypatch, capsys, *, map_text=MAP, capacity=GOOD, check=True):
    root = tmp_path / "root"
    (root / "boards" / "b").mkdir(parents=True, exist_ok=True)
    if capacity is not None:
        (root / "boards" / "b" / "ram_budget.yaml").write_text(capacity, encoding="utf-8")
    build = tmp_path / "build-b"
    build.mkdir(exist_ok=True)
    (build / "duneos.map").write_text(map_text, encoding="utf-8")
    monkeypatch.setattr(netledger, "DUNEOS_ROOT", root)
    monkeypatch.setattr(builddir, "kernel_build_dir", lambda board, variant=None: build)
    argv = ["ram-ledger", "static", "--board", "b"] + (["--check"] if check else [])
    with pytest.raises(SystemExit) as exc:
        cli.main(argv)
    return exc.value.code, capsys.readouterr().out


def test_static_prints_each_component_and_passes_within_the_recorded_figures(
        tmp_path, monkeypatch, capsys):
    rc, out = _run(tmp_path, monkeypatch, capsys)
    assert rc == 0
    assert "netmem_ledger" in out and "360" in out          # 8 + 0x150 + 0x10


def test_check_fails_when_a_component_exceeds_its_recorded_value(tmp_path, monkeypatch, capsys):
    grown = MAP.replace(".data.s_rec    0x3fc93d38      0x150", ".data.s_rec    0x3fc93d38      0x350")
    rc, out = _run(tmp_path, monkeypatch, capsys, map_text=grown)
    assert rc == 1
    assert "netmem_ledger.dram" in out and "exceeds" in out


def test_check_allows_growth_within_the_tolerance(tmp_path, monkeypatch, capsys):
    grown = MAP.replace(".data.s_rec    0x3fc93d38      0x150",
                        f".data.s_rec    0x3fc93d38      {hex(0x150 + netledger.TOLERANCE)}")
    rc, _ = _run(tmp_path, monkeypatch, capsys, map_text=grown)
    assert rc == 0
    grown = MAP.replace(".data.s_rec    0x3fc93d38      0x150",
                        f".data.s_rec    0x3fc93d38      {hex(0x150 + netledger.TOLERANCE + 1)}")
    rc, _ = _run(tmp_path, monkeypatch, capsys, map_text=grown)
    assert rc == 1


def test_check_fails_on_an_unattributed_blob_input(tmp_path, monkeypatch, capsys):
    extra = MAP + f"""\
.dram0.bss      0x3fc9a000     0x100
 .bss.new       0x3fc9a000       0x80 /idf/components/esp_wifi/lib/esp32s3/libwpa_new.a(a.o)
"""
    rc, out = _run(tmp_path, monkeypatch, capsys, map_text=extra)
    assert rc == 1
    assert "unattributed blob input libwpa_new.a" in out


def test_check_fails_when_the_board_has_no_network_static_record(tmp_path, monkeypatch, capsys):
    rc, out = _run(tmp_path, monkeypatch, capsys,
                   capacity="exec_pool: {value: 1, source: t, date: 2026-12-20}\n")
    assert rc == 1
    assert "no network.static record" in out

    rc, out = _run(tmp_path, monkeypatch, capsys, capacity=None)
    assert rc == 1
    assert "no network.static record" in out


def test_without_check_a_missing_record_is_not_an_error(tmp_path, monkeypatch, capsys):
    rc, _ = _run(tmp_path, monkeypatch, capsys, capacity=None, check=False)
    assert rc == 0


def test_an_estimate_is_not_compared_with_a_map(tmp_path, monkeypatch, capsys):
    estimated = GOOD.replace("source: map", "source: estimate").replace(
        "commit: abc1234", "basis: stand-in")
    grown = MAP.replace(".data.s_rec    0x3fc93d38      0x150", ".data.s_rec    0x3fc93d38      0x950")
    rc, _ = _run(tmp_path, monkeypatch, capsys, map_text=grown, capacity=estimated)
    assert rc == 0


def test_a_missing_map_is_an_error_naming_the_build_command(tmp_path, monkeypatch, capsys):
    (tmp_path / "build-b").mkdir()
    monkeypatch.setattr(netledger, "DUNEOS_ROOT", tmp_path / "root")
    monkeypatch.setattr(builddir, "kernel_build_dir", lambda board, variant=None: tmp_path / "build-b")
    with pytest.raises(SystemExit) as exc:
        cli.main(["ram-ledger", "static", "--board", "b"])
    assert exc.value.code == 2
    assert "dbt flash kernel --build-only" in capsys.readouterr().out
