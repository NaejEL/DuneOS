"""OSAL-04: the WiFi driver reaches the Espressif blob only through the WiFi HAL.

`drv_wifi.c`, `wifi_netif.c` and `drv_raw80211.c` compile on the host with a
fake `hal_wifi`, so they may name no ESP-IDF header or identifier. Everything
ESP-IDF moved under `arch/xtensa_esp32s3/hal/`. Reads the git index (LEG-38),
strips comments, and checks:

- AC1: no SDK include and no SDK identifier in the two portable WiFi files;
- AC3: no `esp_wifi_*()` call anywhere under `kernel/` except the BLE probe;
- AC4: NVS, the transport, the default event loop and `esp_wifi_init` each have one caller
  per backend, in its own `hal_wifi_init`;
- AC5: `hal_wifi.h` carries no ESP-IDF type;
- AC6: `drv_raw80211.c` includes no ESP-IDF header and the blob-internal
  override sits under `arch/xtensa_esp32s3/hal/`.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

NET = "kernel/duneos_kernel/src/drivers/net/"
PORTABLE = [NET + "drv_wifi.c", NET + "wifi_netif.c", NET + "wifi_ap_netif.c",
            NET + "netdev.c", NET + "netdev_ioctl.c"]
RAW = NET + "drv_raw80211.c"
HAL_H = "kernel/duneos_kernel/include/duneos/hal_wifi.h"
ARCH_HAL = "arch/xtensa_esp32s3/hal/"

_COMMENTS = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)
_FORBIDDEN_INCLUDE = re.compile(
    r'#\s*include\s*[<"](?:esp_[^>"]*|nvs[^>"]*|freertos/[^>"]*|'
    r'lwip_default_hooks\.h|sdkconfig\.h)[>"]')
_FORBIDDEN_IDENT = re.compile(
    r"\b(?:esp_\w*|heap_caps_\w*|nvs_\w*|MALLOC_CAP_\w*|CONFIG_LWIP_\w*|"
    r"WIFI_(?:AUTH|MODE|IF|SCAN|EVENT|INIT_CONFIG|STORAGE|PS|CIPHER)_\w*|"
    r"wifi_ap_record_t|wifi_auth_mode_t|wifi_config_t|wifi_init_config_t|"
    r"wifi_mode_t|wifi_interface_t|wifi_scan_config_t)\b")
_ESP_WIFI_CALL = re.compile(r"\besp_wifi_[a-z0-9_]+\s*\(")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def strip_comments(text):
    def keep(m):
        s = m.group(0)
        return s if s.startswith('"') else "\n" * s.count("\n")
    return _COMMENTS.sub(keep, text)


def strip_code_strings(text):
    return re.sub(r'"(?:\\.|[^"\\\n])*"', '""', text)


def portable_violations(text):
    code = strip_code_strings(strip_comments(text))
    bad = [m.group(0) for m in _FORBIDDEN_INCLUDE.finditer(strip_comments(text))]
    bad += [m.group(0) for m in _FORBIDDEN_IDENT.finditer(code)]
    return bad


def test_portable_wifi_files_name_no_sdk():
    for path in PORTABLE + [RAW]:
        assert portable_violations(blob(path)) == [], path


def test_scanner_catches_each_forbidden_form():
    for crafted in ('#include "esp_wifi.h"\n', "#include <nvs_flash.h>\n",
                    "#include <freertos/FreeRTOS.h>\n",
                    '#include "lwip_default_hooks.h"\n',
                    "int x = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);\n",
                    "esp_err_t e;\n", "int m = WIFI_AUTH_OPEN;\n",
                    "wifi_ap_record_t r;\n", "#ifdef CONFIG_LWIP_DEBUG\n"):
        assert portable_violations(crafted), crafted
    assert portable_violations("/* esp_wifi_start */ int WIFI_CONNECT_OK;\n") == []


def test_a_crafted_radio_call_in_the_soft_ap_netif_is_caught():
    """WIFI-AP-01 AC2: the soft-AP interface is portable, so a radio call in it fails."""
    real = blob(NET + "wifi_ap_netif.c")
    assert portable_violations(real) == []
    assert portable_violations(real + "\nstatic void x(void) { esp_wifi_set_mode(3); }\n")


def test_no_esp_wifi_call_under_kernel():
    offenders = []
    for path in git("ls-files", "--", "kernel/").split():
        if not path.endswith((".c", ".h")):
            continue
        if _ESP_WIFI_CALL.search(strip_comments(blob(path))):
            offenders.append(path)
    assert offenders == []


def _owners(name, src):
    """Names of the functions that call `name` in comment-stripped C source `src`."""
    funcs = re.finditer(r"^[A-Za-z_][\w \*]*?\b(\w+)\([^;{]*\)\s*\{", src, flags=re.M)
    starts = [(m.start(), m.group(1)) for m in funcs]
    return sorted({[n for s, n in starts if s <= hit.start()][-1]
                   for hit in re.finditer(r"\b" + name + r"\s*\(", src)})


def _callers(name, sources=None):
    """path -> list of the functions that call `name`, one entry per call."""
    if sources is None:
        sources = {p: strip_comments(blob(p)) for p in git("ls-files", "--", "*.c").split()
                   if not p.startswith("tests/")}
    return {path: owners for path, src in sources.items()
            if (owners := _owners(name, src))}


# Each backend of hal_wifi.h brings its radio up once, in its own hal_wifi_init: a second
# caller anywhere would start the driver twice. A backend calls the steps its radio needs
# and no others: the on-chip radio needs NVS, the companion's does not.
BACKENDS = {
    ARCH_HAL + "wifi_blob.c": ("nvs_flash_init", "esp_wifi_init_internal"),
    ARCH_HAL + "hal_wifi_idf.c": ("nvs_flash_init", "esp_wifi_init"),
    ARCH_HAL + "hal_wifi_hosted.c": ("esp_wifi_init", "esp_hosted_init"),
}
# The on-chip radio is brought up under hal_wifi_init by wifi_backend_up (wifi_backend.h). ESP-IDF's
# backend starts NVS and the default loop through wifi_shared_up (wifi_shared.h, host tested), whose
# ops table points at two helpers.
DELEGATES = {
    (ARCH_HAL + "wifi_blob.c", "nvs_flash_init"): ["nvs_up"],
    (ARCH_HAL + "wifi_blob.c", "esp_wifi_init_internal"): ["driver_up"],
    (ARCH_HAL + "hal_wifi_idf.c", "nvs_flash_init"): ["shared_nvs_init"],
    (ARCH_HAL + "hal_wifi_idf.c", "esp_wifi_init"): ["wifi_backend_up"],
    (ARCH_HAL + "hal_wifi_idf.c", "esp_event_loop_create_default"): ["shared_loop_create"],
}
BRING_UP_CALLS = ("nvs_flash_init", "esp_wifi_init", "esp_wifi_init_internal", "esp_hosted_init")
# The companion firmware backend (hal_companion_hosted.c) needs the esp_hosted link without the
# WiFi stack on top of it, so the hosted backend has one more entry point that starts the
# transport: it does so only while hal_wifi_init has not, and shares its state.
LINK_ONLY = ARCH_HAL + "hal_wifi_hosted.c"
LINK_OWNERS = ["hal_wifi_hosted_link_up", "hal_wifi_init"]
LINK_CALLS = ("esp_hosted_init",)


def bring_up_violations(sources):
    bad = []
    for name in BRING_UP_CALLS:
        found = _callers(name, sources)
        for path, owners in found.items():
            if path not in BACKENDS or name not in BACKENDS[path]:
                bad.append(f"{name} called in {path}")
            elif owners != ["hal_wifi_init"] and owners != DELEGATES.get((path, name)) and not (
                    path == LINK_ONLY and name in LINK_CALLS and owners == LINK_OWNERS):
                bad.append(f"{name} called {owners} in {path}")
        for path, calls in BACKENDS.items():
            if name in calls and path in sources and path not in found:
                bad.append(f"{name} never called in {path}")
    for (path, _call), helpers in DELEGATES.items():
        if path not in sources:
            continue
        for helper in (h for h in helpers if h.startswith("shared_")):
            if _owners(helper, sources[path]) != [helper]:
                bad.append(f"delegate {helper} called directly in {path}")
            if len(re.findall(r"=\s*" + helper + r"\b", sources[path])) != 1:
                bad.append(f"delegate {helper} not reachable only through the ops table in {path}")
    return bad


def test_bring_up_has_one_caller_per_backend():
    sources = {p: strip_comments(blob(p)) for p in git("ls-files", "--", "*.c").split() if not p.startswith(("tests/", "tools/netref/"))}
    assert set(BACKENDS) <= set(sources)
    assert bring_up_violations(sources) == []
    # The plain-ESP32 Ethernet HAL makes its own default event loop; each WiFi backend
    # has exactly one.
    loops = _callers("esp_event_loop_create_default", sources)
    for path in set(BACKENDS) - {ARCH_HAL + "wifi_blob.c"}:
        assert loops.pop(path) in (["hal_wifi_init"], LINK_OWNERS if path == LINK_ONLY else None,
                                   DELEGATES.get((path, "esp_event_loop_create_default")))
    assert _callers("wifi_shared_up", sources)[ARCH_HAL + "hal_wifi_idf.c"] == ["wifi_backend_up"]
    ups = _callers("wifi_backend_up", sources)
    assert ups.pop(ARCH_HAL + "hal_wifi.c") == ["hal_wifi_init"]
    assert set(ups) == {ARCH_HAL + "wifi_blob.c", ARCH_HAL + "hal_wifi_idf.c"}   # the two definitions
    assert set(loops) <= {"arch/xtensa_esp32/hal/hal_eth.c"}


def test_a_second_bring_up_caller_is_caught():
    hosted = ARCH_HAL + "hal_wifi_hosted.c"
    ok = "int hal_wifi_init(void) {\n    esp_hosted_init();\n    esp_wifi_init(0);\n    return 0;\n}\n"
    assert bring_up_violations({hosted: ok}) == []
    twice = ok + "int other(void) {\n    esp_hosted_init();\n    return 0;\n}\n"
    assert bring_up_violations({hosted: twice}) != []
    elsewhere = {hosted: ok, "kernel/x.c": "int f(void) {\n    esp_wifi_init(0);\n}\n"}
    assert bring_up_violations(elsewhere) != []
    assert bring_up_violations({hosted: ok + "int g(void) {\n    nvs_flash_init();\n}\n"}) != []
    assert bring_up_violations({hosted: "int hal_wifi_init(void) {\n    return 0;\n}\n"}) != []
    wifi = ARCH_HAL + "hal_wifi_idf.c"
    shared = ("static int shared_nvs_init(void) {\n    return nvs_flash_init();\n}\n"
              "static int shared_loop_create(void) {\n    return esp_event_loop_create_default();\n}\n"
              "static const ops_t o = {\n    .nvs_init = shared_nvs_init,\n    .loop_create = shared_loop_create,\n};\n"
              "int wifi_backend_up(void) {\n    esp_wifi_init(0);\n    return wifi_shared_up(&o);\n}\n")
    assert bring_up_violations({wifi: shared}) == []
    stray = shared + "int sneaky(void) {\n    return shared_nvs_init();\n}\n"
    assert bring_up_violations({wifi: stray}) != []
    assert bring_up_violations({wifi: shared.replace(".loop_create = shared_loop_create", ".loop_create = 0")}) != []


def test_hal_header_is_sdk_free_and_returns_errno():
    code = strip_comments(blob(HAL_H))
    assert not re.search(r"\besp_\w+|\bwifi_\w+_t\b|\bcyw43\w*|#\s*include\s*[<\"](?:esp|lwip|freertos)", code)
    for proto in re.finditer(r"^(\w[\w\s\*]*?)\s+(hal_wifi_\w+)\(", code, flags=re.M):
        allowed = ("int", "void", "unsigned") if proto.group(2) == "hal_wifi_ap_caps" else ("int", "void")
        assert proto.group(1).strip() in allowed, proto.group(2)


def test_blob_override_lives_under_the_arch_hal():
    override = "ieee80211_raw_frame_sanity_check"
    holders = [p for p in git("ls-files", "--", "*.c").split()
               if re.search(r"\b" + override + r"\s*\(", strip_comments(blob(p)))]
    assert holders == [ARCH_HAL + "hal_raw80211.c"]
    assert "-zmuldefs" in blob("kernel/duneos_kernel/CMakeLists.txt")


def test_stack_up_is_owned_by_the_registry_not_the_wifi_driver():
    """NET-CORE-01 AC22: duneos_net_stack_up() answers for any link, so WiFi does not define it."""
    define = re.compile(r"^\s*(?:bool|int)\s+duneos_net_stack_up\s*\(", re.M)
    assert not define.search(strip_comments(blob(NET + "drv_wifi.c")))
    assert define.search(strip_comments(blob(NET + "netdev.c")))
    assert define.search("bool duneos_net_stack_up(void) { return 1; }")
