"""POSIX-04 - the environment and signals: one channel per name, the layout
record, the refusal rule and the inventory.

Everything is read from the git index (LEG-38). The behaviour itself is the
host suites `test_posix_env`, `test_posix_envfn` and `test_posix_signal`, and
the board apps `test_posix_env` and `test_posix_signals`; this file holds the
repository-level gates.
"""

import copy
import json
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, libclayout, posix_inventory as P, purelibc, symcheck  # noqa: E402
from dbt.tests.test_symcheck import make_rel, STB_GLOBAL  # noqa: E402

SYMBOLS_C = symcheck.SYMBOLS_C
SUPERVISOR_C = "kernel/duneos_kernel/src/supervisor.c"
SYMBOLS_ROWS = "kernel/duneos_kernel/src/symbols.c"

# What libdune defines inside the app: nothing here is a kernel export.
APP_SIDE = ("getenv", "setenv", "unsetenv", "signal", "raise", "sigaction",
            "sigemptyset", "sigfillset", "sigaddset", "sigdelset", "sigismember",
            "abort", "sigprocmask", "sigpending", "sigsuspend", "sigwait",
            "sigqueue", "sigtimedwait", "sigwaitinfo")
PROVIDED = ("getenv", "setenv", "unsetenv", "raise", "signal", "sigemptyset",
            "sigfillset", "sigaddset", "sigdelset", "sigismember", "pause")
PARTIAL = {
    "abort": "ends the app with exit status 134 (128 + SIGABRT); a parent's waitpid "
             "reports it as an exit, not WIFSIGNALED",
    "sigaction": "handlers run only at safe points, on the app's own task; "
                 "sa_flags other than 0 and SA_RESETHAND are refused",
    "kill": "reaches the caller's children only; signals 0, SIGINT, SIGTERM, SIGKILL",
    "sigprocmask": "always fails with ENOSYS",
    "sigpending": "always fails with ENOSYS",
    "sigsuspend": "always fails with ENOSYS",
    "sigwait": "always fails with ENOSYS",
    "sigqueue": "always fails with ENOSYS",
    "sigtimedwait": "always fails with ENOSYS",
    "sigwaitinfo": "always fails with ENOSYS",
}
ABSENT = ("alarm", "pthread_kill", "pthread_sigmask", "sigsetjmp", "siglongjmp")
ENOSYS_NAMES = ("sigprocmask", "sigpending", "sigsuspend", "sigwait", "sigqueue",
                "sigtimedwait", "sigwaitinfo")


def blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def libdune_texts():
    names = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "libdune/src"],
                           capture_output=True, check=True, text=True).stdout.split()
    return {n: blob(n) for n in names if n.endswith(".c")}


def committed_rows():
    rows = {}
    for line in blob(P.PAGE).splitlines():
        if line.startswith("| `"):
            cells = [c.strip() for c in re.split(r"(?<!\\) \| ", line.strip("| "))]
            rows[cells[0].strip("`")] = cells
    return rows


def status(rows, name):
    return rows[name][4]


def function_body(text, name):
    m = re.search(r"^[\w \t\*]*\b%s\([^;{]*\)\s*\n\{\n(.*?)\n\}\n" % re.escape(name),
                  text, re.S | re.M)
    assert m, name
    return m.group(1)


# AC1 -------------------------------------------------------------------------

def test_the_inventory_rows():
    rows = committed_rows()
    for name in PROVIDED:
        assert status(rows, name) == "provided", name
    for name, note in PARTIAL.items():
        assert status(rows, name) == "partial", name
        assert rows[name][8] == note, name
    for name in ABSENT:
        assert status(rows, name) == "absent", name


def test_the_page_is_not_stale():
    try:
        cli.main(["posix", "--check"])
    except SystemExit as exc:
        assert exc.code in (None, 0)


# AC2 -------------------------------------------------------------------------

def test_the_app_side_names_are_not_kernel_exports_and_have_one_definition():
    exported = symcheck.exported_names(blob(SYMBOLS_C))
    texts = libdune_texts()
    for name in APP_SIDE:
        assert name not in exported, name
        files = [f for f, t in texts.items() if name in P.libdune_defs({f: t})]
        assert len(files) == 1, (name, files)
    assert "environ" not in exported
    assert "char **environ" in libdune_texts()["libdune/src/libdune_env.c"]


def test_kill_and_pause_are_kernel_exports_and_the_dispatch_is_registered():
    exported = symcheck.exported_names(blob(SYMBOLS_C))
    assert {"kill", "pause", "duneos_signal_register"} <= exported
    assert "alarm" not in exported
    for name in ("pthread_kill", "pthread_sigmask", "sigsetjmp", "siglongjmp"):
        assert name not in exported


def test_the_policy_header_no_longer_lists_the_environment_as_a_criterion():
    head = "\n".join(l for l in blob("tools/dbt/libc_pure.yaml").splitlines()
                     if l.startswith("#"))
    assert "no environment" not in head
    assert "environment is app state" in head


# AC6 (repository half) -------------------------------------------------------

def test_no_libc_member_is_selected_for_the_environment_names():
    policy = purelibc.load_policy(REPO_ROOT / "tools/dbt/libc_pure.yaml")["libc"]
    for name in ("getenv", "setenv", "unsetenv", "environ", "signal", "raise",
                 "sigaction", "abort", "_findenv"):
        assert name not in policy, name


def test_the_app_side_environment_frees_what_it_replaces():
    src = libdune_texts()["libdune/src/libdune_env.c"]
    assert "free(environ[i])" in src
    assert "unsetenv there never" in src


# AC4 -------------------------------------------------------------------------

