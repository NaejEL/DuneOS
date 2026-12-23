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


@pytest.fixture(autouse=True)
def _private_lock_dir(tmp_path, monkeypatch):
    """A Session flocks one file per port: a live `dbt shell` on the bench must not fail
    these tests, and they must not write a lock file outside tmp_path."""
    monkeypatch.setattr(shell, "LOCK_DIR", tmp_path)


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _netref():
    spec = importlib.util.spec_from_file_location("netref", REPO_ROOT / "tools/netref/netref.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _scripts() -> list[str]:
    return [p for p in _git("ls-files", "tests/board").splitlines() if p.endswith(".yaml")]


# The profile a script's board runs. A script may declare it on a `# profile: <name>` line; the
# ones written before that line existed are named here. A script with a `start` step and neither
# is a failure of its own: the step cannot be judged.
LEGACY_PROFILE = {
    "tests/board/bala-headless.yaml": "m5stack-core-default",
    "tests/board/bala-remote-headless.yaml": "m5stack-core-default",
    "tests/board/led-m5.yaml": "m5stack-core-led",
    "tests/board/net-core-01-kill-loop.yaml": "cardputer-net",
}

# Written for the CardPuter before `start` was limited to services: ap_smoke is no service of any
# CardPuter profile. Outside this spec's files, so it is named and kept visible rather than fixed.
STALE_SCRIPTS = {"tests/board/net-core-01-kill-loop.yaml"}


def _profile_of(path: str, text: str) -> str | None:
    m = re.search(r"^#\s*profile:\s*(\S+)", text, re.M)
    return m.group(1) if m else LEGACY_PROFILE.get(path)


def _services(profile: str) -> set[str]:
    """The services of one profile: its init_flash entries."""
    text = _git("show", f":profiles/{profile}/profile.yaml")
    block = re.search(r"^init_flash:\n((?:[ \t-].*\n|\n)+)", text, re.M)
    return set(re.findall(r"/bin/([\w-]+)\.dap", block.group(1))) if block else set()


def started_apps(text: str, services: set[str]) -> list[str]:
    """The `start <name>` steps whose name is not a service of the profile's init_flash."""
    out = []
    for m in re.finditer(r"^\s*command:\s*start\s+(\S+)", text, re.M):
        if m.group(1) not in services:
            out.append(m.group(1))
    return out


def test_every_board_script_starts_only_services_of_its_own_profile():
    scripts = _scripts()
    assert len(scripts) >= 25
    bad = {}
    for path in scripts:
        text = _git("show", f":{path}")
        if not re.search(r"^\s*command:\s*start\s", text, re.M):
            continue
        profile = _profile_of(path, text)
        if profile is None:
            bad[path] = "has a `start` step and names no profile (`# profile: <name>`)"
            continue
        wrong = started_apps(text, _services(profile))
        if wrong and path not in STALE_SCRIPTS:
            bad[path] = f"starts {sorted(set(wrong))}, not services of {profile}"
    assert bad == {}


def test_the_stale_script_is_still_stale_so_the_list_cannot_rot():
    path = "tests/board/net-core-01-kill-loop.yaml"
    text = _git("show", f":{path}")
    assert started_apps(text, _services("cardputer-net")) == ["ap_smoke"] * text.count("start ap_smoke")
    assert STALE_SCRIPTS == {path}


def test_a_start_step_is_judged_against_the_scripts_own_profile_not_the_union():
    services = _services("m5stack-core-default")
    assert started_apps("    command: start launcher\n", services) == []
    assert started_apps("    command: start ap_smoke --open\n", services) == ["ap_smoke"]
    assert started_apps("    command: start snake\n    command: start launcher\n",
                        {"launcher"}) == ["snake"]
    assert "command: run -b snake" in _git("show", ":tests/board/net_ram_m5.yaml")
    assert _profile_of("tests/board/x.yaml", "# profile: cardputer-net\n") == "cardputer-net"
    assert _profile_of("tests/board/x.yaml", "# nothing\n") is None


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


@pytest.mark.parametrize("vid,pid", [(0x10C4, 0xEA60), (0x1A86, 0x7523), (0x0403, 0x6001)])
def test_the_known_usb_uart_bridge_vendors_are_pulsed(vid, pid):
    assert BR.needs_en_reset(SP.PortRecord("/dev/ttyUSB1", vid, pid))


def test_an_unknown_vendor_or_an_unknown_espressif_pid_is_not_taken_for_a_bridge():
    assert not BR.needs_en_reset(SP.PortRecord("/dev/ttyUSB1", 0x1234, 0x5678))
    assert not BR.needs_en_reset(SP.PortRecord("/dev/ttyACM9", 0x303A, 0x4001))
    assert not BR.needs_en_reset(SP.PortRecord("/dev/ttyS0"))
