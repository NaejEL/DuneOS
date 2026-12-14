"""DBT-FLASH-01 — the one port resolver, and the commands that share it.

Ports are faked (`PortRecord`, `_comports`): no hardware, no pyserial, no real
/dev, no esptool. The command tests enter through `dbt.cli.main` and record
every subprocess argv.
"""

import json
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, flashimg, kernel, serial_ports as SP, system  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402

ROM = (0x303A, 0x0009)
JTAG = (0x303A, 0x1001)
CDC = (0x303A, 0x4DAE)
ROM_FLAGS = ["--before", "no-reset", "--after", "watchdog-reset"]
BYID = "/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit-if00"


def _rec(device, ids=(None, None), by_id=None):
    return SP.PortRecord(device, ids[0], ids[1], by_id=by_id)


def _resolve(records, cli_port=None, file_port=None, env_port=None, os_name="posix"):
    return SP.resolve_port(records, cli_port, file_port, env_port, os_name)


def test_stale_absent_port_is_replaced_by_the_rom_device():
    res = _resolve([_rec("/dev/ttyACM1", ROM)], file_port="/dev/ttyACM0")
    assert res.refusal is None
    assert res.device == "/dev/ttyACM1"
    assert res.cls == "rom-download"
    assert res.reset_args() == ROM_FLAGS


def test_usb_serial_jtag_alone_uses_the_default_reset():
    res = _resolve([_rec("/dev/ttyACM0", JTAG)], file_port="/dev/ttyACM0")
    assert res.cls == "usb-serial-jtag"
    assert res.reset_args() == []


def test_cdc_alone_is_refused_with_the_reboot_download_instruction():
    res = _resolve([_rec("/dev/ttyACM0", CDC)], file_port="/dev/ttyACM0")
    assert res.device is None
    assert "reboot download" in res.refusal


def test_two_rom_devices_are_refused_and_both_listed():
    res = _resolve([_rec("/dev/ttyACM0", ROM), _rec("/dev/ttyACM1", ROM)])
    assert res.device is None
    assert "/dev/ttyACM0" in res.refusal and "/dev/ttyACM1" in res.refusal
    assert "303a:0009" in res.refusal


def test_missing_configured_port_with_two_candidates_is_refused():
    res = _resolve([_rec("/dev/ttyACM0", JTAG), _rec("/dev/ttyACM1", JTAG)],
                   file_port="/dev/ttyUSB9")
    assert res.device is None
    assert "/dev/ttyACM0" in res.refusal and "/dev/ttyACM1" in res.refusal
    assert "303a:1001" in res.refusal


def test_explicit_listed_port_is_used_as_given_with_its_own_flags():
    recs = [_rec("/dev/ttyACM0", ROM), _rec("/dev/ttyACM1", JTAG)]
    jtag = _resolve(recs, cli_port="/dev/ttyACM1", file_port="/dev/ttyACM0")
    assert (jtag.device, jtag.reset_args()) == ("/dev/ttyACM1", [])
    rom = _resolve(recs, cli_port="/dev/ttyACM0")
    assert (rom.device, rom.reset_args()) == ("/dev/ttyACM0", ROM_FLAGS)


def test_explicit_unlisted_port_keeps_todays_behaviour():
    res = _resolve([_rec("/dev/ttyACM0", ROM)], cli_port="/dev/ttyUSB7")
    assert (res.device, res.reset_args(), res.refusal) == ("/dev/ttyUSB7", [], None)


def test_by_id_alias_is_preferred_and_configured_alias_resolves_to_it():
    recs = [_rec("/dev/ttyACM1", ROM, by_id=BYID)]
    auto = _resolve(recs, file_port="/dev/ttyACM0")
    assert auto.device == BYID
    assert any(BYID in n for n in auto.notes)
    pinned = _resolve(recs, file_port=BYID)
    assert pinned.device == BYID
    assert pinned.reset_args() == ROM_FLAGS


def test_by_id_lookup_is_injected(monkeypatch):
    monkeypatch.setattr(SP, "_comports", lambda: [
        SimpleNamespace(device="/dev/ttyACM1", vid=0x303A, pid=0x0009,
                        serial_number="AB:CD")])
    recs = SP.list_records(by_id={"/dev/ttyACM1": BYID})
    assert recs == [SP.PortRecord("/dev/ttyACM1", 0x303A, 0x0009, "AB:CD", BYID)]


