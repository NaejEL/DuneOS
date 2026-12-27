"""wpa_supplicant publishes `connecting` only through the policy unit or after a real attempt.

An administratively down wlan0 must read `down` at once: the daemon asks `wifi_policy.c` what to
publish on a link loss and on STATUS, and runs its idle step through `wp_timeout_step`, so no scan
or connect starts while the interface is down. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DAEMON = "apps/system/wpa_supplicant/wpa_supplicant.c"


def _index(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _functions(source: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for m in re.finditer(r"^(?:static\s+)?[\w\s\*]+?\b(\w+)\([^;{]*\)\s*\{$", source, re.M):
        start = m.end()
        end = source.find("\n}\n", start)
        out[m.group(1)] = source[start:end]
    return out


def test_connecting_is_published_only_by_the_policy_mapping_and_after_a_real_attempt():
    funcs = _functions(_index(DAEMON))
    holders = sorted(n for n, body in funcs.items() if "AMBIENT_WIFI_CONNECTING" in body)
    assert holders == ["connect_to", "pub_ambient", "schedule_retry"]


def test_link_loss_and_status_ask_the_policy_unit():
    funcs = _functions(_index(DAEMON))
    assert "wp_on_link_lost(" in funcs["on_link_lost"]
    assert "wp_status_idle(" in funcs["op_status"]
    assert "iface_is_up(" in funcs["op_status"]


def test_the_idle_loop_goes_through_the_step_function_before_any_scan():
    functions = _functions(_index(DAEMON))
    assert "timed_round" in functions["app_main"] and "auto_connect(" not in functions["app_main"]
    body = functions["timed_round"]
    assert "wp_timeout_step(" in body
    assert "wp_auto_connect_allowed(" not in body
    assert body.index("wp_timeout_step(") < body.index("auto_connect()")


def test_the_interface_flags_are_read_from_wlan0_and_unreadable_means_up():
    body = _functions(_index(DAEMON))["iface_is_up"]
    assert "SIOCGIFFLAGS" in body and '"wlan0"' in body
    assert "return true" in body
