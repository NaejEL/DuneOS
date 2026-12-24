"""NET-LWIP-01 P5 (AC5): the lwIP options DuneOS depends on are one record.

The record is a table in the ADR 013 addendum ("lwIP options record"), with
`sdkconfig.defaults` as its ESP-IDF realisation. A second lwIP (the vendored one
at the first non-ESP-IDF target) must be configured from the same table. This test
fails when the table and the file drift apart, in either direction.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

ADR_013 = "docs/adr/013-network-architecture.md"
ENTRY_CMAKE = "platform/esp_idf/duneos_entry/CMakeLists.txt"
SDKCONFIG_DEFAULTS = "sdkconfig.defaults"

RECORD = {
    "CONFIG_LWIP_IPV6": "n",
    "CONFIG_LWIP_MAX_SOCKETS": "8",
    "CONFIG_LWIP_TCPIP_RECVMBOX_SIZE": "16",
    "CONFIG_LWIP_TCP_RECVMBOX_SIZE": "6",
    "CONFIG_LWIP_UDP_RECVMBOX_SIZE": "6",
    "CONFIG_LWIP_TCP_WND_DEFAULT": "2880",
    "CONFIG_LWIP_TCP_SND_BUF_DEFAULT": "2880",
    "CONFIG_LWIP_SO_RCVBUF": "y",
    "CONFIG_LWIP_DHCPS": "y",
    "CONFIG_LWIP_DHCPS_MAX_STATION_NUM": "4",
    "CONFIG_LWIP_DHCPS_REPORT_CLIENT_HOSTNAME": "n",
}

# Options with no ESP-IDF Kconfig: a compile definition on the lwIP component.
DEFINES = {"TCP_SNDLOWAT": "0"}


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _defaults() -> dict[str, str]:
    out = {}
    for line in _git("show", f":{SDKCONFIG_DEFAULTS}").splitlines():
        m = re.fullmatch(r"(CONFIG_LWIP_\w+)=(.*)", line.strip())
        if m:
            out[m.group(1)] = m.group(2)
    return out


def _adr_record() -> dict[str, str]:
    text = _git("show", f":{ADR_013}")
    section = text.split("lwIP options record", 1)
    assert len(section) == 2, "ADR 013 has no 'lwIP options record' section"
    out = {}
    for line in section[1].splitlines():
        m = re.match(r"\|\s*`?(CONFIG_LWIP_\w+)`?\s*\|\s*`?([^|`\s]+)`?\s*\|", line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


def test_sdkconfig_defaults_carries_every_recorded_option():
    defaults = _defaults()
    for option, value in RECORD.items():
        assert defaults.get(option) == value, \
            f"sdkconfig.defaults: {option} is {defaults.get(option)!r}, the record says {value!r}"


def test_the_adr_table_is_the_record():
    assert _adr_record() == RECORD


def test_no_other_lwip_option_is_set_unrecorded():
    """A new CONFIG_LWIP_* line is a new dependency: it goes in the table first."""
    assert set(_defaults()) <= set(RECORD), \
        f"unrecorded lwIP options: {sorted(set(_defaults()) - set(RECORD))}"


def _parse_defines(text: str) -> dict[str, list[str]]:
    out: dict[str, list[str]] = {}
    for m in re.finditer(r"target_compile_definitions\([^)]*\)", text):
        for name, value in re.findall(r"\b(TCP_\w+)=(\w+)", m.group(0)):
            out.setdefault(name, []).append(value)
    return out


def _defined() -> dict[str, list[str]]:
    return _parse_defines(_git("show", f":{ENTRY_CMAKE}"))


def _adr_defines() -> dict[str, str]:
    section = _git("show", f":{ADR_013}").split("lwIP options record", 1)[1]
    out = {}
    for line in section.splitlines():
        m = re.match(r"\|\s*`(TCP_\w+)`\s*\|\s*`([^`]+)`\s*\|", line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


def test_the_adr_rows_without_a_kconfig_are_the_record():
    assert _adr_defines() == DEFINES


def test_the_lwip_component_carries_each_recorded_definition_exactly_once():
    defined = _defined()
    for name, value in DEFINES.items():
        assert defined.get(name) == [value], \
            f"{ENTRY_CMAKE}: {name} is {defined.get(name)!r}, the record says {value!r} once"
    assert set(defined) <= set(DEFINES), f"unrecorded definitions: {sorted(set(defined) - set(DEFINES))}"


def test_a_missing_or_different_definition_is_seen():
    """The negative case: the parser reports the drift the tests above fail on."""
    assert _parse_defines("target_compile_definitions(x PRIVATE TCP_SNDLOWAT=2879)")["TCP_SNDLOWAT"] != ["0"]
    assert "TCP_SNDLOWAT" not in _parse_defines("# no definition here")
    assert _parse_defines("target_compile_definitions(x PRIVATE TCP_SNDLOWAT=0)\n"
                          "target_compile_definitions(y PRIVATE TCP_SNDLOWAT=0)")["TCP_SNDLOWAT"] == ["0", "0"]