def test_windows_com_port_is_matched_case_insensitively():
    recs = [_rec("COM13", ROM), _rec("COM7")]
    res = _resolve(recs, file_port="com13", os_name="nt")
    assert res.device == "COM13"
    assert res.reset_args() == ROM_FLAGS


def test_non_espressif_configured_port_is_kept():
    res = _resolve([_rec("/dev/ttyUSB0", (0x10C4, 0xEA60))], file_port="/dev/ttyUSB0")
    assert (res.device, res.reset_args()) == ("/dev/ttyUSB0", [])


def test_nothing_attached_and_nothing_configured_resolves_to_nothing():
    res = _resolve([])
    assert (res.device, res.refusal) == (None, None)


class _Recorder:
    def __init__(self, returncodes=None):
        self.cmds = []
        self.returncodes = returncodes or {}

    def __call__(self, cmd, **kw):
        self.cmds.append(list(cmd))
        rc = next((v for k, v in self.returncodes.items() if k in cmd), 0)
        return SimpleNamespace(returncode=rc, stdout="", stderr="")

    def esptool(self):
        return [c for c in self.cmds if c and c[0] == "esptool"]


def _ports(monkeypatch, tmp_path, records, file_port=None):
    monkeypatch.setattr(SP, "_comports", lambda: [
        SimpleNamespace(device=d, vid=v, pid=p, serial_number=None)
        for d, v, p in records])
    monkeypatch.setattr(SP, "_by_id_map", lambda: {})
    port_file = tmp_path / ".duneos_port"
    if file_port:
        port_file.write_text(file_port + "\n")
    monkeypatch.setattr(SP, "_PORT_FILE", port_file)
    monkeypatch.delenv("DUNEOS_PORT", raising=False)


def _system_flash(monkeypatch, tmp_path, rec, ready=lambda device: True):
    for mod in (flashimg, system, cli):
        monkeypatch.setattr(mod, "DUNEOS_ROOT", tmp_path)
    board_dir = tmp_path / "boards" / "m5stack-cardputer"
    board_dir.mkdir(parents=True)
    board_dir.joinpath("board.yaml").write_text(
        (REPO_ROOT / "boards" / "m5stack-cardputer" / "board.yaml").read_text())
    (tmp_path / ".duneos_board").write_text("m5stack-cardputer\n")
    monkeypatch.setattr(flashimg, "_get_board_name", lambda: "m5stack-cardputer")
    monkeypatch.setattr(flashimg, "_stage", lambda *a, **kw: 0)
    monkeypatch.setattr(flashimg, "_get_sysbin_size", lambda b: 1 << 20)
    monkeypatch.setattr(flashimg, "_get_sysbin_offset", lambda b: 0x190000)
    monkeypatch.setattr(flashimg, "_app_offset", lambda b: 0x10000)
    monkeypatch.setattr(flashimg, "_local_kernel_version", lambda: "v-local")
    monkeypatch.setattr(flashimg, "_find_esptool", lambda: "esptool")

    def image(staging, out_path, *a, **kw):
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_bytes(b"\0")

    monkeypatch.setattr(flashimg, "_create_image", image)
    monkeypatch.setattr(flashimg.subprocess, "run", rec)
    monkeypatch.setattr(SP, "wait_for_port", ready)
    cli.main(["system", "flash", "--no-build", "--profile", "cardputer-recovery"])


def test_system_flash_read_and_write_share_port_and_flags(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path,
           [("/dev/ttyACM1", *ROM)], file_port="/dev/ttyACM0")
    rec = _Recorder()
    _system_flash(monkeypatch, tmp_path, rec)
    read, write = rec.esptool()
    i = read.index("read_flash")
    j = write.index("write_flash")
    assert read[i - 4:i] == ["--before", "no-reset", "--after", "no-reset"]
    assert read[1:3] == write[1:3] == ["--port", "/dev/ttyACM1"]
    assert write[j - 4:j] == ROM_FLAGS


