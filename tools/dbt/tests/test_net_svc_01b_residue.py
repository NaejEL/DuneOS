"""NET-SVC-01B: the itemised residue of the first WiFi use, what the driver release gives back, and
the corrected AC32 board scripts. Reads the git index, never the working tree (LEG-38).
"""

import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import shell  # noqa: E402

SPEC = "specs/SPEC-net-svc-01b-board-run-corrections.md"
SPEC_01 = "specs/SPEC-net-svc-01-network-mode-and-web-services.md"
LEDGER = "boards/m5stack-cardputer/ram_budget.yaml"
HAL_WIFI = "arch/xtensa_esp32s3/hal/hal_wifi.c"
SHARED = "arch/xtensa_esp32s3/hal/wifi_shared.h"
MEASURED_RESIDUE = 12780


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _table() -> dict[str, int]:
    text = _show(SPEC)
    section = text.split("### AC1", 1)[1].split("### AC3", 1)[0]
    rows = {}
    for line in section.splitlines():
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cells) == 4 and re.fullmatch(r"\**\d+\**", cells[1]):
            rows[cells[0]] = int(cells[1].strip("*"))
    return rows


def _tmpfs_chunk_bytes() -> int:
    header = _show("kernel/duneos_kernel/include/duneos/tmpfs_store.h")
    return int(re.search(r"#define TMPFS_CHUNK_BYTES\s+(\d+)u", header).group(1))


def _tmpfs_chunk_bytes_32bit() -> int:
    header = _show("kernel/duneos_kernel/include/duneos/tmpfs_store.h")
    data = int(re.search(r"#define TMPFS_CHUNK_DATA\s+\(TMPFS_CHUNK_BYTES - (\d+)u\)", header).group(1))
    return 4 + (_tmpfs_chunk_bytes() - data)


def test_the_hostapd_state_file_is_one_chunk_and_is_never_unlinked():
    conf = _show("sdk/net/include/duneos/hostapd_conf.h")
    state_max = int(re.search(r"#define HOSTAPD_STATE_MAX\s+(\d+)", conf).group(1))
    assert state_max <= _tmpfs_chunk_bytes() - 8
    assert "publish(h);" in _show("apps/system/hostapd/hostapd_core.c").split("void hostapd_init(", 1)[1].split("}", 1)[0]
    ls = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "apps/system/hostapd"],
                        capture_output=True, text=True, check=True).stdout.split()
    for path in ls:
        if path.endswith((".c", ".h")):
            assert not re.search(r"\b(unlink|remove)\s*\(", _show(path)), path


def test_the_remainder_row_is_labelled_residual_not_proven():
    section = _show(SPEC).split("### AC1", 1)[1].split("### AC3", 1)[0]
    row = next(l for l in section.splitlines() if l.startswith("| Unattributed remainder"))
    assert "residual" in row and "not proven" in row


def test_the_itemised_holders_sum_to_the_measured_residue():
    rows = _table()
    total = [v for k, v in rows.items() if k.startswith("**Sum")]
    parts = [v for k, v in rows.items() if not k.startswith("**Sum")]
    assert len(parts) == 5 and total == [MEASURED_RESIDUE]
    assert sum(parts) == MEASURED_RESIDUE


def test_the_ledger_rows_of_the_table_are_the_measured_ones():
    permanent = yaml.safe_load(_show(LEDGER))["network"]["permanent"]
    parts = list(_table().values())
    assert parts[0] == permanent["lwip_tcpip_thread"]["value"]
    assert parts[1] == permanent["nvs_and_event_loop"]["value"]
    slot = 608 + 4
    assert parts[2] == slot
    assert parts[3] == _tmpfs_chunk_bytes_32bit() + 4


def test_the_restated_criterion_is_what_stays_after_the_freed_row():
    rows = list(_table().values())
    kept = rows[0] + rows[2] + rows[3] + rows[4]
    assert f"{kept} B" in _show(SPEC_01)
    assert f"{rows[0]} + {rows[2]} + {rows[3]} + {rows[4]} = {kept} B" in _show(SPEC)


def test_the_driver_release_gives_back_what_the_init_started():
    src = _show(HAL_WIFI)
    init = src.split("int hal_wifi_init(", 1)[1].split("\n}\n", 1)[0]
    deinit = src.split("int hal_wifi_deinit(", 1)[1].split("\n}\n", 1)[0]
    assert "wifi_shared_up(" in init and "nvs_flash_init" not in init
    assert "wifi_shared_down(" in deinit
    assert deinit.index("esp_wifi_deinit") < deinit.index("wifi_shared_down")
    assert "esp_event_loop_delete_default" in src and "nvs_flash_deinit" in src


def test_a_loop_the_bring_up_did_not_create_is_not_deleted():
    header = _show(SHARED)
    assert "-EEXIST" in header and "s_shared_loop_owned" in header
    assert "if (s_shared_loop_owned)" in header


def test_the_host_cases_exist_in_the_wifi_driver_suite():
    suite = _show("tests/host/test_drv_wifi.c")
    for name in ("test_shared_up_down_up_starts_and_stops_each_service_once_per_cycle",
                 "test_shared_a_second_up_or_down_does_nothing",
                 "test_shared_a_loop_somebody_else_made_is_left_in_place",
                 "test_shared_the_handler_registers_once_only_with_a_callback_on_a_live_loop",
                 "test_shared_a_failed_register_is_retried_and_a_foreign_loop_keeps_its_handler"):
        assert re.search(rf"^\s+{name}\(\);", suite, re.M), name


def _steps(tmp_path, name):
    copy = tmp_path / name
    copy.write_text(_show(f"tests/board/{name}"))
    return shell.parse_script(copy)


def test_the_ac32_station_script_names_the_interface_and_runs_one_web_hello_at_a_time(tmp_path):
    steps = _steps(tmp_path, "net_svc_ac32_tembed.yaml")
    cmds = [s["command"] for s in steps if s["kind"] == "run"]
    assert "ifup -n -a" not in cmds
    assert "ifup -n -i /data/network/interfaces ap0" in cmds
    starts = [c for c in cmds if c.startswith("web_hello")]
    quiet = " > /dev/null 2>&1 &"
    assert starts == ["web_hello" + quiet, "web_hello -p ap0:8080" + quiet, "web_hello" + quiet]
    seen = []
    for c in cmds:
        if c.startswith("web_hello"):
            assert not seen or seen[-1] == "killall web_hello"
            seen.append(c)
        elif c == "killall web_hello":
            assert seen and seen[-1].startswith("web_hello")
            seen.append(c)
    assert seen.count("killall web_hello") == 2


def test_the_ac32_peer_script_waits_for_the_ap0_phase(tmp_path):
    steps = _steps(tmp_path, "net_svc_ac32_peer.yaml")
    i80 = next(i for i, s in enumerate(steps)
               if s["kind"] == "run" and s["command"].endswith("192.168.5.1/"))
    i8080 = next(i for i, s in enumerate(steps)
                 if s["kind"] == "run" and s["command"].endswith("192.168.5.1:8080/"))
    gap = sum(s["seconds"] for s in steps[i80:i8080] if s["kind"] == "sleep")
    assert gap >= 40
