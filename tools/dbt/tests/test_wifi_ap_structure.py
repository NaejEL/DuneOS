"""Structural gates of the soft-AP delivery. Reads the git index (LEG-38).

- the native backend keeps credentials out of flash and wipes them after use;
- the supervisor reaps the AP with the owner's slot;
- the SDK HTTP server: pure half free of sockets, no heap, named limits;
- the DHCP seam offers no router and no DNS;
- ap_smoke links both SDK sources and never touches a socket or the PSK on argv.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

HAL_C = "arch/xtensa_esp32s3/hal/hal_wifi.c"
DHCPS_C = "arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c"
SUPERVISOR_C = "kernel/duneos_kernel/src/supervisor.c"
HTTPD_C = "sdk/net/httpd.c"
HTTPD_H = "sdk/net/include/duneos/httpd.h"
SMOKE_C = "apps/user/ap_smoke/ap_smoke.c"
SMOKE_YAML = "apps/user/ap_smoke/duneos.yaml"

_COMMENTS = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)
_SOCKET_CALLS = re.compile(
    r"\b(?:recv|send|accept|listen|bind|socket|select|connect|setsockopt)\s*\(")


def _git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = _git("ls-files", "-s", "--", path).split()[1]
    return _git("cat-file", "blob", sha)


def code_only(text):
    def keep(m):
        s = m.group(0)
        return s if s.startswith('"') else "\n" * s.count("\n")
    return _COMMENTS.sub(keep, text)


def function_body(text, name):
    m = re.search(r"^(?:static\s+)?(?:int|void)\s+" + name + r"\s*\([^)]*\)\s*\{", text, re.M)
    if not m:
        return None
    depth, i = 1, m.end()
    while depth and i < len(text):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
    return text[m.end():i]


def storage_violations(text):
    code = code_only(text)
    bad = []
    init = function_body(code, "hal_wifi_init")
    if init is None or "esp_wifi_set_storage(WIFI_STORAGE_RAM)" not in init:
        bad.append("hal_wifi_init does not select RAM storage")
    elif "esp_wifi_set_config" in init:
        bad.append("hal_wifi_init sets a config")
    start = function_body(code, "hal_wifi_start_ap")
    if start is None:
        bad.append("hal_wifi_start_ap missing")
    else:
        cfg = start.find("esp_wifi_set_config")
        wipe = start.find("wipe(&wc, sizeof(wc))", cfg) if cfg >= 0 else -1
        if cfg < 0 or wipe < 0:
            bad.append("hal_wifi_start_ap does not wipe wc after set_config")
    body = function_body(code, "wipe")
    if body is None or not re.search(r"\bvolatile\b", body) or not re.search(r"=\s*0\s*;", body):
        bad.append("wipe is not a volatile zeroing loop")
    return bad


_FUNC_HEAD = re.compile(r"^[A-Za-z_][\w \t\*]*?\b(\w+)\s*\([^;{}]*\)\s*\{", re.M)


def _enclosing_function(code, pos):
    heads = [m for m in _FUNC_HEAD.finditer(code) if m.start() < pos]
    return heads[-1].group(1) if heads else None


def reap_violations(text):
    code = code_only(text)
    kill = code.find("osal_task_delete(msg.task)")
    if kill < 0:
        return ["no slot teardown (osal_task_delete(msg.task)) found"]
    guarded = re.search(r"#ifdef CONFIG_DUNEOS_DRV_WIFI[^#]*?duneos_wifi_ap_reap\s*\(", code, re.S)
    if not guarded:
        return ["no duneos_wifi_ap_reap under CONFIG_DUNEOS_DRV_WIFI"]
    call = code.find("duneos_wifi_ap_reap", guarded.start())
    if call < kill or _enclosing_function(code, call) != _enclosing_function(code, kill):
        return ["duneos_wifi_ap_reap is not in the slot-reap function, after the task delete"]
    if "osal_mutex_unlock(s_lock)" not in code[kill:call] and "sv_unlock()" not in code[kill:call]:
        return ["duneos_wifi_ap_reap runs with the supervisor lock held"]
    return []


def httpd_violations(c_text, h_text):
    bad = []
    code = code_only(c_text)
    cut = code.find("#ifndef HTTPD_PURE_ONLY")
    if cut < 0:
        return ["no HTTPD_PURE_ONLY split"]
    pure = code[:cut]
    if _SOCKET_CALLS.search(pure):
        bad.append("socket call in the pure half")
    if re.search(r"\b(?:malloc|calloc|realloc)\s*\(", code):
        bad.append("heap use")
    for name in ("HTTPD_MAX_REQUEST", "HTTPD_MAX_CONNECTIONS"):
        if not re.search(r"#define\s+" + name + r"\s", h_text):
            bad.append(name + " not named")
    if not re.search(r"#define\s+HTTPD_MAX_REQUEST\s+1024\b", h_text):
        bad.append("HTTPD_MAX_REQUEST is not 1024")
    if "httpd_poll" not in h_text:
        bad.append("no poll-driven entry")
    return bad


def smoke_violations(c_text, yaml_text):
    bad = []
    code = code_only(c_text)
    for src in ("$SDK/net/httpd.c", "$SDK/net/psk_file.c"):
        if src not in yaml_text:
            bad.append("manifest lacks " + src)
    if re.search(r"\b(?:recv|send|accept|listen|bind|socket)\s*\(", code):
        bad.append("raw socket call")
    if "HTTP/1." in c_text:
        bad.append("HTTP literal")
    if re.search(r"\bpsk\s*=\s*argv|\(\s*psk\s*,[^;]*argv", code):
        bad.append("PSK read from argv")
    return bad


def dhcps_violations(text):
    """No DNS is ever offered, and the router only when the caller asks for it (NET-CORE-01)."""
    code = code_only(text)
    bad = []
    if not re.search(r"dhcps_offer_t\s+none\s*=\s*0\s*;", code):
        bad.append("the offer value is not zero")
    if not re.search(r"DOMAIN_NAME_SERVER\s*,\s*&none\b", code):
        bad.append("DOMAIN_NAME_SERVER not disabled")
    if not re.search(r"dhcps_offer_t\s+router\s*=\s*\(\s*(?:s_req\.|q->)flags\s*&\s*HAL_LWIP_DHCPS_ROUTER\s*\)"
                     r"\s*\?\s*OFFER_ROUTER\s*:\s*0\s*;", code):
        bad.append("the router is offered without being asked")
    if not re.search(r"ROUTER_SOLICITATION_ADDRESS\s*,\s*&router\b", code):
        bad.append("ROUTER_SOLICITATION_ADDRESS not set from the request")
    return bad


def test_native_backend_keeps_credentials_in_ram_and_wipes_them():
    assert storage_violations(blob(HAL_C)) == []


def test_a_backend_that_stores_to_flash_is_caught():
    crafted = ("int hal_wifi_init(void) { esp_wifi_init(); return 0; }\n"
               "int hal_wifi_start_ap(void) { esp_wifi_set_config(1, &wc); return 0; }\n")
    assert len(storage_violations(crafted)) == 3


def test_a_wipe_that_does_not_zero_through_a_volatile_is_caught():
    hal = blob(HAL_C)
    plain = hal.replace("volatile uint8_t *v = p;", "uint8_t *v = p;")
    assert plain != hal
    assert "wipe is not a volatile zeroing loop" in storage_violations(plain)
    no_zero = hal.replace("*v++ = 0;", "*v++ = 1;")
    assert no_zero != hal
    assert "wipe is not a volatile zeroing loop" in storage_violations(no_zero)


def test_the_supervisor_reaps_the_access_point_with_the_slot():
    assert reap_violations(blob(SUPERVISOR_C)) == []
    assert reap_violations("void f(void) { duneos_wifi_ap_reap(1); }") != []


def test_a_reap_outside_the_slot_teardown_function_is_caught():
    crafted = ("void teardown(void) {\n  osal_task_delete(msg.task);\n}\n"
               "#ifdef CONFIG_DUNEOS_DRV_WIFI\n"
               "void other(void) {\n  duneos_wifi_ap_reap(1);\n}\n#endif\n")
    assert reap_violations(crafted) != []
    locked = ("void teardown(void) {\n  osal_task_delete(msg.task);\n"
              "#ifdef CONFIG_DUNEOS_DRV_WIFI\n  duneos_wifi_ap_reap(1);\n#endif\n"
              "  osal_mutex_unlock(s_lock);\n}\n")
    assert reap_violations(locked) != []
    inside = ("void teardown(void) {\n  osal_task_delete(msg.task);\n"
              "  osal_mutex_unlock(s_lock);\n"
              "#ifdef CONFIG_DUNEOS_DRV_WIFI\n  duneos_wifi_ap_reap(1);\n#endif\n}\n")
    assert reap_violations(inside) == []


def test_the_http_server_pure_half_has_no_socket_and_no_heap():
    assert httpd_violations(blob(HTTPD_C), blob(HTTPD_H)) == []


def test_a_request_limit_other_than_1024_is_caught():
    h = blob(HTTPD_H).replace("HTTPD_MAX_REQUEST        1024", "HTTPD_MAX_REQUEST        2048")
    assert "HTTPD_MAX_REQUEST is not 1024" in httpd_violations(blob(HTTPD_C), h)


def test_a_crafted_http_server_with_a_socket_in_its_parser_is_caught():
    crafted = "int parse(int fd) { return recv(fd, 0, 0, 0); }\n#ifndef HTTPD_PURE_ONLY\n#endif\n"
    assert "socket call in the pure half" in httpd_violations(crafted, "httpd_poll")


def test_the_dhcp_seam_offers_no_router_unless_asked_and_no_dns():
    assert dhcps_violations(blob(DHCPS_C)) == []
    assert len(dhcps_violations("int x;")) == 4
    always = blob(DHCPS_C).replace("(q->flags & HAL_LWIP_DHCPS_ROUTER) ? OFFER_ROUTER : 0",
                                   "OFFER_ROUTER")
    assert always != blob(DHCPS_C)
    assert "the router is offered without being asked" in dhcps_violations(always)


def test_ap_smoke_uses_the_sdk_server_and_no_psk_on_argv():
    assert smoke_violations(blob(SMOKE_C), blob(SMOKE_YAML)) == []


def test_a_crafted_ap_smoke_with_raw_sockets_is_caught():
    bad = smoke_violations("int f(void){ return socket(2,1,0); } /* HTTP/1.1 */ \"HTTP/1.1\"",
                           "sources: []")
    assert "raw socket call" in bad and "manifest lacks $SDK/net/httpd.c" in bad
