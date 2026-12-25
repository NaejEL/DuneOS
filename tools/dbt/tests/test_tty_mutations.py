"""The terminal's host tests must catch a broken n_tty.c or tty_session.c (ADR 087).

Each mutation breaks one guard the way in over the serial line depends on: Ctrl-C stops the
foreground whoever reads, the owner's prompt reads it as data, a shell without a claim or with
ISIG off sees every byte unchanged, taking and examining a byte is one step, nothing allocates,
a job never reads the line. The mutated copy of the shipped file is built into the same host
test and the test must fail: a mutation that passes means the test is blind there.
"""
import concurrent.futures
import pathlib
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / "tests" / "host"
KSRC = ROOT / "kernel" / "duneos_kernel" / "src"
KINC = ROOT / "kernel" / "duneos_kernel" / "include"

N_TTY = KSRC / "tty" / "n_tty.c"
SESSION = KSRC / "tty" / "tty_session.c"

# name: (text in the shipped file, replacement)
N_TTY_MUTATIONS = {
    "intr_not_seen": ("flags |= N_TTY_INTR;", "(void)flags;"),
    "intr_kept_in_the_data": ("            continue;\n        }\n        if (q->len >= N_TTY_QSIZE)", "        }\n        if (q->len >= N_TTY_QSIZE)"),
    "intr_never_flushes": ("if (!(t->c_lflag & NOFLSH)) n_tty_flush(q);", "(void)0;"),
    "noflsh_ignored": ("if (!(t->c_lflag & NOFLSH)) n_tty_flush(q);", "n_tty_flush(q);"),
    "isig_ignored": ("(t->c_lflag & ISIG) && t->c_cc[VINTR] != 0", "t->c_cc[VINTR] != 0"),
    "signals_ignored": ("const bool   isig = signals && (t->c_lflag", "const bool   isig = (signals || 1) && (t->c_lflag"),
    "disabled_vintr_matches": ("&& t->c_cc[VINTR] != 0;", ";"),
    "icrnl_ignored": ("if ((t->c_iflag & ICRNL) && c == '\\r') c = '\\n';", "(void)0;"),
    "icrnl_always": ("if ((t->c_iflag & ICRNL) && c == '\\r')", "if (c == '\\r')"),
    "full_queue_overruns": ("if (q->len >= N_TTY_QSIZE) {", "if (q->len > N_TTY_QSIZE) {"),
    "full_queue_hides_intr": ("            if (isig) continue;\n            break;", "            break;"),
    "full_queue_drops_data": ("            if (isig) continue;\n            break;", "            if (1) continue;\n            break;"),
    "used_not_reported": ("    *used = i;", "    *used = 0;"),
    "room_wrong": ("return N_TTY_QSIZE - q->len;", "return N_TTY_QSIZE - q->len - 1;"),
    "read_loses_order": ("out[i] = q->q[(q->head + i) % N_TTY_QSIZE];", "out[i] = q->q[(q->head + k - 1 - i) % N_TTY_QSIZE];"),
    "read_keeps_the_bytes": ("    q->len  = (uint16_t)(q->len - k);", "    (void)k;"),
}

