"""The web remote's invariants, read from the tracked sources (git index, LEG-38): it cannot
enable the motors, it is not tied to one network link, the page is shipped as a file and loads
nothing from outside, and the control thread never touches a socket."""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
APP = "apps/user/bala"
REMOTE_SOURCES = (f"{APP}/bala_remote.c", f"{APP}/bala_remote.h",
                  f"{APP}/bala_remote_net.c", f"{APP}/bala_remote_net.h",
                  f"{APP}/bala_remote_addrs.c", f"{APP}/bala_remote_addrs.h",
                  "sdk/net/drive_remote.c", "sdk/net/include/duneos/drive_remote.h")
PAGE = "sdk/net/www/drive_remote.html"


def blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode("utf-8")


def code(path):
    text = re.sub(r"/\*.*?\*/", "", blob(path), flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


@pytest.mark.parametrize("path", REMOTE_SOURCES)
def test_the_remote_has_no_way_to_enable_the_motors(path):
    text = code(path)
    for word in ("set_enabled", "motors_enabled", "wheel_test", "bala_run_set"):
        assert word not in text, f"{path} names {word}"


@pytest.mark.parametrize("path", REMOTE_SOURCES)
def test_the_remote_is_link_agnostic(path):
    text = code(path)
    for word in ("wlan", "ap0", "eth0", "wifi_ap_start", "duneos/wifi.h", "netdev"):
        assert word not in text, f"{path} names the link {word}"


def test_the_page_offers_no_motor_enable_and_loads_nothing_from_outside():
    page = blob(PAGE).lower()
    assert "enable" not in page
    assert not re.search(r"(src|href)\s*=\s*[\"']?(https?:)?//", page)
    assert "fetch(" in page or "xmlhttprequest" in page


def test_the_page_is_a_shipped_file_not_compiled_in():
    manifest = blob(f"{APP}/duneos.yaml")
    assert "$SDK/net/www/drive_remote.html" in manifest
    for path in (f"{APP}/bala_remote.c", f"{APP}/bala_remote_net.c"):
        assert "<html" not in blob(path).lower()


def test_the_four_routes_are_exactly_page_command_status_actions():
    routes = re.findall(r'httpd_route\(s_srv, "([^"]+)"', code(f"{APP}/bala_remote_net.c"))
    assert routes == ["/", "/c", "/s", "/a"]


def test_the_control_thread_does_not_reach_the_network():
    for path in (f"{APP}/bala_run.c", f"{APP}/bala_ctrl.c", f"{APP}/bala_cmd.c"):
        text = code(path)
        for word in ("httpd", "drive_remote", "socket", "bala_remote"):
            assert word not in text, f"{path} names {word}"


def test_the_manifest_declares_the_net_permission_and_the_abi():
    manifest = blob(f"{APP}/duneos.yaml")
    abi = int(re.search(r"^required_abi_version:\s*(\d+)\s*$", manifest, re.M).group(1))
    assert abi >= 17
    perms = int(re.search(r"^permissions:\s*(\d+)", manifest, re.M).group(1))
    assert perms & 16


def test_the_control_thread_source_names_no_network_call():
    text = code(f"{APP}/bala_run.c")
    for word in ("httpd_", "socket", "accept", "recv", "send", "select", "getifaddrs"):
        assert not re.search(rf"\b{word}", text), f"bala_run.c names {word}"


def test_no_file_of_the_app_names_the_wifi_driver():
    files = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", APP], capture_output=True,
                           check=True, text=True).stdout.split()
    assert files
    for path in files:
        if path.endswith((".c", ".h", ".yaml", ".md")):
            text = blob(path)
            assert not re.search(r"duneos_wifi_|duneos/wifi\.h", text), f"{path} names the WiFi driver"
