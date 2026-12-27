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


# --- the app's sources: file calls, exits, thresholds ---------------------------

def _sources() -> dict[str, str]:
    names = [p for p in _git("ls-files", "--", APP).splitlines()
             if p.startswith(f"{APP}/") and "/" not in p[len(APP) + 1:] and p.endswith((".c", ".h"))]
    return {Path(p).name: _git("show", f":{p}") for p in names}


def _calls(text: str, name: str):
    """(offset, first argument, whole argument text) of each call of `name` outside a longer identifier."""
    for m in re.finditer(rf"(?<![\w.>])({name})\s*\(", text):
        depth, i = 1, m.end()
        while i < len(text) and depth:
            depth += {"(": 1, ")": -1}.get(text[i], 0)
            i += 1
        args = text[m.end():i - 1]
        yield m.start(), args.split(",")[0].strip(), args


def test_the_control_loop_reaches_no_file_call():
    src = _sources()
    for unit in ("bala_run.c", "bala_ctrl.c", "bala_est.c", "bala_cmd.c", "bala_log.c", "bala_model.c",
                 "bala_frame.c", "bala_trick.c"):
        for name in ("open", "write", "close", "mkdir"):
            found = list(_calls(src[unit], name))
            assert not found, f"{unit} calls {name}(): the control thread never makes a file call"


def _body(text: str, name: str) -> str | None:
    """The text of the function `name` defined at the start of a line of `text`, or None."""
    m = re.search(rf"^[A-Za-z_][\w \t\*]*\b{name}\s*\([^;{{]*\)\s*\{{", text, re.M)
    if not m:
        return None
    depth, i = 1, m.end()
    while i < len(text) and depth:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
    return text[m.end():i]


def test_nothing_the_control_loop_calls_in_the_sdk_makes_a_file_call():
    """Transitively: the IMU and base calls of bala_run.c, and the helpers that open or close a
    device, are not file calls. The IMU is started again on the base's bus (imu_init_bus), not reopened."""
    run = _sources()["bala_run.c"]
    for name in ("imu_open", "imu_close", "bala_hw_open", "bala_hw_open_bus", "bala_hw_close"):
        assert not list(_calls(run, name)), f"bala_run.c calls {name}(), which opens or closes a device"
    checked = 0
    for path in ("sdk/sensor/imu.c", "sdk/motor/libm5bala.c", "sdk/i2c/smbus.c"):
        sdk = _git("show", f":{path}")
        for name in sorted(set(re.findall(r"\b((?:imu|m5bala|smbus)_\w+)\s*\(", run))):
            body = _body(sdk, name)
            if body is None:
                continue
            checked += 1
            for call in ("open", "write", "close", "mkdir"):
                assert not list(_calls(body, call)), f"{path}: {name}() calls {call}()"
    assert checked >= 5


WRITE_FLAGS = re.compile(r"O_WRONLY|O_RDWR|O_CREAT|O_TRUNC|O_APPEND")


def test_every_write_or_mkdir_targets_the_card_the_telemetry_file_the_klog_or_the_conf():
    src = _sources()
    seen = set()
    for unit, text in src.items():
        if not unit.endswith(".c"):
            continue
        for _, target, args in _calls(text, "open"):
            if WRITE_FLAGS.search(args):
                seen.add((unit, "open", target))
        for _, target, _ in _calls(text, "mkdir"):
            seen.add((unit, "mkdir", target))
    allowed = {
        ("bala.c", "open", '"/dev/kmsg"'),
        ("bala.c", "open", "LIVE_PATH"),
        ("bala.c", "open", "TELEMETRY_PATH"),
        ("bala.c", "open", "path"),
        ("bala.c", "mkdir", "path"),
        ("bala_hw.c", "open", "BALA_BASE_DEV"),
        ("bala_led_dev.c", "open", "path"),
    }
    assert seen <= allowed, f"a write-mode open or mkdir that is not on the list: {sorted(seen - allowed)}"

    bala = src["bala.c"]
    assert '#define TELEMETRY_PATH   "/tmp/bala.txt"' in bala
    rec_open = bala[bala.index("static int rec_open"):bala.index("static int rec_write")]
    assert "O_EXCL" in rec_open, "the recording opens a new file only"
    assert '#define BALA_REC_DIR        "/sd/bala"' in src["bala_log.h"]
    assert 'BALA_REC_DIR "/%04u-%u.csv"' in src["bala_rec.c"]
    conf_save = bala[bala.index("static const char *write_conf"):bala.index("static bool balancing")]
    assert 'duneos_data_path("bala", "bala.conf"' in conf_save
    assert any("/dev/ledstrip" in text for text in src.values()), "the LED node path is named somewhere"
    assert '"/dev/' in src["bala_hw.h"] or '"/dev/' in src["bala_hw.c"]


