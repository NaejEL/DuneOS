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

from dbt import board_reset as BR  # noqa: E402
from dbt import cli, constants, flashimg, kernel, serial_ports as SP, system  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402
from dbt.toolchain import _esp_idf_env as ESP_IDF_ENV  # noqa: E402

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


def test_usb_serial_jtag_alone_uses_the_default_reset_before_and_a_watchdog_reset_after():
    res = _resolve([_rec("/dev/ttyACM0", JTAG)], file_port="/dev/ttyACM0")
    assert res.cls == "usb-serial-jtag"
    assert res.reset_args() == ["--after", "watchdog-reset"]


def test_cdc_alone_is_returned_as_the_board_to_recover():
    res = _resolve([_rec("/dev/ttyACM0", CDC)], file_port="/dev/ttyACM0")
    assert (res.device, res.cls, res.refusal) == ("/dev/ttyACM0", "duneos-cdc", None)
    assert res.record.device == "/dev/ttyACM0"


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
    assert (jtag.device, jtag.reset_args()) == ("/dev/ttyACM1", ["--after", "watchdog-reset"])
    rom = _resolve(recs, cli_port="/dev/ttyACM0")
    assert (rom.device, rom.reset_args()) == ("/dev/ttyACM0", ROM_FLAGS)


def test_explicit_unlisted_port_with_nothing_espressif_attached_is_used_as_given():
    res = _resolve([_rec("/dev/ttyUSB1")], cli_port="/dev/ttyUSB7")
    assert (res.device, res.reset_args(), res.refusal) == ("/dev/ttyUSB7", [], None)


def test_explicit_port_gone_after_a_reenumeration_is_refused_naming_the_ports_to_use():
    # MAIN-FIX-01 G4: `flash kernel --port /dev/ttyACM1` re-enumerates the Guition as ACM2.
    moved = SP.PortRecord("/dev/ttyACM2", *JTAG, location="3-1:1.0",
                          by_id="/dev/serial/by-id/usb-Espressif_x-if00")
    res = _resolve([moved, _rec("/dev/ttyUSB0")], cli_port="/dev/ttyACM1")
    assert res.device is None
    assert "/dev/ttyACM1 is not attached" in res.refusal
    assert "/dev/ttyACM2" in res.refusal and "/dev/serial/by-id/usb-Espressif_x-if00" in res.refusal
    assert "--usb" not in res.refusal
    kept = _resolve([moved], cli_port="/dev/ttyACM2")
    assert (kept.device, kept.cls, kept.refusal) == ("/dev/ttyACM2", SP.CLASS_JTAG, None)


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


def _system_flash(monkeypatch, tmp_path, rec):
    for mod in (flashimg, system, cli, constants):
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
    monkeypatch.setattr(flashimg, "_local_kernel_version", lambda b: "v-local")
    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")

    def image(staging, out_path, *a, **kw):
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_bytes(b"\0")

    monkeypatch.setattr(flashimg, "_create_image", image)
    monkeypatch.setattr(ESP_IDF.subprocess, "run", rec)
    cli.main(["system", "flash", "--no-build", "--profile", "cardputer-recovery"])


def test_system_flash_on_a_rom_port_is_one_write_with_the_rom_flags(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path,
           [("/dev/ttyACM1", *ROM)], file_port="/dev/ttyACM0")
    rec = _Recorder()
    _system_flash(monkeypatch, tmp_path, rec)
    (write,) = rec.esptool()
    j = write.index("write_flash")
    assert write[1:3] == ["--port", "/dev/ttyACM1"]
    assert write[j - 4:j] == ROM_FLAGS


def test_system_flash_read_and_write_share_port_and_flags_off_a_rom_port(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path,
           [("/dev/ttyACM1", *JTAG)], file_port="/dev/ttyACM0")
    rec = _Recorder()
    _system_flash(monkeypatch, tmp_path, rec)
    read, write = rec.esptool()
    i = read.index("read_flash")
    assert read[i - 2:i] == ["--after", "no-reset"]
    assert read[1:3] == write[1:3] == ["--port", "/dev/ttyACM1"]
    assert write[write.index("write_flash") - 2:write.index("write_flash")] == ["--after", "watchdog-reset"]


def test_system_flash_writes_even_when_the_staleness_read_fails(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path, [("/dev/ttyACM1", *JTAG)], file_port="/dev/ttyACM1")
    rec = _Recorder({"read_flash": 2})
    _system_flash(monkeypatch, tmp_path, rec)
    assert [c for c in rec.esptool() if "write_flash" in c]


