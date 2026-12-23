"""The balancing app's manifest, its control thread and its exit paths, and the boot service.

Reads the git index (LEG-38). Constructs nothing the app builds.
"""

import re
import subprocess
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

from dbt.capability_map import PERM_NAMES

REPO_ROOT = Path(__file__).resolve().parents[3]
APP = "apps/user/bala"
SAFE = "apps/system/bala_safe"
PERM = {name.removeprefix("DUNEOS_PERM_"): bit for bit, name in PERM_NAMES.items()}


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _tracked(prefix):
    return [p for p in _git("ls-files", prefix).splitlines()]


def _blob(path):
    return _git("show", f":{path}")


def _strip(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


@pytest.fixture(scope="module")
def manifest():
    return yaml.safe_load(_blob(f"{APP}/duneos.yaml"))


@pytest.fixture(scope="module")
def app_c():
    return {p: _strip(_blob(p)) for p in _tracked(APP) if p.endswith(".c")}


# --- the manifest -----------------------------------------------------------

def test_the_manifest_declares_what_the_spec_says(manifest):
    assert manifest["category"] == "tools"
    assert manifest["icon"] == "bala"
    assert manifest["heap_size"] > 0
    want = (PERM["GPIO"] | PERM["SPI"] | PERM["I2C"] | PERM["FS_READ"] | PERM["FS_WRITE"]
            | PERM["INPUT"] | PERM["FB"] | PERM["NET"])
    assert manifest["permissions"] == want
    assert manifest["capabilities"] == ["display", "imu", "ledstrip"]
    assert manifest["requires"] == {"imu": True}


def test_the_manifest_links_the_sdk_pieces(manifest):
    sources = "\n".join(manifest["sources"])
    for needed in ("$SDK/control/control.c", "$SDK/motor/libm5bala.c", "$SDK/i2c/smbus.c",
                   "$SDK/ui/ui.c", "$SDK/ui/ui_themes.c", "$SDK/ui/ui_statusbar.c",
                   "$SDK/ui/ui_action_menu.c", "$SDK/ui/ui_action_menu_draw.c",
                   "$SDK/ui/ui_gauge.c", "$SDK/input/libinput.c", "$SDK/input/libinput_fd.c"):
        assert needed in sources, needed
    assert len(manifest["sources"]) == len(set(manifest["sources"])), "a source is listed twice"


def test_the_icon_exists_with_its_svg():
    files = _tracked(APP)
    assert f"{APP}/icon.svg" in files


# --- the control thread -----------------------------------------------------

def _thread_file(app_c):
    owners = [p for p, t in app_c.items() if "TIMER_ABSTIME" in t]
    assert len(owners) == 1, owners
    return owners[0]


def test_one_pthread_with_an_explicit_stack_and_absolute_pacing(app_c):
    text = "\n".join(app_c.values())
    assert len(re.findall(r"\bpthread_create\s*\(", text)) == 1
    assert "pthread_attr_setstacksize" in text
    assert "clock_nanosleep" in text and "CLOCK_MONOTONIC" in text


def test_the_control_thread_does_no_display_file_or_format_call(app_c):
    path = _thread_file(app_c)
    text = app_c[path]
    for banned in (r"\bgfx_", r"\bui_", r"\bopen\s*\(", r"\bwrite\s*\(", r"printf"):
        assert not re.search(banned, text), f"{path} matches {banned}"


# --- the exit paths ---------------------------------------------------------

def test_the_exit_paths_zero_the_motors_and_log_why(app_c):
    text = "\n".join(app_c.values())
    assert len(re.findall(r"\bm5bala_stop\s*\(", text)) >= 2
    assert "duneos_input_select" in text
    assert not re.search(r"\bselect\s*\([^;]*\)\s*<=\s*0", text)
    raw = _all_raw(app_c)
    assert "bala: motors 0 (" in raw
    for reason in ("exit", "stop", "fall", "fault", "disable", "start"):
        assert f'"{reason}"' in raw, reason


def _all_raw(app_c):
    return "\n".join(_blob(p) for p in app_c)


def test_signal_handlers_only_set_a_flag(app_c):
    text = "\n".join(app_c.values())
    handlers = re.findall(r"static\s+void\s+(\w+)\s*\(\s*int\s+\w*\s*\)\s*\{([^}]*)\}", text)
    assert handlers, "no signal handler found"
    for name, body in handlers:
        assert re.fullmatch(r"\s*\w+\s*=\s*\w+\s*;\s*", body), f"{name} does more than set a flag"


# --- the motors are never enabled by a file ---------------------------------

def test_no_config_key_enables_the_motors():
    conf = _tracked(APP)
    conf_c = [p for p in conf if p.endswith("bala_conf.c")]
    assert conf_c, "no bala_conf.c"
    text = _strip(_blob(conf_c[0]))
    assert not re.search(r'"motors"', text), "bala.conf has a motors key"


# --- bala_safe --------------------------------------------------------------

def test_bala_safe_is_i2c_only_with_no_display_and_no_heap_pool():
    m = yaml.safe_load(_blob(f"{SAFE}/duneos.yaml"))
    assert m["permissions"] == PERM["I2C"] | PERM["GPIO"]
    assert not m.get("heap_size")
    assert "display" not in (m.get("capabilities") or [])
    assert "$SDK/motor/libm5bala.c" in "\n".join(m["sources"])


def test_bala_safe_logs_its_line_and_exits_zero_without_a_base():
    text = "\n".join(_strip(_blob(p)) for p in _tracked(SAFE) if p.endswith(".c"))
    raw = "\n".join(_blob(p) for p in _tracked(SAFE) if p.endswith(".c"))
    assert "bala_safe: base zeroed" in raw
    assert "m5bala_stop" in text
    assert not re.search(r"\b(gfx_|ui_|pthread_create)", text)


# --- the profile ------------------------------------------------------------

def test_the_core_profile_ships_both_and_zeroes_the_base_before_the_launcher():
    p = expand_doc(yaml.safe_load(_blob("profiles/m5stack-core-default/profile.yaml")))
    assert "bala" in p["apps_flash"] and "bala_safe" in p["apps_flash"]
    init = [e["path"] for e in p["init_flash"]]
    assert "/bin/bala_safe.dap" in init
    assert init.index("/bin/bala_safe.dap") < init.index("/bin/launcher.dap")
    entry = next(e for e in p["init_flash"] if e["path"] == "/bin/bala_safe.dap")
    assert entry["restart"] in ("no", False)
