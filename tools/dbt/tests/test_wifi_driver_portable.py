"""OSAL-04: the WiFi driver reaches the Espressif blob only through the WiFi HAL.

`drv_wifi.c`, `wifi_netif.c` and `drv_raw80211.c` compile on the host with a
fake `hal_wifi`, so they may name no ESP-IDF header or identifier. Everything
ESP-IDF moved under `arch/xtensa_esp32s3/hal/`. Reads the git index (LEG-38),
strips comments, and checks:

- AC1: no SDK include and no SDK identifier in the two portable WiFi files;
- AC3: no `esp_wifi_*()` call anywhere under `kernel/` except the BLE probe;
- AC4: NVS, the default event loop and `esp_wifi_init` each have one caller;
- AC5: `hal_wifi.h` carries no ESP-IDF type;
- AC6: `drv_raw80211.c` includes no ESP-IDF header and the blob-internal
  override sits under `arch/xtensa_esp32s3/hal/`.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

NET = "kernel/duneos_kernel/src/drivers/net/"
PORTABLE = [NET + "drv_wifi.c", NET + "wifi_netif.c"]
RAW = NET + "drv_raw80211.c"
HAL_H = "kernel/duneos_kernel/include/duneos/hal_wifi.h"
ARCH_HAL = "arch/xtensa_esp32s3/hal/"
BLE_PROBE = "kernel/duneos_kernel/src/diag/ble_probe.c"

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


def test_no_esp_wifi_call_under_kernel_but_the_ble_probe():
    offenders = []
    for path in git("ls-files", "--", "kernel/").split():
        if path == BLE_PROBE or not path.endswith((".c", ".h")):
            continue
        if _ESP_WIFI_CALL.search(strip_comments(blob(path))):
            offenders.append(path)
    assert offenders == []


def _callers(name):
    found = {}
    for path in git("ls-files", "--", "*.c").split():
        src = strip_comments(blob(path))
        if not re.search(r"\b" + name + r"\s*\(", src):
            continue
        funcs = re.finditer(r"^[A-Za-z_][\w \*]*?\b(\w+)\([^;{]*\)\s*\{", src, flags=re.M)
        starts = [(m.start(), m.group(1)) for m in funcs]
        for hit in re.finditer(r"\b" + name + r"\s*\(", src):
            owner = [n for s, n in starts if s <= hit.start()][-1]
            found.setdefault(path, set()).add(owner)
    return found


def test_bring_up_has_one_caller():
    hal = ARCH_HAL + "hal_wifi.c"
    for name in ("nvs_flash_init", "esp_wifi_init"):
        assert _callers(name) == {hal: {"hal_wifi_init"}}, name
    # The plain-ESP32 Ethernet HAL makes its own default event loop; the WiFi
    # path has exactly one.
    loops = _callers("esp_event_loop_create_default")
    assert loops.pop(hal) == {"hal_wifi_init"}
    assert set(loops) <= {"arch/xtensa_esp32/hal/hal_eth.c"}


def test_hal_header_is_sdk_free_and_returns_errno():
    code = strip_comments(blob(HAL_H))
    assert not re.search(r"\besp_\w+|\bwifi_\w+_t\b|\bcyw43\w*|#\s*include\s*[<\"](?:esp|lwip|freertos)", code)
    for proto in re.finditer(r"^(\w[\w\s\*]*?)\s+(hal_wifi_\w+)\(", code, flags=re.M):
        assert proto.group(1).strip() in ("int", "void"), proto.group(2)


def test_blob_override_lives_under_the_arch_hal():
    override = "ieee80211_raw_frame_sanity_check"
    holders = [p for p in git("ls-files", "--", "*.c").split()
               if re.search(r"\b" + override + r"\s*\(", strip_comments(blob(p)))]
    assert holders == [ARCH_HAL + "hal_raw80211.c"]
    assert "-zmuldefs" in blob("kernel/duneos_kernel/CMakeLists.txt")