SESSION_MUTATIONS = {
    "owner_sees_ctrl_c_as_a_signal": ("const bool sigs = role != DUNEOS_CHILD_ROLE_OWNER;", "const bool sigs = true;"),
    "foreground_reader_cannot_stop": ("const bool sigs = role != DUNEOS_CHILD_ROLE_OWNER;", "const bool sigs = false;"),
    "job_may_read_the_line": ("    if (role == DUNEOS_CHILD_ROLE_JOB) return -EIO;\n    const bool sigs", "    const bool sigs"),
    "job_may_read_stdin": ("    if (t->host->role(owner) == DUNEOS_CHILD_ROLE_JOB) return -EIO;\n    if (n == 0) return 0;", "    if (n == 0) return 0;"),
    "job_waits_on_stdin": ("    if (t->host->role(owner) == DUNEOS_CHILD_ROLE_JOB) return -EIO;\n\n    uint32_t left", "\n    uint32_t left"),
    "interrupt_never_delivered": ("if (flags & N_TTY_INTR) (void)t->host->interrupt(owner);", "(void)t; (void)flags; (void)owner;"),
    "latch_never_set": ("    if (flags & N_TTY_INTR) t->intr = true;\n", ""),
    "latch_never_cleared": ("    bool was = t->intr;\n    t->intr = false;", "    bool was = t->intr;"),
    "owner_wait_blind": ("    if (sigs_active(t)) after_pump(t, pump(t, true), owner);\n", ""),
    "owner_wait_for_anyone": ("if (!owner || owner != t->host->self()) return 0;", "if (!owner) return 0;"),
    "owner_wait_without_isig": ("    if (sigs_active(t)) after_pump", "    after_pump"),
    "owner_read_clears_the_latch_not": ("    if (!sigs) (void)take_latch(t);\n", ""),
    "pump_outside_the_lock": ("    osal_critical_enter(&t->lock);\n    sigs = sigs", "    sigs = sigs"),
    "pump_loses_bytes_when_isig_is_off": ("    sigs = sigs && sigs_active(t);\n", ""),
    "pump_unlocks_not": ("    if (flags & N_TTY_INTR) t->intr = true;\n    osal_critical_exit(&t->lock);\n    return flags;", "    if (flags & N_TTY_INTR) t->intr = true;\n    return flags;"),
    "queue_read_unlocked": ("    osal_critical_enter(&t->lock);\n    size_t got", "    size_t got"),
    "pump_ignores_room": ("            if (!room) break;\n            if (want > room) want = room;", "            (void)room;"),
    "pump_stops_at_a_full_queue_with_signals": ("    sigs = sigs && sigs_active(t);\n", "    sigs = false;\n"),
    "pump_unbounded": ("#define PUMP_STEPS 8", "#define PUMP_STEPS 100000"),
    "claim_by_anyone": ("if (t->owner && (t->owner != self || t->drv != drv)) {", "if (0) {"),
    "claim_by_the_same_task_on_another_port": ("(t->owner != self || t->drv != drv)", "(t->owner != self)"),
    "claim_replaces_the_owner": ("    } else if (!t->owner) {", "    } else {"),
    "release_by_anyone": ("if (t->owner && t->owner == task) {", "(void)task;\n    if (t->owner) {"),
    "dev_active_always": ("return n_tty_len(&t->line) > 0 || sigs_active(t) || (t->tio->c_iflag & ICRNL);", "return true;"),
    "owned_ignores_the_device": ("return t->owner && t->drv == drv;", "(void)drv;\n    return t->owner != NULL;"),
    "dev_active_never": ("return n_tty_len(&t->line) > 0 || sigs_active(t) || (t->tio->c_iflag & ICRNL);", "return false;"),
    "flush_keeps_the_queue": ("    n_tty_flush(&t->line);\n    osal_critical_exit(&t->lock);\n}", "    osal_critical_exit(&t->lock);\n}"),
    "dev_read_waits_twice": ("        if (pass || port_wait(t, DUNEOS_TTY_SLICE_MS) <= 0) return 0;", "        (void)pass;\n        if (port_wait(t, DUNEOS_TTY_SLICE_MS) <= 0) return 0;"),
    "dev_read_never_waits": ("        if (pass || port_wait(t, DUNEOS_TTY_SLICE_MS) <= 0) return 0;", "        (void)pass;\n        return 0;"),
    "stdin_read_ignores_a_stop": ("        if (t->host->stop_pending()) return -EINTR;\n        size_t got", "        size_t got"),
    "stdin_read_gives_queued_data_past_a_stop": (
        "        if (t->host->stop_pending()) return -EINTR;\n        size_t got = queue_read(t, buf, n);\n        if (got) return (int)got;\n",
        "        size_t got = queue_read(t, buf, n);\n        if (got) return (int)got;\n        if (t->host->stop_pending()) return -EINTR;\n"),
    "stdin_read_blocks_nonblocking": ("        if (nonblock) return -EAGAIN;", "        (void)nonblock;"),
    "stdin_wait_ignores_a_stop": ("        if (t->host->stop_pending()) return -EINTR;\n        if (n_tty_len", "        if (n_tty_len"),
    "foreign_reads_the_line": ("    case DUNEOS_CHILD_ROLE_FOREIGN: return DUNEOS_TTY_STDIN_EOF;\n", ""),
    "foreground_not_routed": ("    case DUNEOS_CHILD_ROLE_FG:\n    case DUNEOS_CHILD_ROLE_JOB:     return DUNEOS_TTY_STDIN_TERM;", "    case DUNEOS_CHILD_ROLE_JOB:     return DUNEOS_TTY_STDIN_TERM;"),
    "no_owner_is_routed": ("    if (!owner) return DUNEOS_TTY_STDIN_PLAIN;\n    switch", "    switch"),
}

