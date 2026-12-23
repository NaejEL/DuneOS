"""MAIN-FIX-02: the text and tooling checks of the defects the 2026-12-22 board runs found.

The behaviour of `free`, the CDC transmit policy and the shell's line writer is judged by the
host C suites (tests/host); what is checked here is what a C test cannot see: the shape of the
CDC driver, the cond wrappers' path to the safe point, and the board scripts.
"""

import re
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import shell  # noqa: E402

USB = REPO_ROOT / "kernel" / "duneos_kernel" / "src" / "drivers" / "usb"
KSRC = REPO_ROOT / "kernel" / "duneos_kernel" / "src"


def _text(path: Path) -> str:
    return path.read_text(encoding="utf-8")


# --- E4: AC9 ---------------------------------------------------------------------------

class _Session:
    def run(self, cmd, timeout, interrupt_after):
        return SimpleNamespace(outcome="done", status=0, output="free \r\n")


def test_a_capture_group_that_did_not_match_fails_the_step_instead_of_raising(tmp_path):
    path = tmp_path / "optional.yaml"
    path.write_text("steps:\n  - kind: run\n    command: free\n"
                    "    capture: {a: 'free (\\d+)?'}\n")
    messages = []
    runner = shell._Runner(_Session(), messages.append, None, tmp_path, False)
    runner.execute(shell.parse_script(path))
    assert (runner.passed, runner.failed) == (0, 1)
    assert "a" not in runner.captured
    assert any("no number for capture" in line for line in messages)


# --- E2: AC4 ---------------------------------------------------------------------------

def test_every_wait_for_cdc_fifo_space_sits_in_a_liveness_section_with_progress():
    driver = _text(USB / "drv_usb_cdc.c")
    policy = _text(USB / "cdc_tx.c")
    assert re.search(r'duneos_liveness_guard_enter\("cdc/tx", DUNEOS_LIVENESS_CDC_FLUSH_MS\)', driver)
    assert "duneos_liveness_guard_progress(" in driver
    assert "duneos_liveness_guard_leave(" in driver
    assert policy.count("ops->section_enter(") == 1 and policy.count("ops->section_leave(") == 1
    # the wait loop reports progress after each successful queue and yields otherwise
    loop = policy[policy.index("while (n > 0)"):]
    assert loop.index("section_progress") < loop.index("ops->yield(")
    assert "ops->queue(ctx, p, n)" in policy


def test_all_cdc_tx_goes_through_the_one_mutex_and_every_flush_has_timeout_zero():
    driver = _text(USB / "drv_usb_cdc.c")
    flushes = re.findall(r"tinyusb_cdcacm_write_flush\(([^;]*)\);", driver)
    assert flushes and all(args.strip().endswith(", 0") for args in flushes)
    assert driver.count("tinyusb_cdcacm_write_queue(") == 1
    assert driver.count("xSemaphoreTake(s_write_mutex") == 1
    assert driver.count("xSemaphoreGive(s_write_mutex)") == 1
    assert "duneos_cdc_tx_write(" in driver and "duneos_cdc_tx_log(" in driver
    assert not re.search(r"^#\s*include\s+[<\"](freertos|esp_|tinyusb)", _text(USB / "cdc_tx.c"), re.M)
    assert not re.search(r"^#\s*include\s+[<\"](freertos|esp_|tinyusb)", _text(USB / "cdc_tx.h"), re.M)


def test_the_no_progress_bounds_are_named_and_below_the_liveness_budget():
    header = _text(USB / "cdc_tx.h")
    guard = _text(REPO_ROOT / "kernel" / "duneos_kernel" / "include" / "duneos" / "liveness_guard.h")
    stall = int(re.search(r"#define CDC_SEND_STALL_MS\s+(\d+)u", header).group(1))
    log_stall = int(re.search(r"#define CDC_SEND_LOG_STALL_MS\s+(\d+)u", header).group(1))
    budget = int(re.search(r"#define DUNEOS_LIVENESS_CDC_FLUSH_MS\s+(\d+)u", guard).group(1))
    assert stall < 1000 and log_stall < stall and stall < budget


# --- E5: AC10 --------------------------------------------------------------------------

