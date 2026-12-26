"""The board scripts of the network ledger are safe to run unattended.

A script under tests/board/net_ram_*.yaml, tests/board/net_tune/** or net-fix-01.yaml never names
the saved-networks list, a credential, or a command that drives a motor, a bus, a pin or the
speaker; it never starts the access point with `start` (a shell child dies with the session), runs
a probe longer than the probe accepts, saves a network with `wpa_cli`, calls
`wpa_cli reconnect`, or scans and joins without the daemon running. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

FORBIDDEN = ("known", "psk", "passphrase", "i2c", "gpio", "bala", "motor", "/dev/dsp",
             "tone", "play")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _scripts() -> list[str]:
    return [p for p in _git("ls-files", "tests/board").splitlines()
            if re.fullmatch(r"tests/board/net_(ram|send)_[^/]+\.yaml", p)
            or p.startswith("tests/board/net_tune/")
            or p == "tests/board/net-fix-01.yaml"]


def _probe_max_seconds() -> int:
    header = _git("show", ":apps/user/test_netmem/probe_core.h")
    return int(re.search(r"#define\s+PROBE_MAX_SECONDS\s+(\d+)", header).group(1))


def _commands(text: str) -> list[str]:
    return [m.group(1).strip() for m in re.finditer(r"^\s*command:\s*(.+)$", text, re.M)]


def audit(text: str, max_seconds: int = 600) -> list[str]:
    lowered = text.lower().replace("btn_gpio", "")  # a process name `ps` must list, no pin access
    found = [word for word in FORBIDDEN if word in lowered]
    daemon_up = False
    for cmd in _commands(text):
        if re.match(r"service\s+ap_smoke\s+start\b", cmd):
            found.append("service ap_smoke start")
        m = re.match(r"(\S*/)?test_netmem(\.dap)?\s+(--peer\s+\S+\s+)?(sink|source|conns)\b(.*)", cmd)
        if m:
            args = m.group(5).split()
            at = {"sink": 1, "source": 2, "conns": 2}[m.group(4)]
            if m.group(4) == "sink" and len(args) < 2:
                continue
            if len(args) > at and args[at].isdigit() and int(args[at]) > max_seconds:
                found.append("probe duration")
        if re.match(r"wpa_supplicant\b", cmd):
            daemon_up = True
        if re.match(r"wpa_cli\s+(add_network|set_network|select_network|save_config)\b", cmd):
            found.append("wpa_cli saves a network")
        if re.match(r"wpa_cli\s+reconnect\b", cmd):
            found.append("wpa_cli reconnect")
        if re.match(r"iw\s+dev\s+\S+\s+(scan|connect)\b", cmd) and not daemon_up:
            found.append("iw without the daemon")
    return found


def test_the_audit_sees_the_variants_and_the_board_scripts():
    """Guard against a vacuous audit (LEG-38)."""
    scripts = _scripts()
    assert sum(1 for p in scripts if p.startswith("tests/board/net_tune/")) >= 13
    assert any(re.fullmatch(r"tests/board/net_ram_[^/]+\.yaml", p) for p in scripts)


def test_the_teardown_down_residue_and_lwipstats_scripts_are_checked_in():
    scripts = set(_scripts())
    for name in ("down", "residue", "lwipstats"):
        assert f"tests/board/net_ram_{name}.yaml" in scripts
    down = _git("show", ":tests/board/net_ram_down.yaml")
    assert "ifconfig wlan0 down" in down and "wpa_cli status" in down
    assert "ifconfig wlan0 up" in down and "iw dev wlan0 connect" in down
    assert "/run/lwipstats" in _git("show", ":tests/board/net_ram_lwipstats.yaml")
    assert "command: wpa_supplicant > /dev/null 2>&1 &" in _git("show", ":tests/board/net_ram_residue.yaml")


def test_no_script_names_a_credential_a_bus_a_pin_or_a_sound():
    offenders = {p: audit(_git("show", f":{p}"), _probe_max_seconds()) for p in _scripts()}
    offenders = {p: words for p, words in offenders.items() if words}
    assert not offenders, offenders


def test_the_audit_lets_the_button_daemon_name_through_but_not_a_gpio_command():
    assert audit("ps\n") == [] and audit("  - 'btn_gpio'\n") == []
    assert "gpio" in audit("gpioget -c gpiochip0 25\n")
    assert "gpio" in audit("btn_gpio\ngpioset -t0 -c gpiochip0 3=1\n")
    assert "gpio" in audit("gpioget -c gpiochip0 25\n") and "gpio" in audit("gpioinfo -c 0\n")
    for cmd in ("i2cget -y 0 0x68 0x75", "i2cset -y 0 0x34 0x10 1", "i2ctransfer -y 0 r2@0x34"):
        assert "i2c" in audit(cmd + "\n")


def test_the_audit_catches_each_forbidden_word():
    """The negative case: a script naming any of them is refused."""
    for word in FORBIDDEN:
        assert word in audit(f"cat /etc/{word} now")
    assert audit("ap_smoke net-ram-test --open") == []


def test_the_audit_catches_each_unattended_hazard():
    daemon = "command: wpa_supplicant > /dev/null 2>&1 &\n"
    assert "service ap_smoke start" in audit("command: service ap_smoke start\n")
    assert "probe duration" in audit("command: test_netmem sink 5601 601\n")
    assert audit("command: test_netmem sink 5601 600\n") == []
    assert "probe duration" in audit("command: test_netmem source 10.0.0.2 5601 900\n")
    assert "probe duration" in audit(
        "command: test_netmem --peer 10.0.0.2 source 10.0.0.2 5601 900 > /dev/null 2>&1 &\n")
    assert audit("command: test_netmem --peer 10.0.0.2 source 10.0.0.2 5601 30 > /dev/null 2>&1 &\n") == []
    assert audit("command: test_netmem --peer 10.0.0.2 sink 5601 60\n") == []
    assert "probe duration" in audit("command: /sd/apps/test_netmem.dap --peer 10.0.0.2 source 10.0.0.2 5601 900 1024 one\n")
    assert audit("command: /sd/apps/test_netmem.dap --peer 10.0.0.2 source 10.0.0.2 5601 15 1024 one\n") == []
    assert "wpa_cli saves a network" in audit(daemon + "command: wpa_cli set_network 0 ssid net\n")
    assert "wpa_cli reconnect" in audit(daemon + "command: wpa_cli reconnect\n")
    assert "iw without the daemon" in audit("command: iw dev wlan0 scan\n")
    assert "iw without the daemon" in audit("command: iw dev wlan0 connect net\n")
    assert audit(daemon + "command: iw dev wlan0 scan\ncommand: iw dev wlan0 connect net\n") == []


def test_the_probe_limit_is_read_from_the_header():
    assert _probe_max_seconds() == 600


def test_the_send_sweep_scripts_are_checked_in_and_cover_every_chunk_and_mode():
    scripts = set(_scripts())
    assert {"tests/board/net_send_source.yaml", "tests/board/net_send_sink.yaml"} <= scripts
    source = _git("show", ":tests/board/net_send_source.yaml")
    for chunk in (256, 512, 1024, 1440, 2880):
        for mode in ("fill", "block", "one"):
            assert f"5601 15 {chunk} {mode}" in source
    sinks = _git("show", ":tests/board/net_send_sink.yaml").count("sink 5601")
    assert sinks == source.count("source 192.168.4.1 5601")
