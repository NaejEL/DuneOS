"""The balancing app's rules that no host suite can see: what its sources may open, how it may exit,
where its control thread asks to run, and which thresholds the controller may decide on.

Read from the git index (`git ls-files` + `git show :path`), never the working tree.
"""
import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
APP = "apps/user/bala"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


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
    """AC2, transitively: the IMU and base calls of bala_run.c, and the helpers that open or close a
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
        ("bala.c", "open", '"/dev/klog"'),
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
    assert {"BALA_ARM_S", "BALA_FALL_LEAN", "BALA_OSC_STEP", "BALA_TRIM_MAX_DEG"} <= thresholds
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
