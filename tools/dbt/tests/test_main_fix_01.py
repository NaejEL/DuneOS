"""MAIN-FIX-01 - `system flash` on a ROM download port, and the board scripts it touches.

Every repository input is read from the git index (LEG-38); the flash flow runs
through `dbt.cli.main()` with the port listing, the image build and esptool faked.
"""

import re
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_reset, cli, flashimg, serial_ports as SP, shell, system  # noqa: E402
from dbt.toolchain import esp_idf  # noqa: E402

ROM_FLAGS = ["--before", "no-reset", "--after", "watchdog-reset"]
_WORDS = ("write_flash", "read_flash", "chip_id")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _blob(path):
    return _git("show", f":{path}")


# --- D1: one esptool session on a ROM port ----------------------------------

class _Esptool:
    """A recording stand-in for subprocess.run; `script` maps a command word to an exit code."""

    def __init__(self):
        self.calls = []
        self.script = {}

    def run(self, cmd, *args, **kwargs):
        self.calls.append([str(c) for c in cmd])
        word = next((w for w in _WORDS if w in cmd), None)
        return subprocess.CompletedProcess(cmd, self.script.get(word, 0), "", "")

    def words(self):
        return [next(w for w in _WORDS if w in c) for c in self.calls]


def _record(pid, device):
    return SP.PortRecord(device=device, vid=SP.ESPRESSIF_VID, pid=pid, location="3-2:1.0")