def test_the_cond_wrappers_reach_the_safe_point_through_the_mutex_releasing_path():
    symbols = _text(KSRC / "symbols.c")
    cond = symbols[symbols.index("static int cond_wait_until("):symbols.index("POSIX-03: semaphores")]
    assert cond.count("duneos_supervisor_signal_point_cond(mutex)") == 3
    assert "duneos_supervisor_signal_point()" not in cond

    supervisor = _text(KSRC / "supervisor.c")
    body = supervisor[supervisor.index("static bool signal_point("):
                      supervisor.index("bool duneos_supervisor_signal_point(void)")]
    unlock = "if (release) (void)pthread_mutex_unlock(release);"
    exit_branch = body[body.index("act == DUNEOS_SIGACT_EXIT"):body.index("if (act == DUNEOS_SIGACT_HANDLE)")]
    assert unlock in exit_branch and exit_branch.index(unlock) < exit_branch.index("duneos_exit(0)")
    assert "release" not in body[body.index("if (act == DUNEOS_SIGACT_HANDLE)"):]
    assert "thread_exit_point(release)" in body
    thread = supervisor[supervisor.index("static void thread_exit_point(pthread_mutex_t *release)\n{"):]
    thread = thread[:thread.index("\n}\n")]
    assert thread.index("exit_req") < thread.index(unlock) < thread.index("pthread_exit(NULL)")
    assert thread.index(unlock) < thread.index("pthread_detach")


# --- E7: AC16 --------------------------------------------------------------------------

def test_the_sdmmc_slot_release_hides_only_the_sd_host_tag_and_still_reports_a_failure():
    vfs = _text(KSRC / "vfs.c")
    start = vfs.index('esp_log_level_t host_level = esp_log_level_get("SD_HOST")')
    block = vfs[start:vfs.index("sd_sdmmc_host_ensure()", start)]
    quiet = block.index('esp_log_level_set("SD_HOST", ESP_LOG_NONE)')
    call = block.index("sdmmc_host_deinit_slot(")
    restore = block.index('esp_log_level_set("SD_HOST", host_level)')
    assert quiet < call < restore
    assert call < block.index('klog_w(TAG, "SDMMC slot release failed') < restore
    assert block.count("ESP_LOG_NONE") == 1


# --- E1: the board scripts -------------------------------------------------------------

def test_the_free_scripts_parse_and_forbid_a_nul_and_a_replacement_character():
    whole = ["services      200004  (apps + WiFi)",
             "arena     free 150002  largest 150003  (size 700001)"]
    cut = ["services      200004  (ap\x00arena     free 150002"]
    garbled = ["services      200004  (ap��arena"]

    def matches(patterns, lines):
        return [rx.pattern for rx in patterns if any(rx.search(ln) for ln in lines)]

    for name in ("free-output.yaml", "free-output-arena.yaml"):
        steps = shell.parse_script(REPO_ROOT / "tests" / "board" / name)
        run = next(s for s in steps if s["kind"] == "run")
        assert matches(run["expect_not"], whole) == []
        assert matches(run["expect_not"], cut) == ["\\x00"]
        assert matches(run["expect_not"], garbled) == ["�"]
    arena = shell.parse_script(REPO_ROOT / "tests" / "board" / "free-output-arena.yaml")
    wanted = next(s for s in arena if s["kind"] == "run")["expect"]
    assert matches(wanted, whole) == [rx.pattern for rx in wanted]


def test_the_cdc_burst_script_parses_and_its_command_fits_one_shell_line(tmp_path):
    text = subprocess.run(["git", "-C", str(REPO_ROOT), "show", ":tests/board/cdc-burst.yaml"],
                          capture_output=True, text=True, check=True).stdout
    script = tmp_path / "cdc-burst.yaml"
    script.write_text(text)
    steps = shell.parse_script(script)
    assign = next(s for s in steps if s["kind"] == "run" and s["command"].startswith("P="))
    body = assign["command"][2:]
    assert len(body) == 80
    repeat = next(s for s in steps if s["kind"] == "repeat")
    command = repeat["steps"][0]["command"]
    assert shell.check_command(command) is None
    assert repeat["count"] >= 10
    words = [w for loop in re.findall(r"for n in ([0-9 ]+); do", command) for w in loop.split()]
    assert 'echo "L$n $P"' in command
    assert len(words) * (len("L01 ") + len(body) + len("\r\n")) >= 2048
