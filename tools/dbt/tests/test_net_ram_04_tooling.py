"""Board-script and tooling fixes of the M5 run: `run -b` for apps, netref under the system
Python, relative build roots, port re-resolution after a flash, and the EN reset of a USB-UART
bridge before a shell session. Reads the git index (LEG-38); nothing here spawns a process.
"""

import importlib.util
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_reset as BR  # noqa: E402
from dbt import serial_ports as SP  # noqa: E402
from dbt import shell  # noqa: E402


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _netref():
    spec = importlib.util.spec_from_file_location("netref", REPO_ROOT / "tools/netref/netref.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _scripts() -> list[str]:
    return [p for p in _git("ls-files", "tests/board").splitlines()
            if p.endswith(".yaml") and (re.fullmatch(r"tests/board/net_ram_[^/]+\.yaml", p)
                                        or p.startswith("tests/board/net_tune/")
                                        or re.fullmatch(r"tests/board/bala-[^/]+\.yaml", p))]


def _services() -> set[str]:
    names: set[str] = set()
    for path in _git("ls-files", "profiles").splitlines():
        if not path.endswith("profile.yaml"):
            continue
        text = _git("show", f":{path}")
        block = re.search(r"^init_flash:\n((?:[ \t]+.*\n|\n)+)", text, re.M)
        if block:
            names.update(re.findall(r"/bin/([\w-]+)\.dap", block.group(1)))
    return names


def started_apps(text: str, services: set[str]) -> list[str]:
    """The `start <name>` steps whose name is not a service of any profile's init_flash."""
    out = []
    for m in re.finditer(r"^\s*command:\s*start\s+(\S+)", text, re.M):
        if m.group(1) not in services:
            out.append(m.group(1))
    return out


def test_scripts_start_only_services_and_launch_apps_with_run_b():
    services = _services()
    assert {"launcher", "uart_shell"} <= services
    bad = {p: started_apps(_git("show", f":{p}"), services) for p in _scripts()}
    assert {p: v for p, v in bad.items() if v} == {}


def test_a_start_step_for_an_app_is_refused():
    assert started_apps("    command: start snake\n    command: start launcher\n",
                        {"launcher"}) == ["snake"]
    assert "command: run -b snake" in _git("show", ":tests/board/net_ram_m5.yaml")


def test_esptool_is_found_beside_the_idf_interpreter_under_the_system_python(tmp_path, monkeypatch):
    mod = _netref()
    monkeypatch.delenv("DUNEOS_ESPTOOL", raising=False)
    monkeypatch.setattr(mod.esp_idf_plugin.sys, "executable", str(tmp_path / "usr" / "python3"))
    monkeypatch.setattr(mod.esp_idf_plugin.shutil, "which", lambda name: None)
    venv = tmp_path / "idf-venv" / "bin"
    venv.mkdir(parents=True)
    (venv / "esptool").write_text("")
    assert mod.locate_esptool(venv / "python", which=lambda name: None) == str(venv / "esptool")
    assert mod.locate_esptool(tmp_path / "none" / "python", which=lambda name: None) is None
    assert mod.locate_esptool(tmp_path / "none" / "python",
                              which=lambda n: "/opt/bin/esptool" if n == "esptool" else None) \
        == "/opt/bin/esptool"


def test_a_relative_build_root_is_fixed_against_the_current_directory(tmp_path, monkeypatch):
    mod = _netref()
    monkeypatch.chdir(tmp_path)
    resolved = mod.resolve_build_root(Path("scratch/builds"))
    assert resolved.is_absolute()
    assert resolved == (tmp_path / "scratch" / "builds").resolve()


def test_the_port_is_found_again_after_a_flash_by_serial_then_location():
    mod = _netref()
    before = SP.PortRecord("/dev/ttyACM0", 0x303A, 0x1001, serial="AA:BB", location="3-2:1.0")
    renamed = [SP.PortRecord("/dev/ttyACM3", 0x303A, 0x1001, serial="AA:BB", location="3-2:1.0"),
               SP.PortRecord("/dev/ttyACM4", 0x303A, 0x1001, serial="CC:DD", location="3-4:1.0")]
    assert mod.reresolve_port(renamed, before, "/dev/ttyACM0") == "/dev/ttyACM3"
    moved = [SP.PortRecord("/dev/ttyACM5", 0x303A, 0x1001, serial="EE", location="3-2:1.0")]
    assert mod.reresolve_port(moved, before, "/dev/ttyACM0") == "/dev/ttyACM5"
    assert mod.reresolve_port([], before, "/dev/ttyACM0") == "/dev/ttyACM0"
    twins = [SP.PortRecord("/dev/ttyACM6", 0x303A, 0x1001, serial="AA:BB", location="3-9:1.0"),
             SP.PortRecord("/dev/ttyACM7", 0x303A, 0x1001, serial="AA:BB", location="3-8:1.0")]
    assert mod.reresolve_port(twins, SP.PortRecord("/dev/ttyACM0", serial="AA:BB"),
                              "/dev/ttyACM0") == "/dev/ttyACM0"


class _Lines:
    def __init__(self, log):
        object.__setattr__(self, "log", log)

    def __setattr__(self, name, value):
        self.log.append((name, value))

    def close(self):
        self.log.append(("close", None))

    def write(self, data):
        self.log.append(("write", data))

    def read(self, size):
        return b""


CP210X = SP.PortRecord("/dev/ttyUSB0", 0x10C4, 0xEA60, serial="0001", location="1-2:1.0")
JTAG = SP.PortRecord("/dev/ttyACM0", 0x303A, 0x1001, location="3-4:1.0")
CDC = SP.PortRecord("/dev/ttyACM1", 0x303A, 0x4DAE, location="3-2:1.0")


def _open(record, en_reset=True):
    log = []
    sleeps = []

    def sleep(seconds):
        log.append(("sleep", seconds))
        sleeps.append(seconds)

    seams = BR.Seams(serial_factory=lambda device, rate: _Lines(log), sleep=sleep,
                     monotonic=lambda: 0.0)
    locate = lambda: SP.Resolution(device=record.device, cls=record.cls, record=record)  # noqa: E731
    with shell.Session(locate, seams, en_reset=en_reset) as session:
        session.open()
    return log


def test_a_usb_uart_bridge_gets_the_en_pulse_before_the_session():
    log = _open(CP210X)
    assert log[:4] == [("dtr", False), ("rts", True), ("sleep", BR.EN_RESET_S), ("rts", False)]
    assert BR.EN_RESET_S == pytest.approx(0.2)


@pytest.mark.parametrize("record", [JTAG, CDC])
def test_native_usb_classes_are_never_pulsed(record):
    assert not any(name in ("dtr", "rts") for name, _ in _open(record))
    assert not BR.needs_en_reset(SP.PortRecord("/dev/ttyACM2", 0x303A, 0x0009))


def test_no_reset_opts_out_and_the_cli_accepts_it():
    assert not any(name in ("dtr", "rts") for name, _ in _open(CP210X, en_reset=False))
    from dbt import cli
    parser_text = (REPO_ROOT / "tools/dbt/cli.py").read_text(encoding="utf-8")
    assert parser_text.count("_add_no_reset_arg(") == 3
    assert cli._add_no_reset_arg is not None
    ns = type("A", (), {"no_reset": True})()
    assert shell._session(ns, BR.Seams()).en_reset is False
    ns = type("A", (), {"no_reset": False})()
    assert shell._session(ns, BR.Seams()).en_reset is True


def test_netref_pulses_en_only_on_a_bridge_class():
    assert BR.needs_en_reset(CP210X)
    assert not BR.needs_en_reset(JTAG) and not BR.needs_en_reset(CDC)
    assert not BR.needs_en_reset(None)
