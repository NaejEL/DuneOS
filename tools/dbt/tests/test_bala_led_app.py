"""LED-02 — the M5Bala's LED bars in the balancing app: the control loop stays out of it, the
headless modes cannot enable the motors, the pure unit has no writable static, the boot blank,
the profile and the board script. Tracked content is read from the git index (LEG-38).
"""

import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

BALA = "apps/user/bala"
LEDS = "apps/user/bala_leds"
SAFE = "apps/system/bala_safe"
SCRIPT = "tests/board/led-m5.yaml"
LED_UNIT = (f"{BALA}/bala_led.c", f"{BALA}/bala_led.h", f"{BALA}/bala_led_dev.c", f"{BALA}/bala_led_dev.h",
            f"{BALA}/bala_led_fx.c", f"{BALA}/bala_led_board.h", f"{BALA}/bala_led_snap.h",
            f"{LEDS}/bala_led_cli.c", f"{LEDS}/bala_led_cli.h", f"{LEDS}/bala_leds.c")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _blob(path):
    return _git("show", f":{path}")


def _tracked(prefix):
    return _git("ls-files", prefix).splitlines()


def _strip(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def _bala_sources():
    return {p: _strip(_blob(p)) for p in _tracked(BALA) if p.endswith(".c") and "/" not in p[len(BALA) + 1:]}


# --- AC7 ---------------------------------------------------------------------

def test_the_control_thread_never_touches_the_bars():
    text = _strip(_blob(f"{BALA}/bala_run.c")) + _strip(_blob(f"{BALA}/bala_run.h"))
    assert not re.search(r"\bled_|ledstrip|bala_led", text)


def test_one_thread_is_created_in_the_whole_app():
    creates = [p for p, text in _bala_sources().items() if "pthread_create" in text]
    assert creates == [f"{BALA}/bala_run.c"]
    assert _bala_sources()[f"{BALA}/bala_run.c"].count("pthread_create") == 1


def test_the_strip_is_driven_only_from_the_main_task_and_the_leds_bin():
    users = []
    for p in _tracked(BALA) + _tracked(LEDS):
        if not p.endswith((".c", ".h")):
            continue
        text = _strip(_blob(p))
        if re.search(r"bala_led_dev_tick|bala_led_dev_open|bala_led_dev_init", text):
            users.append(p)
    assert sorted(users) == [f"{BALA}/bala.c", f"{BALA}/bala_led_board.h", f"{BALA}/bala_led_dev.c",
                             f"{BALA}/bala_led_dev.h", f"{LEDS}/bala_led_cli.c"]


def test_the_headless_led_modes_are_not_in_the_resident_app():
    text = _strip(_blob(f"{BALA}/bala.c")) + _strip(_blob(f"{BALA}/duneos.yaml"))
    assert not re.search(r"bala_led_cli|bala_led_demo|leds demo|leds watch|run_leds", text)
    assert "bala_led_cli" not in "".join(_tracked(BALA))


OKLAB_CONSTANTS = ("0.4122214708", "0.5363325363", "0.2104542553", "0.7936177850", "4.0767416621",
                   "3.3077115913", "0.3963377774", "0.2158037573", "1.9779984951", "2.4285922050")


def test_no_oklab_code_is_linked_into_bala():
    own = {p: _strip(_blob(p)) for p in _tracked(BALA) if p.endswith((".c", ".h")) and "/build/" not in p}
    assert f"{BALA}/bala_led.c" in own
    for path, text in own.items():
        assert not re.search(r"oklab|oklch|\blch\b|led_gradient|led_palette16_from|led_blend", text, re.I), path
        assert not [c for c in OKLAB_CONSTANTS if c in text], path
        assert not re.search(r"\bcbrtf?\b|\bpowf?\s*\(|\bcbrt\w*\s*\(", text), path
    manifest = yaml.safe_load(_blob(f"{BALA}/duneos.yaml"))
    assert not [p for p in manifest["sources"] if re.search(r"oklab|oklch", p.lower())]


def test_the_new_snapshot_fields_are_written_only_inside_the_locked_fill():
    text = _strip(_blob(f"{BALA}/bala_run.c"))
    start = text.index("static void fill_snap")
    end = text.index("\n}\n", start)
    body = text[start:end]
    writes = [m.start() for m in re.finditer(r"->(ref_speed|ref_turn|arm_frac)\s*=", text)]
    assert writes and all(start <= w <= end for w in writes)
    assert len(re.findall(r"fill_snap\(", text)) == 2        # definition and one call
    call = text.index("fill_snap(sn")
    assert text.rfind("pthread_mutex_lock(&r->mu)", 0, call) > text.rfind("pthread_mutex_unlock(&r->mu)", 0, call)
    assert "pthread_mutex_unlock(&r->mu)" in text[call:call + 600]
    assert "ref_frac" in body


# --- AC6 ---------------------------------------------------------------------

def _checkout(tmp_path, prefixes):
    for prefix in prefixes:
        for p in _tracked(prefix):
            dest = tmp_path / p
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(_blob(p), encoding="utf-8")


def test_the_pure_unit_has_no_writable_static(tmp_path):
    gcc, nm = shutil.which("gcc"), shutil.which("nm")
    assert gcc and nm
    _checkout(tmp_path, [BALA, "sdk/led/include", "sdk/control/include", "lib/ledstrip/include",
                         "kernel/duneos_kernel/include/duneos/ledstrip.h"])
    obj = tmp_path / "bala_led.o"
    flags = ["-std=c17", "-O1", "-c", "-Wall", "-Wextra", "-Werror", "-fno-pie"]
    incs = [f"-I{tmp_path / BALA}", f"-I{tmp_path / 'sdk/control/include'}", f"-I{tmp_path / 'sdk/led/include'}",
            f"-I{tmp_path / 'lib/ledstrip/include'}", f"-I{tmp_path / 'kernel/duneos_kernel/include'}"]
    subprocess.run([gcc, *flags, *incs, str(tmp_path / BALA / "bala_led.c"), "-o", str(obj)], check=True)
    symbols = subprocess.run([nm, str(obj)], capture_output=True, check=True, text=True).stdout
    kinds = {line.split()[-2] for line in symbols.splitlines() if len(line.split()) >= 3}
    assert not kinds & set("BbDdCc"), symbols
    assert not subprocess.run([nm, "-u", str(obj)], capture_output=True, check=True, text=True).stdout.count("malloc")


def test_the_unit_has_no_io_and_no_way_to_change_the_motors():
    for name in ("bala_led.c", "bala_led.h"):
        text = _strip(_blob(f"{BALA}/{name}"))
        assert not re.search(r"enable|set_motors|bala_run_|\bopen\(|\bwrite\(|malloc|printf|usleep", text), name


# --- AC14 --------------------------------------------------------------------

def test_the_app_links_four_effects_not_the_whole_engine():
    manifest = yaml.safe_load(_blob(f"{BALA}/duneos.yaml"))
    assert "$ROOT/lib/ledfx/led_fx.c" not in manifest["sources"]
    text = _strip(_blob(f"{BALA}/bala_led_fx.c"))
    assert '#include "../../../lib/ledfx/led_fx.c"' in text
    assert set(re.findall(r"LED_FX_[A-Z_]+", text.split("#define LED_FX_SUBSET")[1].split("\n")[0])) == {
        "LED_FX_SOLID", "LED_FX_BREATHE", "LED_FX_LEVEL", "LED_FX_STATUS"}
    used = set(re.findall(r"LED_FX_[A-Z_]+", _strip(_blob(f"{BALA}/bala_led.c"))))
    assert used - {"LED_FX_SOLID", "LED_FX_BREATHE", "LED_FX_LEVEL", "LED_FX_STATUS"} == set()


# --- AC12 --------------------------------------------------------------------

def test_the_leds_bin_has_no_way_to_enable_the_motors():
    for path in LED_UNIT:
        text = _strip(_blob(path))
        for needle in ("bala_run_set_enabled", "motors_enabled = true", "wheel_test", "set_enabled", "bala_run_wheel"):
            assert needle not in text, f"{path}: {needle}"
    manifest = yaml.safe_load(_blob(f"{LEDS}/duneos.yaml"))
    assert manifest["name"] == "bala_leds"
    assert not [p for p in manifest["sources"] if p.endswith(("bala_ui.c", "bala_keys.c", "bala_cli.c"))]


def test_the_leds_bin_is_in_the_led_profile_only():
    led = expand_doc(yaml.safe_load(_blob("profiles/m5stack-core-led/profile.yaml")))
    default = expand_doc(yaml.safe_load(_blob("profiles/m5stack-core-default/profile.yaml")))
    assert "bala_leds" in led["apps_flash"]
    assert "bala_leds" not in default["apps_flash"]


# --- AC13 --------------------------------------------------------------------

def test_the_boot_blank_follows_the_base_and_holds_gpio_too():
    manifest = yaml.safe_load(_blob(f"{SAFE}/duneos.yaml"))
    assert manifest["permissions"] == 9                      # I2C (8) | GPIO (1)
    assert manifest["capabilities"] == ["ledstrip"]
    assert manifest["optional_capabilities"] == ["ledstrip"]
    assert manifest["requires"] == {"imu": True}
    core = _strip(_blob(f"{SAFE}/bala_safe_core.c"))
    assert core.index("bala_safe_run_fd(fd, log)") < core.index("blank()")
    main = _strip(_blob(f"{SAFE}/bala_safe.c"))
    assert "#ifdef DUNEOS_LEDSTRIP_DEV" in main and "bala_safe_run_blank" in main


def test_bala_declares_the_strip_as_optional():
    manifest = yaml.safe_load(_blob(f"{BALA}/duneos.yaml"))
    assert "ledstrip" in manifest["capabilities"]
    assert manifest["optional_capabilities"] == ["ledstrip"]
    assert manifest["requires"] == {"imu": True}
    assert manifest["heap_size"] == 32768
    assert manifest["permissions"] & 1                       # GPIO
    assert "$ROOT/lib/ledfx/led_fx.c" not in manifest["sources"]        # bala_led_fx.c builds it, four effects only
    assert "$SDK/led/led_strip.c" not in manifest["sources"]


# --- the profile and the board script ------------------------------------------

def test_the_led_profile_is_the_default_plus_the_three_tools():
    led = expand_doc(yaml.safe_load(_blob("profiles/m5stack-core-led/profile.yaml")))
    default = expand_doc(yaml.safe_load(_blob("profiles/m5stack-core-default/profile.yaml")))
    assert led["board"] == "m5stack-core" and led["ci_elect"] is False
    assert led["apps_flash"] == default["apps_flash"] + ["ledbench", "leds", "bala_leds"]
    assert led["init_flash"] == default["init_flash"]
    assert led["apps_sd"] == [] and led["init_sd"] == []


def _commands(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step["command"]
        elif step["kind"] == "repeat":
            yield from _commands(step["steps"])


def _parse(tmp_path):
    from dbt import shell

    copy = tmp_path / "led-m5.yaml"
    copy.write_text(_blob(SCRIPT), encoding="utf-8")
    return shell.parse_script(copy)


def test_the_board_script_parses_and_covers_the_run(tmp_path):
    steps = _parse(tmp_path)
    commands = list(_commands(steps))
    for needed in ("ls /dev", "cat /proc/meminfo", "stop launcher", "run ledbench frames 200", "run ledbench capped 120",
                   "run ledbench cap", "run ledbench busy", "run ledbench rmt", "run ledbench math",
                   "run bala_leds demo --hold 200", "run bala_leds watch 60 --off", "run bala_leds watch 60",
                   "run -b bala", "stop bala", "killall bala", "klog", "echo ready > /tmp/bala.txt"):
        assert needed in commands, needed
    assert commands.count("run ledbench busy") == 4
    assert [s["kind"] for s in steps].count("reboot") == 3
    assert len([s for s in steps if s["kind"] == "klog"]) == 4
    repeats = [s for s in steps if s["kind"] == "repeat"]
    assert len(repeats) == 1 and repeats[0]["count"] == 20
    demo = next(s for s in steps if s["kind"] == "run" and s["command"].startswith("run bala_leds demo"))
    assert len(demo["expect"]) == 12
    head = "\n".join(_blob(SCRIPT).splitlines()[:12])
    assert "RULE" in head and "motors" in head


def test_every_program_of_the_board_script_is_in_the_led_image(tmp_path):
    builtins = {"cd", "pwd", "echo", "run", "test", "set", "exit", "help", "true", "false"}
    image = set(expand_doc(yaml.safe_load(_blob("profiles/m5stack-core-led/profile.yaml")))["apps_flash"])
    for command in _commands(_parse(tmp_path)):
        for part in command.split("|"):
            words = shlex.split(part.split(">")[0])
            if not words:
                continue
            if words[0] == "run":
                rest = [w for w in words[1:] if not w.startswith("-")]
                program = rest[0] if rest else None
            else:
                program = words[0]
            if program and program not in builtins:
                assert program in image, f"{command!r}: {program!r} is not in m5stack-core-led"


def test_no_expect_of_the_board_script_matches_across_lines(tmp_path):
    for step in _parse(tmp_path):
        for rx in step.get("expect", []) + step.get("expect_not", []):
            assert not rx.flags & re.DOTALL, rx.pattern
            assert "(?s" not in rx.pattern and "\\n" not in rx.pattern, rx.pattern


def _judge(step, output):
    from dbt import shell

    return shell._Runner._judge(step, shell.RunResult(output, 0, "ok"))


def test_the_runner_accepts_a_good_demo_and_a_good_watch_and_refuses_a_missing_state(tmp_path):
    steps = _parse(tmp_path)
    demo = next(s for s in steps if s["kind"] == "run" and s["command"].startswith("run bala_leds demo"))
    lines = [
        "led state=fault fx=status marker=none frame=" + "ff0000" * 10,
        "led state=fallen fx=status marker=none frame=" + "ff6f00" * 10,
        "led state=wheel fx=status marker=none frame=" + "0" * 60,
        "led state=calib fx=breathe marker=none frame=" + "080f1a" * 10,
        "led state=arming fx=level marker=none frame=" + "254676" * 10,
        "led state=drive fx=level marker=none frame=" + "254676" * 10,
        "led state=balance fx=level marker=none frame=00ff008ab1008033000000000000000000000000008033008ab10000ff00",
        "led state=ready fx=breathe marker=none frame=" + "080f1a" * 10,
        "led state=off fx=solid marker=none frame=" + "04070c" * 10,
        "led state=balance fx=level marker=battery frame=000000000000000000000000ff6f00ff6f00000000000000000000000000",
        "led state=balance fx=level marker=lost frame=000000000000000000000000ff0000ff0000000000000000000000000000",
        "led state=balance fx=level marker=driver frame=" + "000000" * 4 + "254676" * 2 + "000000" * 4,
    ]
    assert _judge(demo, "\n".join(lines) + "\n") is None
    assert _judge(demo, "\n".join(lines[:5] + lines[6:]) + "\n") is not None

    watches = [s for s in steps if s["kind"] == "run" and s["command"].startswith("run bala_leds watch")]
    off, on = watches
    assert _judge(off, "leds watch frames=0 dt_max_us=10450 overruns=0 i2c_err=0\n") is None
    assert _judge(off, "leds watch frames=3 dt_max_us=10450 overruns=0 i2c_err=0\n") is not None
    assert _judge(on, "leds watch frames=1500 dt_max_us=11200 overruns=0 i2c_err=0\n") is None
    assert _judge(on, "leds watch frames=1500 dt_max_us=16000 overruns=0 i2c_err=0\n") is not None
    assert _judge(on, "leds watch frames=1500 dt_max_us=11200 overruns=1 i2c_err=0\n") is not None


# --- AC23 --------------------------------------------------------------------

def test_nothing_this_change_adds_names_the_speaker_or_a_credential():
    own = [p for prefix in (BALA, LEDS, SAFE) for p in _tracked(prefix) if p.endswith((".c", ".h", ".yaml", ".md"))]
    named = [SCRIPT, "profiles/m5stack-core-led/profile.yaml", "docs/user/bala.md", "docs/user/led-strip.md",
             "docs/dev/sdk/led.md", "tests/host/bala.mk", "tests/host/test_bala_led.c",
             "tests/host/test_bala_cli.c", "tests/host/test_bala_log.c", "tests/host/test_bala_conf.c",
             "tests/host/test_bala_safe.c", "tools/dbt/tests/test_bspgen_led_segments.py",
             "tools/dbt/tests/test_bala_board_scripts.py"]
    assert len(own) >= 30
    for p in own + named:
        text = _blob(p)
        assert not re.search(r"GPIO ?25|gpio_?25|/dev/dsp|\bdsp\b", text, re.I), p
    board = _blob("boards/m5stack-core/board.yaml")
    leds = board[board.index("  leds:"):board.index("  wifi: true")]
    assert not re.search(r"GPIO ?25|\b25\b|dsp", leds)
    script = _blob(SCRIPT)
    assert not re.search(r"/data/wifi|nvs|wifi\.|credential", script, re.I)
