"""NET-SVC-01 structural gates. Reads the git index (LEG-38).

- AC3: ABI 18 with its additive comment; hal_wifi.h names no ESP-IDF type;
- AC24: hostapd, dnsmasq and networking use no raw `select(...) <= 0`, and their state
  files are written in place after the first write;
- AC26: no board init.yaml or profile starts hostapd or dnsmasq, `networking` starts only
  with `restart: no`, and no image carries an interfaces, hostapd or dnsmasq file.
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"
HAL_WIFI_H = "kernel/duneos_kernel/include/duneos/hal_wifi.h"
SERVICES = ("hostapd", "dnsmasq", "networking")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def indexed(path):
    return _git("show", f":{path}")


def tracked(pathspec):
    return [p for p in _git("ls-files", "--", pathspec).split("\n") if p]


def test_abi_is_18_with_an_additive_comment():
    text = indexed(ABI_H)
    assert re.search(r"#define DUNEOS_ABI_VERSION\s+18\b", text)
    assert re.search(r"v18:.*duneos_wifi_ap_start", text, re.S)
    assert "Additive and backward-compatible" in text.split("v18:")[1].split("*/")[0]


def test_hal_wifi_header_names_no_esp_idf_type():
    text = re.sub(r"/\*.*?\*/|//[^\n]*", "", indexed(HAL_WIFI_H), flags=re.S)
    assert not re.search(r"#\s*include\s*[<\"](esp|freertos|lwip|soc)", text)
    assert not re.search(r"\b(wifi_auth_mode_t|wifi_cipher_type_t|wifi_config_t|esp_err_t|"
                         r"WIFI_AUTH_|WIFI_CIPHER_TYPE_|wifi_pmf_config_t)", text)


_RAW_SELECT = re.compile(r"\bselect\s*\([^;]*\)\s*<=\s*0")


def _service_sources(name):
    return [p for p in tracked(f"apps/system/{name}") if p.endswith((".c", ".h"))]


def test_services_have_no_raw_select_timeout_test():
    for name in SERVICES:
        files = _service_sources(name)
        assert files, f"apps/system/{name} has no source"
        for path in files:
            assert not _RAW_SELECT.search(indexed(path)), f"{path}: raw select(...) <= 0"


def test_state_files_are_written_in_place_after_the_first_write():
    """Each service opens its state file with O_TRUNC and no unlink/rename dance: with WiFi up
    /tmp is below its chunk threshold, so the first write must keep its chunk."""
    for name in SERVICES:
        text = "".join(indexed(p) for p in _service_sources(name))
        if "/tmp/state/" not in text:
            continue
        assert "O_TRUNC" in text, f"{name}: no in-place rewrite of its state file"
        assert not re.search(r"\b(unlink|remove|rename)\s*\(\s*[A-Z_]*STATE", text), name


def _init_entries(doc):
    out = []
    for key in ("init_flash", "init_sd", "init"):
        out += doc.get(key) or []
    for key in ("services", "boot"):
        out += doc.get(key) or []
    return out


def _entry_name(entry):
    path = entry.get("path", "") if isinstance(entry, dict) else str(entry)
    return Path(path).name.removesuffix(".dap")


def test_no_init_starts_hostapd_or_dnsmasq_and_networking_never_restarts():
    docs = {p: yaml.safe_load(indexed(p)) or {} for p in
            tracked("boards") + tracked("profiles") if p.endswith((".yaml", ".yml"))
            and (p.endswith("init.yaml") or p.endswith("profile.yaml"))}
    assert docs
    for path, doc in docs.items():
        for entry in _init_entries(doc):
            name = _entry_name(entry)
            assert name not in ("hostapd", "dnsmasq"), f"{path}: starts {name}"
            if name == "networking":
                assert entry.get("restart") in ("no", False), f"{path}: networking must be restart: no"


def test_no_image_carries_a_network_configuration_file():
    forbidden = {"/etc/hostapd/hostapd.conf", "/etc/dnsmasq.conf", "/etc/network/interfaces",
                 "etc/hostapd/hostapd.conf", "etc/dnsmasq.conf", "etc/network/interfaces"}
    uncommented = lambda t: "\n".join(l for l in t.splitlines() if not l.lstrip().startswith("#"))
    for path in tracked("profiles") + tracked("boards"):
        if not path.endswith((".yaml", ".yml")):
            continue
        text = uncommented(indexed(path))
        for f in forbidden:
            assert f not in text, f"{path} stages {f}"
    for path in tracked("boards") + tracked("profiles"):
        assert Path(path).name not in {"hostapd.conf", "dnsmasq.conf", "interfaces"}, path
