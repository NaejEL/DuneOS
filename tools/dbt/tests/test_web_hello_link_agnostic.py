"""NET-SVC-01 AC23 - web_hello serves the network whatever the link.

An app that serves the network leaves the link to the services (hostapd, ifupdown,
wpa_supplicant): it names no `duneos_wifi_` call, no interface of one link (`wlan0`), no
address of the soft-AP's network, and it makes no socket call of its own, because the
SDK httpd does. Read from the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
APP_DIR = "apps/user/web_hello"

FORBIDDEN_LITERALS = ("duneos_wifi_", "wlan0", "192.168.")
SOCKET_CALL = re.compile(r"\b(socket|bind|listen|accept)\s*\(")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _sources() -> dict[str, str]:
    paths = [p for p in _git("ls-files", "--", APP_DIR).splitlines() if p]
    return {p: _git("show", f":{p}") for p in paths}


def test_the_app_is_tracked():
    sources = _sources()
    assert f"{APP_DIR}/web_hello.c" in sources
    assert f"{APP_DIR}/duneos.yaml" in sources


def test_no_link_specific_literal():
    for path, text in _sources().items():
        for lit in FORBIDDEN_LITERALS:
            assert lit not in text, f"{path} names {lit}"


def test_no_direct_socket_call():
    for path, text in _sources().items():
        if path.endswith(".c"):
            assert not SOCKET_CALL.search(text), f"{path} makes a socket call of its own"


def test_serves_through_the_sdk_httpd_and_declares_net():
    sources = _sources()
    text = sources[f"{APP_DIR}/web_hello.c"]
    assert "httpd_listen_on(" in text and "httpd_poll(" in text
    assert "DuneOS web OK" in text
    manifest = sources[f"{APP_DIR}/duneos.yaml"]
    assert "net: true" in manifest
    assert "$SDK/net/httpd.c" in manifest