CHILD_TABLE = KSRC / "child_table.c"
TTY_STDIN = KSRC / "tty" / "tty_stdin.c"
TTY_JTAG = KSRC / "tty" / "tty_jtag.c"

CHILD_TABLE_MUTATIONS = {
    "background_grandchild_is_foreground": ("        if (rec->background) job = true;", "        job = rec->background;"),
    "orphan_counts_as_the_new_shells": ("        if (rec->orphan) break;\n        if (rec->parent == owner)", "        if (rec->parent == owner)"),
}

TTY_STDIN_MUTATIONS = {
    "foreign_select_never_ready": ("route == DUNEOS_TTY_STDIN_EOF ? 1 :", "route == DUNEOS_TTY_STDIN_EOF ? 0 :"),
    "no_timeout_spins": ("if (!tv) return UINT32_MAX;", "if (!tv) return 0;"),
    "seconds_ignored": ("(int64_t)tv->tv_sec * 1000 + ", ""),
}

TTY_JTAG_MUTATIONS = {
    "held_byte_overwritten": ("    if (s_held < 0) {\n        uint8_t c;", "    {\n        uint8_t c;"),
    "held_byte_after_the_new_ones": (
        "    if (s_held >= 0 && n) {\n        out[k++] = (uint8_t)s_held;\n        s_held = -1;\n    }\n    if (k < n) k += (size_t)duneos_platform_jtag_take(out + k, n - k);",
        "    k += (size_t)duneos_platform_jtag_take(out, n);\n    if (s_held >= 0 && k < n) {\n        out[k++] = (uint8_t)s_held;\n        s_held = -1;\n    }"),
    "flush_keeps_the_terminal_queue": ("    duneos_tty_flush(duneos_console_tty());\n    return 0;", "    return 0;"),
    "wait_ignores_queued_bytes": ("    if (duneos_tty_dev_active(t, &s_id) && n_tty_len(&t->line) > 0) return 1;\n", ""),
    "wait_sleeps_in_the_lock": (
        "        osal_delay_ms(ms - spent < JTAG_POLL_MS ? ms - spent : JTAG_POLL_MS);",
        "        osal_critical_enter(&s_held_lock);\n        osal_delay_ms(ms - spent < JTAG_POLL_MS ? ms - spent : JTAG_POLL_MS);\n        osal_critical_exit(&s_held_lock);"),
}

