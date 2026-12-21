"""Port selection and the post-flash wait: the EN pulse for an explicit bridge port, and netref's
download-mode and wait-back steps, with fake port records (no serial port, no subprocess)."""
import importlib.util
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_reset as BR, cli, serial_ports as SP  # noqa: E402
from dbt.tests.shell_fakes import Bench, Clock, FakeBoard, Reply  # noqa: E402

BRIDGE = SP.PortRecord("/dev/ttyUSB0", 0x10C4, 0xEA60, "B", None, "3-4:1.0", 5)
CDC = SP.PortRecord("/dev/ttyACM0", 0x303A, 0x4DAE, "A", None, "3-2:1.0", 6)
ROM = SP.PortRecord("/dev/ttyACM1", 0x303A, 0x0009, "A", None, "3-2:1.0", 7)


def _netref():
    spec = importlib.util.spec_from_file_location("netref", REPO_ROOT / "tools/netref/netref.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_an_explicit_listed_port_keeps_its_record():
    res = SP.resolve_port([BRIDGE], "/dev/ttyUSB0", None, None, "posix")
    assert res.record == BRIDGE
    assert BR.needs_en_reset(res.record)


def test_an_explicit_unlisted_port_has_no_record():
    assert SP.resolve_port([], "/dev/ttyUSB9", None, None, "posix").record is None


def _session(monkeypatch, tmp_path, *extra):
    clock = Clock()
    board = FakeBoard(clock, lambda c: Reply("ok\n", 0))
    Bench(monkeypatch, tmp_path, board, [BRIDGE], clock)
    pulses = []
    monkeypatch.setattr(BR, "en_reset", lambda ser, sleep=None: pulses.append(1))
    try:
        cli.main(["shell", "run", "echo", "--port", "/dev/ttyUSB0", *extra])
    except SystemExit:
        pass
    return pulses


def test_shell_pulses_en_on_an_explicit_bridge_port(monkeypatch, tmp_path):
    assert _session(monkeypatch, tmp_path) == [1]


def test_no_reset_opts_out(monkeypatch, tmp_path):
    assert _session(monkeypatch, tmp_path, "--no-reset") == []


def test_netref_takes_a_running_cdc_to_download_mode(monkeypatch):
    mod = _netref()
    seen = []

    def fake_recover(record, download, seams):
        seen.append(record.device)
        return ROM

    monkeypatch.setattr(BR, "recover", fake_recover)
    res = mod.flash_target([CDC], CDC.device)
    assert seen == [CDC.device]
    assert res.device == ROM.device


def test_netref_leaves_a_bridge_alone(monkeypatch):
    mod = _netref()
    monkeypatch.setattr(BR, "recover", lambda *a: (_ for _ in ()).throw(AssertionError("no")))
    assert mod.flash_target([BRIDGE], BRIDGE.device).device == BRIDGE.device


def test_netref_waits_for_the_port_to_leave_and_come_back_renamed():
    mod = _netref()
    now = [0.0]
    steps = [[CDC], [], [], [SP.PortRecord("/dev/ttyACM3", 0x303A, 0x4DAE, "A", None, "3-2:1.0", 9)]]
    calls = []

    def list_records():
        calls.append(1)
        return steps[min(len(calls) - 1, len(steps) - 1)]

    def sleep(s):
        now[0] += s

    got = mod.wait_back(list_records, CDC, "/dev/ttyACM0", timeout=25.0, sleep=sleep,
                        monotonic=lambda: now[0])
    assert got == "/dev/ttyACM3"
    assert now[0] < 5.0


def test_netref_wait_back_is_bounded_and_ignores_the_rom_loader():
    mod = _netref()
    now = [0.0]

    def sleep(s):
        now[0] += s

    got = mod.wait_back(lambda: [ROM], CDC, "/dev/ttyACM0", timeout=25.0, sleep=sleep,
                        monotonic=lambda: now[0])
    assert got == ROM.device
    assert 25.0 <= now[0] < 26.0