def test_explicit_cdc_port_with_another_rom_device_is_refused():
    recs = [_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", ROM)]
    res = _resolve(recs, cli_port="/dev/ttyACM0")
    assert res.device is None
    assert "reboot download" in res.refusal


def test_explicit_cdc_port_alone_is_returned_as_the_board_to_recover():
    res = _resolve([_rec("/dev/ttyACM0", CDC)], cli_port="/dev/ttyACM0")
    assert (res.device, res.cls, res.refusal) == ("/dev/ttyACM0", "duneos-cdc", None)


def test_two_cdc_devices_with_nothing_configured_are_refused_and_both_listed():
    res = _resolve([_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", CDC)])
    assert res.device is None
    assert "/dev/ttyACM0" in res.refusal and "/dev/ttyACM1" in res.refusal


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


def _target(tmp_path):
    build = tmp_path / "build-m5stack-cardputer"
    return ["-B", str(build), "-D", f"SDKCONFIG={build / 'sdkconfig'}"]


def _flash_kernel(monkeypatch, tmp_path, argv, rec=None):
    build = tmp_path / "build-m5stack-cardputer"
    build.mkdir()
    (build / "flash_args").write_text("0x0 bootloader.bin\n0x10000 duneos.bin\n")
    for name in ("bootloader.bin", "duneos.bin"):
        (build / name).write_bytes(b"x")
    (build / "duneos_last_board.stamp").write_text("m5stack-cardputer")
    (build / "flasher_args.json").write_text(
        json.dumps({"extra_esptool_args": {"chip": "esp32s3"}}))
    monkeypatch.setattr(kernel, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(constants, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(ESP_IDF_ENV, "_IDF_FILE", tmp_path / ".duneos_idf")
    monkeypatch.setattr(kernel, "ensure_board", lambda c: "m5stack-cardputer")
    monkeypatch.setattr(kernel, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(kernel, "enforce_sdkconfig", lambda *a: None)
    monkeypatch.setattr(kernel, "get_board_plugin",
                        lambda: (ESP_IDF, "xtensa", "esp32s3", {}))
    monkeypatch.setattr(kernel, "ensure_port",
                        lambda c: (_ for _ in ()).throw(AssertionError("prompted")))
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: tmp_path)
    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")
    rec = rec or _Recorder()
    idf_args = []
    monkeypatch.setattr(ESP_IDF.subprocess, "run", rec)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda root, args, **kw: idf_args.append(args) or 0)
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


def test_flash_kernel_leaves_usb_serial_jtag_through_a_watchdog_reset(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path, [("/dev/ttyACM0", *JTAG)], file_port="/dev/ttyACM0")
    rec, idf_args = _flash_kernel(monkeypatch, tmp_path, [])
    (cmd,) = rec.cmds
    j = cmd.index("write_flash")
    assert cmd[cmd.index("--port") + 1] == "/dev/ttyACM0"
    assert cmd[j - 2:j] == ["--after", "watchdog-reset"]
    assert idf_args == []


def test_flash_kernel_takes_an_explicit_port(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path,
           [("/dev/ttyACM0", *ROM), ("/dev/ttyACM1", *JTAG)])
    rec, idf_args = _flash_kernel(monkeypatch, tmp_path, ["--port", "/dev/ttyACM1"])
    (cmd,) = rec.cmds
    assert cmd[cmd.index("--port") + 1] == "/dev/ttyACM1"
    assert cmd[cmd.index("write_flash") - 2:cmd.index("write_flash")] == ["--after", "watchdog-reset"]
    assert idf_args == []


CDC_JTAG = [("/dev/ttyACM0", *CDC), ("/dev/ttyACM1", *JTAG)]


def test_listed_cdc_configured_port_is_recovered_not_swapped_for_jtag():
    recs = [_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", JTAG)]
    res = _resolve(recs, file_port="/dev/ttyACM0")
    assert (res.device, res.cls) == ("/dev/ttyACM0", "duneos-cdc")


def test_listed_cdc_configured_port_via_env_is_refused_with_a_rom_attached():
    recs = [_rec("/dev/ttyACM0", CDC), _rec("/dev/ttyACM1", ROM)]
    res = _resolve(recs, env_port="/dev/ttyACM0")
    assert res.device is None
    assert "reboot download" in res.refusal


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


class _Bench:
    """Scripted USB bus: the port listing, the serial writes and the clock.

    `on_write` / `on_touch` replace the listing the moment the shell command or
    the touch arrives, as a board resetting would. Every serial interaction is
    appended to `calls` in order.
    """

    def __init__(self, monkeypatch, tmp_path, records, file_port=None,
                 on_write=None, on_touch=None):
        _ports(monkeypatch, tmp_path, records, file_port)
        self.records = list(records)
        self.calls = []
        self.now = 0.0
        self.on_write = on_write
        self.on_touch = on_touch
        monkeypatch.setattr(SP, "list_records", self.list_records)
        monkeypatch.setattr(BR, "_open_serial", self.open_serial)
        monkeypatch.setattr(BR, "time", SimpleNamespace(
            sleep=self.sleep, monotonic=lambda: self.now))

    def sleep(self, seconds):
        self.now += seconds

    def list_records(self, by_id=None):
        return [SP.PortRecord(d, v, p) for d, v, p in self.records]

    def open_serial(self, device, rate):
        bench = self

        class _Ser:
            def __init__(self):
                self._dtr = []

            _heard = b""

            def read(self, size):
                heard, self._heard = self._heard, b""
                return heard

            def write(self, data):
                bench.calls.append(("write", device, rate, data))
                if data == b"\r":
                    self._heard = b"[/]$ "
                    return
                if bench.on_write:
                    bench.records = bench.on_write()

            @property
            def dtr(self):
                return bool(self._dtr and self._dtr[-1])

            @dtr.setter
            def dtr(self, value):
                self._dtr.append(value)

            def close(self):
                if self._dtr == [True, False]:
                    bench.calls.append(("touch", device, rate))
                    if bench.on_touch:
                        bench.records = bench.on_touch()

        return _Ser()


ACM0, ACM1 = "/dev/ttyACM0", "/dev/ttyACM1"


def _rom_appears():
    return [(ACM1, *ROM)]


def _run(command, monkeypatch, tmp_path, rec):
    if command == "system":
        _system_flash(monkeypatch, tmp_path, rec)
        return rec
    _flash_kernel(monkeypatch, tmp_path, [], rec)
    return rec


@pytest.mark.parametrize("command", ["kernel", "system"])
def test_sole_cdc_shell_answers_flashes_the_rom_device_with_no_touch(
        monkeypatch, tmp_path, command):
    bench = _Bench(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
                   on_write=_rom_appears)
    rec = _run(command, monkeypatch, tmp_path, _Recorder())
    assert bench.calls == [("write", ACM0, 115200, b"\r"),
                           ("write", ACM0, 115200, b"reboot download\r")]
    cmds = rec.esptool() if command == "system" else rec.cmds
    assert cmds and all(c[c.index("--port") + 1] == ACM1 for c in cmds)
    write = next(c for c in cmds if "write_flash" in c)
    j = write.index("write_flash")
    assert write[j - 4:j] == ROM_FLAGS
    if command == "kernel":
        assert len(cmds) == 1


@pytest.mark.parametrize("command", ["kernel", "system"])
def test_sole_cdc_silent_shell_is_touched_at_1200_then_the_rom_is_flashed(
        monkeypatch, tmp_path, command):
    bench = _Bench(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0,
                   on_touch=_rom_appears)
    rec = _run(command, monkeypatch, tmp_path, _Recorder())
    assert bench.calls == [("write", ACM0, 115200, b"\r"),
                           ("write", ACM0, 115200, b"reboot download\r"),
                           ("touch", ACM0, 1200)]
    assert bench.now >= BR.SHELL_WAIT_S
    cmds = rec.esptool() if command == "system" else rec.cmds
    assert cmds and all(c[c.index("--port") + 1] == ACM1 for c in cmds)


@pytest.mark.parametrize("command", ["kernel", "system"])
def test_sole_cdc_that_never_resets_stops_before_any_esptool(
        monkeypatch, tmp_path, command):
    bench = _Bench(monkeypatch, tmp_path, [(ACM0, *CDC)], file_port=ACM0)
    rec = _Recorder()
    with pytest.raises(SystemExit) as exc:
        _run(command, monkeypatch, tmp_path, rec)
    msg = str(exc.value)
    assert exc.value.code != 0
    assert "reboot download" in msg and "1200" in msg
    assert "docs/user/flashing.md" in msg
    assert "G0" not in msg and "knob" not in msg
    assert [c[0] for c in bench.calls] == ["write", "write", "touch"]
    assert rec.cmds == []


@pytest.mark.parametrize("command", ["kernel", "system"])
@pytest.mark.parametrize("records, file_port", [
    (CDC_JTAG, None),
    ([(ACM0, *CDC), (ACM1, *CDC)], None),
    ([(ACM0, *CDC), (ACM1, *ROM)], ACM0),
])
def test_ambiguous_cdc_targets_are_refused_with_no_write_and_no_touch(
        monkeypatch, tmp_path, command, records, file_port):
    bench = _Bench(monkeypatch, tmp_path, records, file_port=file_port,
                   on_write=_rom_appears, on_touch=_rom_appears)
    rec = _Recorder()
    with pytest.raises(SystemExit):
        _run(command, monkeypatch, tmp_path, rec)
    assert bench.calls == []
    assert rec.cmds == []


def test_configured_cdc_beside_a_jtag_board_recovers_the_named_board(
        monkeypatch, tmp_path):
    bench = _Bench(monkeypatch, tmp_path, CDC_JTAG, file_port=ACM0,
                   on_write=lambda: [(ACM1, *ROM), ("/dev/ttyACM2", *JTAG)])
    rec = _run("kernel", monkeypatch, tmp_path, _Recorder())
    assert bench.calls == [("write", ACM0, 115200, b"\r"),
                           ("write", ACM0, 115200, b"reboot download\r")]
    (cmd,) = rec.cmds
    assert cmd[cmd.index("--port") + 1] == ACM1


def _at(device, ids, location, devnum=None):
    return SP.PortRecord(device, ids[0], ids[1], location=location, devnum=devnum)


def test_resolve_by_usb_path_picks_the_board_on_that_path():
    a = _at("/dev/ttyACM0", CDC, "3-2:1.0")
    b = _at("/dev/ttyACM1", CDC, "3-4:1.0")
    for records in ([a, b], [b, a]):
        res = SP.resolve_usb(records, "3-2")
        assert res.refusal is None
        assert res.device == "/dev/ttyACM0" and res.cls == SP.CLASS_CDC
        assert res.record is a
        assert SP.resolve_usb(records, "3-4").device == "/dev/ttyACM1"


def test_resolve_by_usb_path_takes_a_jtag_console_too():
    res = SP.resolve_usb([_at("/dev/ttyACM2", JTAG, "1-1.2:1.0")], "1-1.2")
    assert res.device == "/dev/ttyACM2" and res.cls == SP.CLASS_JTAG


def test_resolve_by_usb_path_without_a_board_lists_what_is_attached():
    res = SP.resolve_usb([_at("/dev/ttyACM0", CDC, "3-2:1.0"),
                          _at("/dev/ttyACM1", ROM, "3-4:1.0"),
                          _rec("/dev/ttyS0")], "9-9")
    assert res.device is None
    assert "9-9" in res.refusal
    assert "usb 3-2" in res.refusal and "usb 3-4" in res.refusal
    assert "ttyS0" not in res.refusal


def test_a_shell_by_usb_path_ignores_a_rom_device_on_the_path():
    res = SP.resolve_usb([_at("/dev/ttyACM1", ROM, "3-4:1.0")], "3-4")
    assert res.refusal and res.device is None


@pytest.mark.parametrize("ids, cls", [(ROM, SP.CLASS_ROM), (JTAG, SP.CLASS_JTAG), (CDC, SP.CLASS_CDC)])
def test_a_flash_by_usb_path_takes_the_board_in_any_state(monkeypatch, ids, cls):
    """`dbt reboot --download`, then the same --usb: the board is in its ROM by then."""
    there = _at("/dev/ttyACM1", ids, "3-4.1:1.0")
    monkeypatch.setattr(SP, "list_records", lambda: [_at("/dev/ttyACM0", ROM, "3-2:1.0"), there])
    res = SP.resolve(None, "3-4.1")
    assert res.refusal is None
    assert (res.device, res.cls, res.record) == ("/dev/ttyACM1", cls, there)
    if cls == SP.CLASS_ROM:
        assert res.reset_args() == ["--before", "no-reset", "--after", "watchdog-reset"]


def test_flash_kernel_by_usb_path_writes_to_a_board_in_its_rom(monkeypatch, tmp_path):
    _ports(monkeypatch, tmp_path, [])
    monkeypatch.setattr(SP, "list_records", lambda: [_at(ACM0, CDC, "3-2:1.0"), _at(ACM1, ROM, "3-4.1:1.0")])
    rec = _Recorder()
    _flash_kernel(monkeypatch, tmp_path, ["--usb", "3-4.1"], rec)
    (write,) = rec.cmds
    j = write.index("write_flash")
    assert write[write.index("--port") + 1] == ACM1
    assert write[j - 4:j] == ROM_FLAGS


def test_ambiguous_refusal_suggests_usb_for_each_board():
    res = _resolve([_at("/dev/ttyACM0", CDC, "3-2:1.0"),
                    _at("/dev/ttyACM1", CDC, "3-4:1.0")])
    assert "--usb 3-2" in res.refusal and "--usb 3-4" in res.refusal
    mixed = _resolve([_at("/dev/ttyACM0", CDC, "3-2:1.0"),
                      _at("/dev/ttyACM1", JTAG, "3-4:1.0")])
    assert "--usb 3-2" in mixed.refusal and "--usb 3-4" in mixed.refusal