def test_system_flash_writes_even_when_the_staleness_read_fails(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path, [("/dev/ttyACM1", *ROM)], file_port="/dev/ttyACM1")
    rec = _Recorder({"read_flash": 2})
    _system_flash(monkeypatch, tmp_path, rec)
    assert [c for c in rec.esptool() if "write_flash" in c]


def test_system_flash_on_cdc_only_invokes_no_esptool(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path, [("/dev/ttyACM0", *CDC)], file_port="/dev/ttyACM0")
    rec = _Recorder()
    with pytest.raises(SystemExit) as exc:
        _system_flash(monkeypatch, tmp_path, rec)
    assert "reboot download" in str(exc.value)
    assert rec.cmds == []


def test_explicit_cdc_port_with_another_rom_device_is_refused():
    recs = [_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", ROM)]
    res = _resolve(recs, cli_port="/dev/ttyACM0")
    assert res.device is None
    assert "reboot download" in res.refusal


def test_explicit_cdc_port_alone_is_refused():
    res = _resolve([_rec("/dev/ttyACM0", CDC)], cli_port="/dev/ttyACM0")
    assert res.device is None
    assert "reboot download" in res.refusal


@pytest.mark.parametrize("records, file_port, listed", [
    ([("/dev/ttyACM0", *ROM), ("/dev/ttyACM1", *ROM)], None,
     ("/dev/ttyACM0", "/dev/ttyACM1")),
    ([("/dev/ttyACM0", *JTAG), ("/dev/ttyACM1", *JTAG)], "/dev/ttyUSB9",
     ("/dev/ttyACM0", "/dev/ttyACM1")),
])
@pytest.mark.parametrize("command", ["kernel", "system"])
def test_ambiguous_ports_build_no_esptool_command(monkeypatch, tmp_path, records,
                                                  file_port, listed, command):
    _ports(monkeypatch, tmp_path, records, file_port=file_port)
    rec = _Recorder()
    with pytest.raises(SystemExit) as exc:
        if command == "system":
            _system_flash(monkeypatch, tmp_path, rec)
        else:
            _flash_kernel(monkeypatch, tmp_path, [])
    assert all(dev in str(exc.value) for dev in listed)
    assert rec.cmds == []


def _flash_kernel(monkeypatch, tmp_path, argv):
    build = tmp_path / "build"
    build.mkdir()
    (build / "flash_args").write_text("0x0 bootloader.bin\n")
    (build / "flasher_args.json").write_text(
        json.dumps({"extra_esptool_args": {"chip": "esp32s3"}}))
    monkeypatch.setattr(kernel, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(kernel, "_IDF_FILE", tmp_path / ".duneos_idf")
    monkeypatch.setattr(kernel, "ensure_board", lambda c: "m5stack-cardputer")
    monkeypatch.setattr(kernel, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(kernel, "enforce_sdkconfig", lambda *a: None)
    monkeypatch.setattr(kernel, "get_board_plugin",
                        lambda: (ESP_IDF, "xtensa", "esp32s3", {}))
    monkeypatch.setattr(kernel, "ensure_port",
                        lambda c: (_ for _ in ()).throw(AssertionError("prompted")))
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: tmp_path)
    monkeypatch.setattr(flashimg, "_find_esptool", lambda: "esptool")
    rec = _Recorder()
    idf_args = []
    monkeypatch.setattr(ESP_IDF.subprocess, "run", rec)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda root, args: idf_args.append(args) or 0)
    cli.main(["flash", "kernel", "--flash-only", *argv])
    return rec, idf_args


def test_flash_kernel_uses_the_shared_resolver_for_a_rom_port(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path,
           [("/dev/ttyACM1", *ROM)], file_port="/dev/ttyACM0")
    rec, idf_args = _flash_kernel(monkeypatch, tmp_path, [])
    (cmd,) = rec.cmds
    j = cmd.index("write_flash")
    assert cmd[cmd.index("--port") + 1] == "/dev/ttyACM1"
    assert cmd[j - 4:j] == ROM_FLAGS
    assert idf_args == []


def test_flash_kernel_keeps_idf_py_on_usb_serial_jtag(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path, [("/dev/ttyACM0", *JTAG)], file_port="/dev/ttyACM0")
    rec, idf_args = _flash_kernel(monkeypatch, tmp_path, [])
    assert rec.cmds == []
    assert idf_args == [["-p", "/dev/ttyACM0", "flash"]]


def test_flash_kernel_takes_an_explicit_port(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path,
           [("/dev/ttyACM0", *ROM), ("/dev/ttyACM1", *JTAG)])
    rec, idf_args = _flash_kernel(monkeypatch, tmp_path, ["--port", "/dev/ttyACM1"])
    assert idf_args == [["-p", "/dev/ttyACM1", "flash"]]


CDC_JTAG = [("/dev/ttyACM0", *CDC), ("/dev/ttyACM1", *JTAG)]


def test_listed_cdc_configured_port_is_refused_not_swapped_for_jtag():
    recs = [_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", JTAG)]
    res = _resolve(recs, file_port="/dev/ttyACM0")
    assert res.device is None
    assert "reboot download" in res.refusal


def test_listed_cdc_configured_port_via_env_is_refused_with_a_rom_attached():
    recs = [_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", ROM)]
    res = _resolve(recs, env_port="/dev/ttyACM0")
    assert res.device is None
    assert "reboot download" in res.refusal


@pytest.mark.parametrize("command", ["kernel", "system"])
def test_cdc_configured_with_jtag_attached_invokes_no_esptool(monkeypatch, tmp_path,
                                                              command):
    _ports(monkeypatch, tmp_path, CDC_JTAG, file_port="/dev/ttyACM0")
    rec = _Recorder()
    with pytest.raises(SystemExit) as exc:
        if command == "system":
            _system_flash(monkeypatch, tmp_path, rec)
        else:
            _flash_kernel(monkeypatch, tmp_path, [])
    assert "reboot download" in str(exc.value)
    assert rec.cmds == []


def test_configured_absent_port_with_one_rom_picks_it():
    res = _resolve([_rec("/dev/ttyACM1", ROM)], file_port="/dev/ttyACM0")
    assert (res.device, res.cls) == ("/dev/ttyACM1", "rom-download")


def test_detection_with_cdc_and_jtag_refuses_naming_both():
    res = _resolve([_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", JTAG)])
    assert res.device is None
    assert "/dev/ttyACM0" in res.refusal and "/dev/ttyACM1" in res.refusal
    assert "--port" in res.refusal and "reboot download" in res.refusal


def test_detection_with_one_jtag_picks_it():
    res = _resolve([_rec("/dev/ttyACM1", JTAG)])
    assert (res.device, res.cls) == ("/dev/ttyACM1", "usb-serial-jtag")


def test_wait_for_port_returns_once_the_path_reappears():
    clock = [0.0]

    def sleep(s):
        clock[0] += s

    assert SP.wait_for_port("/dev/ttyACM1", can_open=lambda d: clock[0] >= 0.5,
                            sleep=sleep, monotonic=lambda: clock[0])
    assert clock[0] == pytest.approx(0.5)


def test_wait_for_port_gives_up_at_the_bound():
    clock = [0.0]

    def sleep(s):
        clock[0] += s

    assert not SP.wait_for_port("/dev/ttyACM1", can_open=lambda d: False,
                                sleep=sleep, monotonic=lambda: clock[0])
    assert 5.0 <= clock[0] < 5.2


def test_system_flash_writes_only_after_the_rom_device_reappears(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path, [("/dev/ttyACM1", *ROM)], file_port="/dev/ttyACM1")
    rec = _Recorder()
    waited = []

    def ready(device):
        assert any("read_flash" in c for c in rec.cmds)
        assert not any("write_flash" in c for c in rec.cmds)
        waited.append(device)
        return True

    _system_flash(monkeypatch, tmp_path, rec, ready)
    assert waited == ["/dev/ttyACM1"]
    assert "write_flash" in rec.esptool()[-1]


def test_system_flash_stops_without_writing_when_the_port_never_returns(monkeypatch,
                                                                         tmp_path):
    _ports(monkeypatch, tmp_path, [("/dev/ttyACM1", *ROM)], file_port="/dev/ttyACM1")
    rec = _Recorder()
    with pytest.raises(SystemExit) as exc:
        _system_flash(monkeypatch, tmp_path, rec, lambda device: False)
    assert exc.value.code != 0
    assert "/dev/ttyACM1" in str(exc.value)
    assert not any("write_flash" in c for c in rec.cmds)