def test_the_layout_record_holds_the_signal_values_and_types():
    rec = json.loads(blob(libclayout.RECORD))
    for side in ("app", "kernel"):
        values = rec[side]["values"]
        assert values["SIGINT"] == 2 and values["SIGTERM"] == 15
        assert values["SIGKILL"] == 9 and values["SIGABRT"] == 6
        assert values["SIG_DFL"] == 0 and values["SIG_IGN"] == 1
        assert values["SA_RESETHAND"] == 4 and values["E2BIG"] == 7
        for t in ("sigset_t", "sig_atomic_t", "pid_t", "struct_sigaction"):
            assert t in rec[side]["sizes"] and t in rec[side]["aligns"], t


def test_a_perturbed_signal_fact_is_reported():
    rec = json.loads(blob(libclayout.RECORD))
    bent = copy.deepcopy(rec)
    bent["kernel"]["values"]["SIGKILL"] += 1
    bent["app"]["sizes"]["pid_t"] += 4
    found = libclayout.differences(bent["app"], bent["kernel"])
    assert any(f.startswith("values.SIGKILL") for f in found)
    assert any(f.startswith("sizes.pid_t") for f in found)


def test_the_exit_codes_are_128_plus_the_recorded_signal_numbers():
    rec = json.loads(blob(libclayout.RECORD))["app"]["values"]
    child = blob("kernel/duneos_kernel/include/duneos/child_table.h")
    for name, sig in (("INTR", "SIGINT"), ("TERM", "SIGTERM"), ("KILL", "SIGKILL")):
        want = int(re.search(r"DUNEOS_CHILD_EXIT_%s\s+(\d+)" % name, child).group(1))
        assert want == 128 + rec[sig], name


# AC3 -------------------------------------------------------------------------

def test_the_abi_history_lists_the_environment_and_signal_exports():
    abi = blob("kernel/duneos_kernel/include/duneos/abi.h")
    paragraph = abi[abi.index("v10: POSIX-03..06"):abi.index("DUNEOS_VERSION_STRING is")]
    for name in ("kill", "pause", "duneos_signal_register", "POSIX-04"):
        assert name in paragraph, name
    assert len(re.findall(r"#define DUNEOS_ABI_VERSION\s+[12][0-9]\b", abi)) == 1


def test_the_api_table_is_untouched_by_the_signal_work():
    api = blob("kernel/duneos_kernel/include/duneos/api.h")
    assert "signal" not in api and "kill" not in api


# The refusal rule ------------------------------------------------------------

@pytest.mark.parametrize("name", ENOSYS_NAMES)
def test_an_enosys_call_fails_with_enosys(name):
    body = function_body(libdune_texts()["libdune/src/libdune_sigset.c"], name)
    assert "ENOSYS" in body


def test_an_app_calling_alarm_is_refused_by_the_import_check():
    elf = make_rel([("app_main", STB_GLOBAL, True), ("alarm", STB_GLOBAL, False)])
    exported = symcheck.exported_names(blob(SYMBOLS_C))
    assert symcheck.missing_exports(elf, exported) == ["alarm"]


def test_an_app_calling_kill_or_the_sets_links():
    elf = make_rel([("app_main", STB_GLOBAL, True), ("kill", STB_GLOBAL, False),
                    ("pause", STB_GLOBAL, False)])
    exported = symcheck.exported_names(blob(SYMBOLS_C))
    assert symcheck.missing_exports(elf, exported) == []


# Safe points and the stop path -----------------------------------------------

def test_a_stop_still_has_a_deadline_whatever_a_handler_does():
    text = blob(SUPERVISOR_C)
    body = function_body(text, "duneos_supervisor_signal_point")
    assert "stop_delivered = true" in body
    # The delivered flag changes what the safe point does, never stop_pending,
    # the field the WDT timer measures the grace period on.
    assert "stop_pending = false" not in body
    timer = function_body(text, "wdt_timer_cb")
    assert "s->stop_pending" in timer and "stop_delivered" not in timer


def test_a_request_names_its_signal():
    text = blob(SUPERVISOR_C)
    assert "slot_request_stop(cs, SIGTERM)" in text
    assert "slot_request_stop(s, SIGINT)" in text
    assert text.count("slot_request_stop(slot, SIGTERM)") == 2
    assert "slot_request_stop(s, sig)" in text


@pytest.mark.parametrize("fn", ("duneos_select", "duneos_usleep", "duneos_sleep",
                                "duneos_nanosleep", "duneos_sem_wait",
                                "duneos_sem_timedwait"))
def test_a_blocking_call_reports_a_delivered_signal(fn):
    text = blob(SYMBOLS_ROWS)
    seen = set()

    def reaches(name):
        if name in seen:
            return False
        seen.add(name)
        try:
            body = function_body(text, name)
        except AssertionError:
            return False
        return ("EINTR" in body or "eintr_point()" in body
                or any(reaches(c) for c in re.findall(r"\b(\w+)\(", body)))

    assert reaches(fn), fn


def test_pause_is_a_safe_point():
    body = function_body(blob(SUPERVISOR_C), "duneos_pause")
    assert "duneos_supervisor_signal_point()" in body and "EINTR" in body


def test_the_spawn_hands_the_environment_over_before_it_launches():
    sup = blob(SUPERVISOR_C)
    assert "child_spawn_common(path, pid, upstream, pipe_out, NULL)" in function_body(
        sup, "duneos_child_spawn_piped")
    body = function_body(sup, "child_spawn_common")
    assert body.index("env_snapshot(") < body.index("duneos_child_reserve")
    assert body.index("env_snapshot(") < body.index("launch_policy_keeping")


def test_the_loader_reports_the_apps_environ_variable():
    loader = blob("kernel/duneos_loader/src/loader.c")
    assert 'strcmp(sym_name, "environ")' in loader
    assert ".get_environ      = duneos_loader_get_environ" in loader
