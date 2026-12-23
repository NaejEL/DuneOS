"""POSIX-03 - threads, clocks and safe points: one channel per name.

Everything is read from the git index (LEG-38). The behaviour itself is the
host suites `test_posix_time`, `test_posix_keys` and `test_api_layout`, and the
board app `test_posix_threads`; this file holds the repository-level gates.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import posix_inventory as P, purelibc, symcheck  # noqa: E402

SYMBOLS_C = symcheck.SYMBOLS_C
API_C = "kernel/duneos_kernel/src/api.c"
SUPERVISOR_C = "kernel/duneos_kernel/src/supervisor.c"
ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"

# Names an app gets from the toolchain's libc.a (policy rows, not exports).
PURE_NAMES = ("time", "gmtime", "gmtime_r", "difftime", "timegm", "localtime",
              "localtime_r", "mktime", "strftime", "tzset", "asctime", "asctime_r",
              "ctime", "ctime_r")
# Names libdune defines inside the app (pure bookkeeping on libc structs).
LIBDUNE_NAMES = (
    "pthread_attr_init", "pthread_attr_destroy", "pthread_attr_getstacksize",
    "pthread_attr_setstacksize", "pthread_attr_getdetachstate",
    "pthread_attr_setdetachstate", "pthread_mutexattr_init",
    "pthread_mutexattr_destroy", "pthread_mutexattr_settype",
    "pthread_mutexattr_gettype", "pthread_condattr_init",
    "pthread_condattr_destroy", "pthread_condattr_setclock",
    "pthread_condattr_getclock", "pthread_rwlockattr_init",
    "pthread_rwlockattr_destroy", "pthread_equal", "pthread_setcancelstate",
    "pthread_setcanceltype", "pthread_testcancel", "pthread_cancel",
    "pthread_key_create", "pthread_key_delete", "pthread_getspecific",
    "pthread_setspecific")
# Names the kernel provides, new in this change (libdune defines none of them).
KERNEL_NAMES = (
    "pthread_cond_init", "pthread_cond_destroy", "pthread_cond_signal",
    "pthread_cond_broadcast", "pthread_cond_wait", "pthread_cond_timedwait",
    "pthread_rwlock_init", "pthread_rwlock_destroy", "pthread_rwlock_rdlock",
    "pthread_rwlock_wrlock", "pthread_rwlock_tryrdlock",
    "pthread_rwlock_trywrlock", "pthread_rwlock_timedrdlock",
    "pthread_rwlock_timedwrlock", "pthread_rwlock_unlock",
    "pthread_mutex_timedlock", "pthread_once", "pthread_detach", "sched_yield",
    "sem_timedwait", "sem_getvalue", "clock_getres", "clock_nanosleep",
    "clock_settime")
# Blocking entries that complete a stop at a safe point (Q5).
SAFE_POINTS = ("pthread_cond_wait", "pthread_cond_timedwait", "sem_wait",
               "sem_timedwait", "pthread_join", "clock_nanosleep", "sleep",
               "usleep", "nanosleep")


def blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def libdune_texts():
    names = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "libdune/src"],
                           capture_output=True, check=True, text=True).stdout.split()
    return {n: blob(n) for n in names if n.endswith(".c")}


def channel_errors(symbols_text, libdune, pure):
    """Every way the channel rule of POSIX-03 is broken."""
    bad = []
    exported = symcheck.exported_names(symbols_text)
    defined = {n: sorted(f for f, t in libdune.items()
                         if n in P.libdune_defs({f: t}))
               for n in LIBDUNE_NAMES + KERNEL_NAMES + PURE_NAMES}
    for n in PURE_NAMES:
        if n not in pure:
            bad.append(f"{n}: not a libc_pure.yaml row")
        if n in exported:
            bad.append(f"{n}: exported although it is pure")
    for n in LIBDUNE_NAMES:
        if n in exported:
            bad.append(f"{n}: exported although libdune provides it")
        if len(defined[n]) != 1:
            bad.append(f"{n}: defined in {len(defined[n])} libdune files")
    for n in KERNEL_NAMES:
        if n not in exported:
            bad.append(f"{n}: not exported")
        if defined[n]:
            bad.append(f"{n}: also defined in {defined[n]}")
    return bad


def pure_rows():
    return purelibc.load_policy(REPO_ROOT / "tools/dbt/libc_pure.yaml")["libc"]


def test_one_channel_per_name():
    assert channel_errors(blob(SYMBOLS_C), libdune_texts(), pure_rows()) == []


def test_a_synthetic_export_of_a_pure_name_is_caught():
    text = blob(SYMBOLS_C).replace(
        "static const duneos_symbol_t s_symbol_table[] = {",
        'static const duneos_symbol_t s_symbol_table[] = {\n    SYM("time", duneos_time),', 1)
    assert 'SYM("time"' in text
    errors = channel_errors(text, libdune_texts(), pure_rows())
    assert "time: exported although it is pure" in errors


def test_a_libdune_name_exported_or_a_kernel_name_defined_twice_is_caught():
    libdune = dict(libdune_texts())
    libdune["libdune/src/extra.c"] = "int sched_yield(void)\n{\n    return 0;\n}\n"
    symbols = blob(SYMBOLS_C).replace(
        "static const duneos_symbol_t s_symbol_table[] = {",
        'static const duneos_symbol_t s_symbol_table[] = {\n'
        '    SYM("pthread_key_create", pthread_key_create),', 1)
    errors = channel_errors(symbols, libdune, pure_rows())
    assert "pthread_key_create: exported although libdune provides it" in errors
    assert any(e.startswith("sched_yield: also defined in") for e in errors)


def test_clock_settime_needs_the_time_permission():
    assert symcheck.exported_perms(blob(SYMBOLS_C))["clock_settime"] == "DUNEOS_PERM_TIME"


def test_no_app_visible_key_function_reaches_esp_idf_keys():
    exported = symcheck.exported_names(blob(SYMBOLS_C))
    assert not {n for n in exported if "pthread_key" in n or "specific" in n}
    assert "pthread_key" not in blob(API_C)
    assert not re.search(r"SYM\w*\(\"pthread_(?:key|[gs]et)", blob(SYMBOLS_C))


def function_bodies(text):
    out = {}
    for m in re.finditer(r"^(?:[A-Za-z_][\w \t\*]*?[ \t\*])?(\w+)\([^;{]*\)\s*(?:__attribute__\(\([^)]*\)\)\s*)?\n\{\n(.*?)\n\}\n",
                         text, re.S | re.M):
        out[m.group(1)] = m.group(2)
    return out


# The calls that complete a stop: the plain safe point, and since POSIX-04 the
# one that reports a delivered signal so the call returns EINTR.
STOP_POINTS = ("duneos_supervisor_stop_point()", "duneos_supervisor_signal_point()",
               "duneos_supervisor_signal_point_cond(mutex)", "eintr_point()")


def reaches_stop_point(name, bodies, seen=None):
    seen = seen if seen is not None else set()
    if name in seen or name not in bodies:
        return False
    seen.add(name)
    body = bodies[name]
    if any(p in body for p in STOP_POINTS):
        return True
    return any(reaches_stop_point(callee, bodies, seen)
               for callee in re.findall(r"\b(\w+)\(", body))


def kernel_bodies():
    bodies = {}
    for path in (SYMBOLS_C, SUPERVISOR_C, API_C):
        bodies.update(function_bodies(blob(path)))
    return bodies


def row_target(symbol):
    m = re.search(r'SYM\("%s",\s*(\w+)\s*\)' % symbol, blob(SYMBOLS_C))
    assert m, f"no export row for {symbol}"
    return m.group(1)


@pytest.mark.parametrize("name", SAFE_POINTS)
def test_every_blocking_entry_is_a_safe_point(name):
    assert reaches_stop_point(row_target(name), kernel_bodies()), name


def test_removing_the_stop_point_is_caught():
    bodies = kernel_bodies()
    target = row_target("sem_timedwait")
    assert reaches_stop_point(target, bodies)
    bodies = dict(bodies)
    for fn in ("sem_wait_until", target):
        for p in STOP_POINTS:
            bodies[fn] = bodies[fn].replace(p, "")
    assert not reaches_stop_point(target, bodies)


def test_the_api_table_and_the_export_row_share_the_wrapper():
    api = blob(API_C)
    for field, wrapper in (("pthread_join", "duneos_supervisor_pthread_join"),
                           ("pthread_exit", "duneos_supervisor_pthread_exit"),
                           ("pthread_self", "duneos_supervisor_pthread_self")):
        assert re.search(r"\.%s\s*=\s*%s\b" % (field, wrapper), api), field
        assert row_target(field) == wrapper
    assert "duneos_sem_wait(s)" in api and row_target("sem_wait") == "duneos_sem_wait"


def test_pthread_exit_on_an_app_task_ends_the_instance():
    body = function_bodies(blob(SUPERVISOR_C))["duneos_supervisor_pthread_exit"]
    assert re.search(r"if \(duneos_supervisor_in_app_task\(\)\) duneos_exit\(0\);", body)


def test_the_cond_handle_carries_the_clock_the_wait_is_measured_against():
    text = blob(SYMBOLS_C)
    assert "duneos_cond_wait_us(d->clock" in text
    assert "pthread_condattr_setclock" not in text


def test_the_stack_defaults_libdune_assumes_are_not_overridden():
    defaults = blob("sdkconfig.defaults")
    assert "CONFIG_PTHREAD_TASK_STACK_SIZE_DEFAULT" not in defaults
    assert "CONFIG_PTHREAD_STACK_MIN" not in defaults
    src = blob("libdune/src/libdune_pthread.c")
    assert "DUNEOS_PTHREAD_STACK_DEFAULT 3072u" in src
    assert "DUNEOS_PTHREAD_STACK_MIN     768u" in src


def test_the_slice_is_well_inside_the_stop_grace():
    policy = blob("kernel/duneos_kernel/include/duneos/supervisor_policy.h")
    slice_ms = int(re.search(r"DUNEOS_STOP_SLICE_MS (\d+)u", policy).group(1))
    grace_ms = int(re.search(r"DUNEOS_STOP_GRACE_MS (\d+)u", policy).group(1))
    assert slice_ms * 4 <= grace_ms


def test_the_abi_history_names_the_series_and_the_version_follows():
    abi = blob(ABI_H)
    assert "v10: POSIX-03..06 exports (one bump for the series)" in abi
    assert re.search(r"#define DUNEOS_ABI_VERSION\s+[12][0-9]\b", abi)
    assert re.search(r'#define DUNEOS_VERSION_STRING\s+"0\.[12]\d\.0"', abi)


def test_the_app_header_for_semaphores_is_in_the_sdk_include_path():
    header = blob("kernel/duneos_kernel/include/semaphore.h")
    assert "typedef unsigned int sem_t;" in header
    for name in ("sem_timedwait", "sem_getvalue"):
        assert name in header


def committed_page_rows():
    rows = {}
    for line in blob(P.PAGE).splitlines():
        if line.startswith("| `"):
            cells = [c.strip() for c in re.split(r"(?<!\\) \| ", line.strip("| "))]
            rows[cells[0].strip("`")] = cells
    return rows


PROVIDED_ROWS = (
    "pthread_attr_init", "pthread_attr_destroy", "pthread_attr_getdetachstate",
    "pthread_attr_setdetachstate", "pthread_attr_getstacksize",
    "pthread_attr_setstacksize", "pthread_mutexattr_init",
    "pthread_mutexattr_destroy", "pthread_cond_init", "pthread_cond_destroy",
    "pthread_cond_signal", "pthread_cond_broadcast", "pthread_cond_wait",
    "pthread_cond_timedwait", "pthread_condattr_init", "pthread_condattr_destroy",
    "pthread_condattr_getclock", "pthread_condattr_setclock",
    "pthread_rwlock_init", "pthread_rwlock_destroy", "pthread_rwlock_rdlock",
    "pthread_rwlock_wrlock", "pthread_rwlock_tryrdlock", "pthread_rwlock_trywrlock",
    "pthread_rwlock_timedrdlock", "pthread_rwlock_timedwrlock",
    "pthread_rwlock_unlock", "pthread_rwlockattr_init", "pthread_rwlockattr_destroy",
    "pthread_once", "pthread_key_create", "pthread_key_delete",
    "pthread_getspecific", "pthread_setspecific", "pthread_detach",
    "pthread_equal", "pthread_mutex_timedlock", "sched_yield", "sem_init",
    "sem_destroy", "sem_wait", "sem_trywait", "sem_post", "sem_timedwait",
    "sem_getvalue", "clock_getres", "clock_nanosleep", "clock_settime", "time",
    "gmtime", "gmtime_r", "difftime", "localtime", "localtime_r", "mktime",
    "strftime", "tzset", "asctime", "asctime_r", "ctime", "ctime_r")
PARTIAL_ROWS = {
    "pthread_cancel": "always fails with ENOSYS: no cancellation",
    "pthread_setcancelstate": "no cancellation request is ever pending",
    "pthread_setcanceltype": "no cancellation request is ever pending",
    "pthread_testcancel": "no cancellation request is ever pending"}
ABSENT_ROWS = ("sem_open", "sem_close", "sem_unlink", "timer_create",
               "pthread_barrier_init", "pthread_spin_init", "pthread_attr_setstack")


def test_the_inventory_reports_slice_a_and_b():
    rows = committed_page_rows()
    status = lambda n: rows[n][P.LEVELS.__len__() and 4]  # noqa: E731
    for name in PROVIDED_ROWS:
        assert status(name) == "provided", name
    for name, note in PARTIAL_ROWS.items():
        assert status(name) == "partial", name
        assert rows[name][8] == note, name
    for name in ABSENT_ROWS:
        assert status(name) == "absent", name
    assert rows["clock_settime"][6] == "TIME"


def test_the_calendar_names_find_getenv_and_the_locks_in_libdune():
    from dbt import posix_inventory
    defined = posix_inventory.libdune_defs(libdune_texts())
    for name in ("getenv", "__retarget_lock_acquire_recursive",
                 "__retarget_lock_release_recursive"):
        assert name in defined, name


def test_the_second_link_pass_hands_libdune_to_the_member_selection(tmp_path, monkeypatch):
    from dbt import builder, symcheck as sc
    seen = {}
    dune = tmp_path / "libdune.a"
    dune.write_bytes(b"")
    elf = tmp_path / "app.elf"
    elf.write_bytes(b"")
    monkeypatch.setattr(purelibc, "archives_for", lambda tc, cf: (tmp_path / "libc.a", None))
    monkeypatch.setattr(purelibc, "index_archive",
                        lambda tc, path: ("archive", path.name))
    monkeypatch.setattr(purelibc, "select_members",
                        lambda *a: seen.setdefault("args", a) and {})
    monkeypatch.setattr(sc, "undefined_symbols", lambda d: [])
    monkeypatch.setattr(sc, "defined_symbols", lambda d: set())
    monkeypatch.setattr(sc, "exported_names", lambda *a: set())
    tc = {k: "x" for k in ("cc", "nm", "ar", "readelf")}
    builder.link_pure_libc(elf, tmp_path, None, tc, [], {}, dune)
    assert seen["args"][-2] == ("archive", "libdune.a")