def test_every_exit_after_the_display_opens_is_zero_four_ten_or_eleven():
    bala = _sources()["bala.c"]
    display = bala.index("bala_ui_open(&s_ui)")
    app_main = bala.index("void app_main(void)")
    checked = 0
    for name in ("leave", "duneos_exit"):
        for pos, _, args in _calls(bala, name):
            parts = [a.strip() for a in args.split(",")]
            code = parts[1] if name == "leave" else parts[0]
            if re.match(r"^(void\s+)?(const\s+)?char|^int\s", parts[0]) or not re.fullmatch(r"\d+", code):
                continue
            checked += 1
            if app_main < pos < display:
                assert int(code) in (0, 2, 3, 4, 10, 11), (name, code)
            else:
                assert int(code) in (0, 4, 10, 11), f"{name}({args}) after the display opened"
    assert checked >= 6


def test_the_control_thread_asks_for_its_place():
    run = _sources()["bala_run.c"]
    assert re.search(r"#define THREAD_PRIO\s+20\b", run)
    assert re.search(r"#define THREAD_CORE\s+1\b", run)
    assert "a.schedparam.sched_priority = THREAD_PRIO | (int)DUNEOS_SCHED_CORE(THREAD_CORE);" in run


# What the controller may use outside its defaults: the angle unit and the physical sizes.
PHYSICAL = {"BALA_DEG", "BALA_NX"}


def test_no_threshold_macro_decides_in_the_controller():
    src = _sources()
    header, ctrl = src["bala_ctrl.h"], src["bala_ctrl.c"]
    macros = set(re.findall(r"^#define (BALA_[A-Z0-9_]+)\b", header, re.M)) - PHYSICAL
    thresholds = {m for m in macros if re.search(rf"^#define {m}\s+[\(\d]", header, re.M)}
    assert {"BALA_ARM_S", "BALA_FALL_LEAN", "BALA_RAMP_S", "BALA_TRIM_MAX_DEG"} <= thresholds
    start = ctrl.index("bala_ctrl_cfg_t bala_ctrl_cfg_default(void)")
    body = ctrl[:start] + ctrl[ctrl.index("\n}\n", start):]
    used = sorted(m for m in thresholds if re.search(rf"\b{m}\b", body))
    assert not used, f"bala_ctrl.c decides on {used}: give each a bala_ctrl_cfg_t field filled from bala_conf_t"


def test_every_register_constant_of_the_base_and_the_power_chip_cites_its_source():
    for path in ("sdk/motor/libm5bala.c", "sdk/sensor/libip5306.c"):
        lines = _git("show", f":{path}").splitlines()
        defs = [i for i, ln in enumerate(lines) if re.match(r"#define\s+\w*(REG|IP5306)_\w+\s+0x", ln)]
        assert defs, path
        for i in defs:
            near = lines[i] + (lines[i - 1] if i else "")
            assert "source:" in near, f"{path}:{i + 1} has no `source:` comment: {lines[i]}"


def test_every_model_field_says_where_its_value_comes_from():
    """Each field of bala_model_t has a comment that starts with measured, documented, fitted or assumed."""
    text = _sources()["bala_model.h"]
    body = re.search(r"typedef struct \{(.*?)\} bala_model_t;", text, re.S)
    assert body, "bala_model_t not found in bala_model.h"
    fields = re.findall(r"^\s+float\s+(\w+);\s*/\*\s*(\w+)", body.group(1), re.M)
    declared = re.findall(r"^\s+float\s+(\w+);", body.group(1), re.M)
    assert declared and [f for f, _ in fields] == declared, "a field has no comment right after it"
    for name, word in fields:
        assert word in ("measured", "documented", "fitted", "assumed"), \
            f"bala_model_t.{name} is commented '{word}', not measured/documented/fitted/assumed"