# the test to build, the shipped file to mutate, the files it is built with
TARGETS = {
    "child_table": dict(
        test="test_tty_session.c", shipped=CHILD_TABLE, mutations=CHILD_TABLE_MUTATIONS,
        flags=["-D_GNU_SOURCE"],
        others=[KSRC / "tty" / "n_tty.c", KSRC / "tty" / "tty_session.c", TTY_STDIN, KSRC / "osal_pthread.c"],
        link=["-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc"]),
    "tty_stdin": dict(
        test="test_tty_session.c", shipped=TTY_STDIN, mutations=TTY_STDIN_MUTATIONS,
        flags=["-D_GNU_SOURCE"],
        others=[KSRC / "tty" / "n_tty.c", KSRC / "tty" / "tty_session.c", CHILD_TABLE, KSRC / "osal_pthread.c"],
        link=["-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc"]),
    "tty_jtag": dict(
        test="test_tty_jtag.c", shipped=TTY_JTAG, mutations=TTY_JTAG_MUTATIONS,
        flags=["-D_GNU_SOURCE", f"-I{HOST / 'stubs_jtag'}", f"-I{KSRC / 'tty'}"],
        others=[KSRC / "tty" / "n_tty.c", KSRC / "tty" / "tty_session.c",
                ROOT / "platform" / "esp_idf" / "duneos_entry" / "jtag_port.c", CHILD_TABLE,
                KSRC / "drivers" / "termios_dev.c", KSRC / "osal_pthread.c"],
        link=[]),
    "n_tty": dict(
        test="test_n_tty.c", shipped=N_TTY, mutations=N_TTY_MUTATIONS,
        flags=[f'-DN_TTY_SRC="{N_TTY}"', f'-DN_TTY_HDR="{KINC / "duneos" / "n_tty.h"}"'],
        others=[], link=[]),
    "tty_session": dict(
        test="test_tty_session.c", shipped=SESSION, mutations=SESSION_MUTATIONS,
        flags=["-D_GNU_SOURCE"],
        others=[KSRC / "tty" / "n_tty.c", KSRC / "tty" / "tty_stdin.c", KSRC / "child_table.c",
                KSRC / "osal_pthread.c"],
        link=["-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc"]),
}


def _build_and_run(workdir, target, source, timeout=60):
    workdir.mkdir(parents=True, exist_ok=True)
    mutated = workdir / "under_test.c"
    mutated.write_text(source)
    exe = workdir / "t"
    cc = subprocess.run(
        ["gcc", "-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
         "-D_POSIX_C_SOURCE=200809L", "-pthread", *target["flags"], f"-I{KINC}", f"-I{HOST}",
         *target["link"], str(HOST / target["test"]), str(mutated),
         *map(str, target["others"]), "-o", str(exe)],
        capture_output=True, text=True)
    if cc.returncode != 0:
        return "build", cc.stderr[-600:]
    try:
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return "hang", ""
    return ("pass" if run.returncode == 0 else "fail"), run.stderr[-300:]


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    base = tmp_path_factory.mktemp("tty_mut")
    jobs = {}
    for tname, target in TARGETS.items():
        text = target["shipped"].read_text()
        jobs[f"{tname}/baseline"] = (target, text)
        for name, (old, new) in target["mutations"].items():
            assert text.count(old) == 1, f"{name}: the mutated text is not in {target['shipped'].name} exactly once"
            jobs[f"{tname}/{name}"] = (target, text.replace(old, new))
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        futures = {n: pool.submit(_build_and_run, base / n.replace("/", "_"), t, s) for n, (t, s) in jobs.items()}
        return {n: f.result() for n, f in futures.items()}


@pytest.mark.parametrize("tname", sorted(TARGETS))
def test_the_shipped_file_passes_its_host_test(results, tname):
    assert results[f"{tname}/baseline"][0] == "pass", results[f"{tname}/baseline"][1]


@pytest.mark.parametrize("key", [f"{t}/{m}" for t, v in TARGETS.items() for m in sorted(v["mutations"])])
def test_a_broken_terminal_is_caught(results, key):
    verdict, detail = results[key]
    assert verdict in ("fail", "hang"), f"{key} was not caught ({verdict}): {detail}"