@pytest.fixture
def flash_env(monkeypatch, tmp_path):
    esptool = _Esptool()
    monkeypatch.setattr(subprocess, "run", esptool.run)
    monkeypatch.setattr(esp_idf, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(cli, "DUNEOS_ROOT", tmp_path)
    (tmp_path / ".duneos_board").write_text("tb\n")
    (tmp_path / "build").mkdir()
    profile = {"name": "p", "board": "tb", "apps_flash": [], "init_flash": []}
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", profile))
    monkeypatch.setattr(cli, "_refuse_unrecoverable", lambda p: None)
    monkeypatch.setattr(flashimg, "get_board_plugin", lambda: (esp_idf, "xtensa", "esp32s3", {}))
    monkeypatch.setattr(flashimg, "_get_board_name", lambda: "tb")
    monkeypatch.setattr(flashimg, "_stage", lambda *a, **k: 0)
    monkeypatch.setattr(flashimg, "_get_sysbin_size", lambda b: 1 << 20)
    monkeypatch.setattr(flashimg, "_get_sysbin_offset", lambda b: 0x190000)
    monkeypatch.setattr(flashimg, "_app_offset", lambda b: 0x10000)
    monkeypatch.setattr(flashimg, "_local_kernel_version", lambda b: "built-1")
    monkeypatch.setattr(flashimg, "kernel_build_dir", lambda b: tmp_path / "build")
    monkeypatch.setattr(flashimg, "_create_image",
                        lambda staging, out, *a, **k: out.write_bytes(b"\0"))
    monkeypatch.setattr(SP, "_PORT_FILE", tmp_path / ".duneos_port")
    monkeypatch.delenv("DUNEOS_PORT", raising=False)

    def attach(*records):
        monkeypatch.setattr(SP, "list_records", lambda by_id=None: list(records))

    def flash(port):
        cli.main(["system", "flash", "--profile", "p", "--port", port, "--no-build"])

    return SimpleNamespace(esptool=esptool, attach=attach, flash=flash, mp=monkeypatch)


def test_a_rom_port_gets_one_esptool_session_the_write(flash_env, capsys):
    flash_env.attach(_record(0x0009, "/dev/ttyACM9"))
    flash_env.flash("/dev/ttyACM9")
    assert flash_env.esptool.words() == ["write_flash"]
    assert flash_env.esptool.calls[0][5:9] == ROM_FLAGS
    out = capsys.readouterr().out
    assert len(re.findall(r"staleness check skipped on a ROM download port", out)) == 1
    assert "Flash complete." in out


def test_a_cdc_board_taken_to_rom_gets_one_esptool_session_the_write(flash_env, capsys):
    rom = _record(0x0009, "/dev/ttyACM9")
    flash_env.attach(_record(0x4DAE, "/dev/ttyACM1"))
    flash_env.mp.setattr(board_reset, "ensure_flashable",
                         lambda res, seams=None: SP.resolve_port([rom], rom.device, None, None))
    flash_env.flash("/dev/ttyACM1")
    assert flash_env.esptool.words() == ["write_flash"]
    assert "/dev/ttyACM9" in flash_env.esptool.calls[0]
    assert flash_env.esptool.calls[0][5:9] == ROM_FLAGS
    assert "staleness check skipped on a ROM download port" in capsys.readouterr().out


def test_a_usb_serial_jtag_port_still_reads_the_kernel_before_the_write(flash_env):
    flash_env.attach(_record(0x1001, "/dev/ttyACM9"))
    flash_env.flash("/dev/ttyACM9")
    assert flash_env.esptool.words() == ["read_flash", "write_flash"]


def test_a_failed_rom_write_makes_one_read_only_recovery_attempt(flash_env, capsys):
    flash_env.esptool.script = {"write_flash": 2}
    flash_env.attach(_record(0x0009, "/dev/ttyACM9"))
    with pytest.raises(SystemExit) as exc:
        flash_env.flash("/dev/ttyACM9")
    assert flash_env.esptool.words() == ["write_flash", "chip_id"]
    assert flash_env.esptool.calls[1][5:9] == ROM_FLAGS
    assert "/dev/ttyACM9" in str(exc.value) and "ROM download mode" in str(exc.value)
    assert "Flash complete." not in capsys.readouterr().out


def test_a_failed_recovery_says_to_reset_by_hand_and_flash_again(flash_env):
    flash_env.esptool.script = {"write_flash": 2, "chip_id": 2}
    flash_env.attach(_record(0x0009, "/dev/ttyACM9"))
    with pytest.raises(SystemExit) as exc:
        flash_env.flash("/dev/ttyACM9")
    message = str(exc.value)
    assert "/dev/ttyACM9" in message and "ROM download mode" in message
    assert "by hand or power-cycle" in message
    assert "incomplete" in message and "flashed again" in message
    assert "DTR/RTS" in message and "Do not retry" in message
    assert flash_env.esptool.words().count("write_flash") == 1
    assert all("no-reset" in c for c in flash_env.esptool.calls)


def test_a_missing_esptool_at_recovery_is_not_reported_as_a_loader_that_did_not_answer(flash_env):
    flash_env.esptool.script = {"write_flash": 2}
    flash_env.attach(_record(0x0009, "/dev/ttyACM9"))
    flash_env.mp.setattr(esp_idf, "recover_rom_download", lambda *a: 127)
    with pytest.raises(SystemExit) as exc:
        flash_env.flash("/dev/ttyACM9")
    message = str(exc.value)
    assert "flasher was not found" in message and "did not answer" not in message
    assert "by hand or power-cycle" in message


def test_a_failed_recovery_shows_the_tail_of_esptools_output(monkeypatch, capsys):
    out = "\n".join(f"line {i}" for i in range(20))
    monkeypatch.setattr(esp_idf, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(subprocess, "run", lambda cmd, **kw: subprocess.CompletedProcess(
        cmd, 2, out, "A fatal error occurred: No serial data received."))
    assert esp_idf.recover_rom_download("/dev/ttyACM9", 460800, ROM_FLAGS) == 2
    shown = capsys.readouterr().out
    assert "exited 2" in shown and "No serial data received" in shown
    assert "line 19" in shown and "line 0" not in shown


def test_a_failed_write_off_a_rom_port_gets_no_recovery_attempt(flash_env):
    flash_env.esptool.script = {"write_flash": 2}
    flash_env.attach(_record(0x1001, "/dev/ttyACM9"))
    with pytest.raises(SystemExit):
        flash_env.flash("/dev/ttyACM9")
    assert "chip_id" not in flash_env.esptool.words()


def test_flash_kernel_on_a_rom_port_is_one_write_flash_session(monkeypatch, tmp_path):
    esptool = _Esptool()
    monkeypatch.setattr(subprocess, "run", esptool.run)
    monkeypatch.setattr(esp_idf, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(esp_idf, "_active_idf_target", lambda: "esp32s3")
    (tmp_path / "flash_args").write_text("0x0 a.bin\n")
    assert esp_idf.flash_kernel(tmp_path, "/dev/ttyACM9", 460800, ROM_FLAGS) == 0
    assert esptool.words() == ["write_flash"]
    call = esptool.calls[0]
    assert call[call.index("--before"):call.index("--before") + 4] == ROM_FLAGS


# --- D2 / AC10: the poll-stop board script -----------------------------------

def _script(tmp_path, path):
    out = tmp_path / Path(path).name
    out.write_text(_blob(path))
    return shell.parse_script(out), _blob(path)


def test_poll_stop_script_kills_inside_a_timed_window_then_the_untimed_wait(tmp_path):
    steps, text = _script(tmp_path, "tests/board/poll-stop.yaml")
    header = text.split("steps:")[0]
    assert "poll_smoke must be on the SD card first" in header
    shape = [(s["kind"], s.get("command") or s.get("seconds")) for s in steps]
    assert shape == [
        ("wait_prompt", None), ("run", "poll_smoke > /dev/null 2>&1 &"), ("sleep", 7),
        ("run", "service poll_smoke stop"), ("klog", None), ("reboot", None),
        ("run", "poll_smoke > /dev/null 2>&1 &"), ("sleep", 18), ("run", "service poll_smoke stop"),
        ("klog", None)]
    klogs = [s for s in steps if s["kind"] == "klog"]
    safe = "'poll_smoke' stopped at a safe point after ([0-9]|[1-9][0-9]|1[0-4][0-9]) ms"
    for k in klogs:
        assert k["this_boot"] is True and k["alerts"] == "none"
        assert k["pattern"].pattern == "forced after|leaked"
        assert k["pattern"].search("'poll_smoke' leaked 1 fd(s) - reclaimed")
        assert [rx.pattern for rx in k["expect"]] == [safe]
        rx = k["expect"][0]
        assert rx.search("'poll_smoke' stopped at a safe point after 103 ms")
        assert not rx.search("'poll_smoke' stopped at a safe point after 1003 ms")
        assert not rx.search("'poll_smoke' stopped at a safe point after 150 ms")


def test_posix_rerun_script_runs_each_keeper_twice_with_free_between(tmp_path):
    steps, text = _script(tmp_path, "tests/board/posix-rerun.yaml")
    apps = ["threads", "sync", "fdio", "signals", "timeconv", "spawn", "sockets"]
    runs = [s["command"] for s in steps if s["kind"] == "run" and s["command"].startswith("posixts_")]
    assert runs == [f"posixts_{a}" for a in apps for _ in range(4 if a == "spawn" else 2)]
    shape = [s["command"].replace("cat /proc/meminfo", "free") if s["kind"] == "run" else s["kind"] for s in steps]
    for i, cmd in enumerate(shape):
        if cmd.startswith("posixts_"):
            assert shape[i + 1] == "free"
    spawn = [i for i, c in enumerate(shape) if c == "posixts_spawn"]
    assert spawn[1] + 1 < spawn[2] and spawn[2] + 1 < spawn[3]
    assert steps[spawn[1] + 1]["command"] == "cat /proc/meminfo"
    cap = steps[spawn[1] + 1]["capture"]["spawn_2"]
    assert cap.search("MemFreeBytes:   102401 B").group(1) == "102401"
    losses = [(s["src"], s["dst"], s["limit"]) for s in steps if s["kind"] == "loss"]
    assert losses == [("spawn_2", "spawn_3", 63), ("spawn_3", "spawn_4", 63)]
    for name, at in (("spawn_3", spawn[2] + 1), ("spawn_4", spawn[3] + 1)):
        assert name in steps[at]["capture"]
    assert shape[spawn[2] + 2] == "loss" and shape[spawn[3] + 2] == "loss"
    klog = [s for s in steps if s["kind"] == "klog"][-1]
    assert klog["pattern"].search("'leakthread' exited with 3 thread(s) still running — stopped by force")
    assert shape[:3] == ["reboot", "sleep", "free"]
    sleep = [s for s in steps if s["kind"] == "sleep"]
    assert len(sleep) == 2 and sleep[0]["seconds"] >= 30 and sleep[1]["seconds"] > 120
    assert "wpa_supplicant" in text.split("steps:")[0]


def test_every_app_mutex_entry_point_records_what_it_makes():
    api = _blob("kernel/duneos_kernel/src/api.c")
    sym = _blob("kernel/duneos_kernel/src/symbols.c")
    for name in ("init", "destroy", "lock", "trylock"):
        assert f".pthread_mutex_{name}" in api
        assert f"= duneos_pthread_mutex_{name}," in api
        assert f"#define pthread_mutex_{name}" in sym
    for name in ("rdlock", "tryrdlock", "timedrdlock", "wrlock", "trywrlock", "timedwrlock", "unlock", "destroy"):
        assert f"#define pthread_rwlock_{name} " in sym
    assert "lazy_sync.c" in _blob("kernel/duneos_kernel/sources.cmake")
    sup = _blob("kernel/duneos_kernel/src/supervisor.c")
    assert sup.index("= threads_reap(slot, slot_gen, name);") < sup.index(
        "lazy_sync_reap(slot, slot_gen, name, threads_stopped +") < sup.index("s_loader_ops.unload(app);")
    assert "(msg.forced || crashed)" in sup


# --- D4: board-script patterns ----------------------------------------------

# `ledbench ring` as the T-Embed printed it on 2026-12-21 (SD card, ledbench from the branch).
LEDRING_1221 = """\
ledring geometry size=8 offset=0 dir=cw
ledring observers n=4 write=EBADF
ledring head=3 lit=4 expect=3 ok
ledring back head=0 expect=0 ok
ledring dark=1
ledring release held=1 ms=1619 max=1700 ok
ledring idle frames_delta=0
ledring rate frames=52
ledring preempt ok second=EBUSY
ledring cap est_ma=198 max_ma=200
ledring leak events=200 delta=0 ok
ledring mode=comet frames=5 render_us=132 sum=722744769 host=722744769 maxdiff=0 lit=8 ok
ledring mode=wheel frames=5 render_us=109 sum=842894196 host=842894196 maxdiff=0 lit=8 ok
ledring mode=gauge frames=4 render_us=117 sum=2484872743 host=2484872743 maxdiff=0 lit=6 ok
ledring mode=rainbow frames=4 render_us=97 sum=1858294665 host=1858294665 maxdiff=0 lit=8 ok
ledring mode=ambient frames=5 render_us=139 sum=1042301106 host=1042301106 maxdiff=0 lit=8 ok
ledring screenoff dark=1 dark_ms=2111 max=2320 frames_delta=0
ledring wake inject=0 lights_nothing=1
"""


def _judge(step, output):
    return shell._Runner._judge(step, SimpleNamespace(outcome="done", status=0, output=output))


def _ring_step(tmp_path, script="tests/board/ledring.yaml"):
    steps, _ = _script(tmp_path, script)
    return next(s for s in steps if s["kind"] == "run" and s["command"] == "ledbench ring")


def test_the_ledring_step_accepts_the_real_1221_output_with_every_expect(tmp_path):
    step = _ring_step(tmp_path)
    assert len(step["expect"]) == 18 and step["expect_not"]
    assert _judge(step, LEDRING_1221) is None


def test_the_ledring_step_fails_on_a_verdict_word_added_to_the_real_output(tmp_path):
    why = _judge(_ring_step(tmp_path), LEDRING_1221 + "ledring head=1 lit=1 expect=3 BAD\n")
    assert why is not None and "BAD" in why


def test_the_ledring_step_fails_when_a_real_line_is_missing(tmp_path):
    lines = [ln for ln in LEDRING_1221.splitlines() if "observers" not in ln]
    why = _judge(_ring_step(tmp_path), "\n".join(lines) + "\n")
    assert why is not None and "observers" in why


def test_the_absent_step_accepts_what_ledbench_prints_and_refuses_the_verdict_word(tmp_path):
    # No CardPuter transcript of this step exists; the line is the one ledbench.c prints.
    step = _ring_step(tmp_path, "tests/board/ledring-absent.yaml")
    assert _judge(step, "ledring absent\n") is None
    assert _judge(step, "ledring absent\nBAD\n") is not None
    assert _judge(step, LEDRING_1221) is not None


def _walk(steps):
    for step in steps:
        yield step
        yield from _walk(step.get("steps", []))


def test_no_board_script_forbids_what_it_expects(tmp_path):
    found = []
    for path in _git("ls-files", "tests/board").splitlines():
        if not path.endswith(".yaml"):
            continue
        steps, _ = _script(tmp_path, path)
        for step in _walk(steps):
            for forbidden in step.get("expect_not", []):
                for wanted in step.get("expect", []):
                    if forbidden.search(wanted.pattern):
                        found.append((path, step["where"], forbidden.pattern, wanted.pattern))
    assert not found, found


# --- D5: repository hygiene -------------------------------------------------

def test_no_tracked_file_is_one_the_repository_ignores():
    assert _git("ls-files", "-ci", "--exclude-standard").split() == []


def test_no_build_product_is_tracked_anywhere():
    tracked = _git("ls-files").splitlines()
    assert [p for p in tracked if p.endswith((".o", ".a", ".so", ".elf"))] == []


def test_no_run_log_is_tracked():
    tracked = _git("ls-files").splitlines()
    assert [p for p in tracked if re.search(r"(^|/)\.harness/runs/", p)] == []


def test_no_extensionless_file_is_tracked_under_tests_host():
    tracked = [p for p in _git("ls-files", "tests/host").splitlines()
               if "." not in Path(p).name and Path(p).name != "Makefile"]
    assert tracked == []


@pytest.mark.parametrize("path,ignored", [
    ("apps/x/.harness/runs/a.log", True),
    ("tests/host/test_es8311_seq", True),
    ("tests/host/test_newname", True),
    ("tests/host/test_newname.c", False),
    ("tests/host/test_newname.h", False),
    ("tests/host/lfs_core.o", True),
    ("tests/host/lfs_util.o", True),
    ("tests/host/Makefile", False),
])
def test_the_ignore_rules_cover_any_depth_and_new_test_binaries(path, ignored):
    r = subprocess.run(["git", "-C", str(REPO_ROOT), "check-ignore", "-q", "--no-index", path])
    assert (r.returncode == 0) is ignored


# --- G4 nit / G6 ------------------------------------------------------------

def test_a_stale_port_is_refused_before_any_app_is_built(flash_env):
    flash_env.attach(_record(0x4DAE, "/dev/ttyACM2"))
    built = []
    flash_env.mp.setattr(system, "build_profile", lambda *a, **k: built.append(a) or 0)
    flash_env.mp.setattr(cli, "get_board_plugin", lambda: (esp_idf, "xtensa", "esp32s3", {}))
    flash_env.mp.setattr(esp_idf, "find_compiler", lambda *a: "cc")
    with pytest.raises(SystemExit) as stop:
        cli.main(["system", "flash", "--profile", "p", "--port", "/dev/ttyACM1"])
    assert "/dev/ttyACM2" in str(stop.value)
    assert built == []
    assert flash_env.esptool.calls == []


class _FreeSession:
    def __init__(self, free):
        self.free = list(free)

    def run(self, cmd, timeout, interrupt_after):
        out = "INTERNAL  total 300000  used 100000  free %6d\r\n" % self.free.pop(0)
        return SimpleNamespace(outcome="done", status=0, output=out)


_LOSS_SCRIPT = """
steps:
  - kind: run
    command: free
    capture: {a: '^INTERNAL\\s+total\\s+\\d+\\s+used\\s+\\d+\\s+free\\s+(\\d+)'}
  - kind: run
    command: free
    capture: {b: '^INTERNAL\\s+total\\s+\\d+\\s+used\\s+\\d+\\s+free\\s+(\\d+)'}
  - kind: loss
    from: a
    to: b
    max: 1024
"""


def _loss_run(tmp_path, frees):
    path = tmp_path / "loss.yaml"
    path.write_text(_LOSS_SCRIPT)
    runner = shell._Runner(_FreeSession(frees), lambda *_: None, None, tmp_path, False)
    runner.execute(shell.parse_script(path))
    return runner


def test_a_loss_step_fails_past_its_bound_and_passes_within_it(tmp_path):
    ok = _loss_run(tmp_path, [200000, 199000])
    assert (ok.passed, ok.failed) == (3, 0)
    bad = _loss_run(tmp_path, [200000, 198900])
    assert (bad.passed, bad.failed) == (2, 1)
    gained = _loss_run(tmp_path, [200000, 201000])
    assert gained.failed == 0


def test_a_capture_needs_one_group_and_a_loss_names_captures(tmp_path):
    for text in ("steps:\n  - kind: run\n    command: free\n    capture: {a: 'free'}\n",
                 "steps:\n  - kind: loss\n    from: a\n    max: 1\n"):
        path = tmp_path / "bad.yaml"
        path.write_text(text)
        with pytest.raises(shell.ScriptError):
            shell.parse_script(path)


def test_posix_suite_bounds_the_loss_outside_the_network_and_settles_before_its_last_free(tmp_path):
    steps, text = _script(tmp_path, "tests/board/posix-suite.yaml")
    shape = [s.get("command", s["kind"]).replace("cat /proc/meminfo", "free") for s in steps]
    loss = shape.index("loss")
    assert steps[loss]["limit"] == 1024
    assert shape.index("posixts_ifaces") > loss
    last_free = len(shape) - 1 - shape[::-1].index("free")
    sleeps = [i for i, s in enumerate(steps) if s["kind"] == "sleep"]
    assert sleeps and sleeps[-1] < last_free
    assert steps[sleeps[-1]]["seconds"] > 2 * 60
    assert shape.index("posixts_sockets") < sleeps[-1]
    captured = [i for i, s in enumerate(steps) if s["kind"] == "run" and s.get("capture")]
    first_free = shape.index("free")
    pass_one = [c for c in shape[first_free + 1:captured[0]] if c.startswith("posixts_")]
    pass_two = [c for c in shape[captured[0] + 1:captured[1]] if c.startswith("posixts_")]
    assert pass_two and sorted(pass_one) == sorted(pass_two)


def test_a_loss_step_naming_a_capture_not_yet_declared_is_refused_at_parse_time(tmp_path):
    head = "steps:\n  - kind: run\n    command: free\n    capture: {a: 'free (\\d+)'}\n"
    for names in ("from: a\n    to: typo", "from: typo\n    to: a", "from: a\n    to: b"):
        path = tmp_path / "typo.yaml"
        path.write_text(head + f"  - kind: loss\n    {names}\n    max: 1\n")
        with pytest.raises(shell.ScriptError, match="not captured"):
            shell.parse_script(path)
    path.write_text("steps:\n  - kind: loss\n    from: a\n    to: a\n    max: 1\n" + head[7:])
    with pytest.raises(shell.ScriptError, match="not captured"):
        shell.parse_script(path)


def test_a_loss_on_a_stale_capture_fails(tmp_path):
    class Missing(_FreeSession):
        calls = 0

        def run(self, cmd, timeout, interrupt_after):
            self.calls += 1
            if self.calls == 4:
                return SimpleNamespace(outcome="done", status=0, output="no memory line\r\n")
            return super().run(cmd, timeout, interrupt_after)

    path = tmp_path / "stale.yaml"
    path.write_text("""
steps:
  - kind: repeat
    count: 2
    steps:
      - kind: run
        command: free
        capture: {a: '^INTERNAL\\s+total\\s+\\d+\\s+used\\s+\\d+\\s+free\\s+(\\d+)'}
      - kind: run
        command: free
        capture: {b: '^INTERNAL\\s+total\\s+\\d+\\s+used\\s+\\d+\\s+free\\s+(\\d+)'}
      - kind: loss
        from: a
        to: b
        max: 1024
""")
    runner = shell._Runner(Missing([200000, 199900, 200000]), lambda *_: None, None, tmp_path, False)
    runner.execute(shell.parse_script(path))
    assert runner.failed == 2
    assert "b" not in runner.captured
