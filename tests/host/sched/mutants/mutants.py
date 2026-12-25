#!/usr/bin/env python3
"""SCHED-01 S4, AC20: the mutations of lib/sched, each applied to a copy, each of which the suites must catch.

    python3 mutants.py [--only N[,N]] [--jobs J] [--keep] [--list]

A mutation is a list of recorded edits (file, old text, new text). An edit whose old text does not
occur exactly once in its file fails the run: a mutation never applies by accident to the wrong place.
lib/sched itself is never edited: the copy lives in a scratch directory.

A mutation is caught when any of the suites below, built against the copy, fails or crashes. Suites
are the simulator tests of S1-S3 and the explorer (`fast`), all on 2 virtual cores; mutation 14 is
caught only by the page-guard build of the explorer, by design (it is the proof that the guard works).
A copy that does not compile is an error, not a catch. The unmutated tree is run first and must pass.
"""
import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
HOST = os.path.abspath(os.path.join(HERE, "..", ".."))         # tests/host
ROOT = os.path.abspath(os.path.join(HOST, "..", ".."))
CFLAGS = ["-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Wno-error", "-D_POSIX_C_SOURCE=200809L", "-U_FORTIFY_SOURCE",
          "-D_FORTIFY_SOURCE=3", "-D_DEFAULT_SOURCE", "-DDSCHED_CHECKS"]
LIB = ["dsched.c", "dsched_timer.c", "dsched_class.c", "dsched_sync.c", "dsched_service.c"]
# (suite, cores): the simulator tests on 2 virtual cores, then the ones that need more than two. A restricted allowed
# set exists only from 3 cores (on 2 a task is pinned or free), so some faults are invisible below that.
SUITES = [("core", 2), ("timer", 2), ("task", 2), ("trace", 2), ("sync", 2), ("mutex", 2), ("service", 2), ("critical", 2),
          ("budget", 2), ("fair", 2), ("place", 2), ("proof", 2), ("proof", 4), ("place", 4), ("core", 4)]
EXPLORER_CORES = (2, 3)

# (number, description, [(file, old, new)], guard)
M = []


def mut(n, desc, edits, guard=False):
    M.append((n, desc, edits, guard))


mut(1, "block without re-checking the condition", [("dsched_sync.c",
    """        park_locked(&s, self, &sem->wq, DSCHED_WK_OBJ, deadline, 0);
        if (take_done_locked(self)) {
            dsched_unlock(s);
            return 0;
        }
""", """        park_locked(&s, self, &sem->wq, DSCHED_WK_OBJ, deadline, 0);
        (void)take_done_locked(self);
        dsched_unlock(s);
        return 0;
""")])
mut(2, "directed interrupt not sent", [("dsched.c",
    "    dsched_g.stats.ipis++;\n    dsched_port_ipi(c);\n}", "    dsched_g.stats.ipis++;\n    (void)c;\n}")])
mut(3, "directed interrupt sent before the task is queued", [("dsched.c",
    """    dsched_rq_insert_locked(t, false);
    if (outranks != NULL) {
        *outranks = outranks_here(t);
    }
    dsched_place_notify_locked(t);""", """    dsched_notify_locked(t->home);
    dsched_port_unlock();
    dsched_port_lock();
    dsched_rq_insert_locked(t, false);
    if (outranks != NULL) {
        *outranks = outranks_here(t);
    }
    dsched_place_notify_locked(t);""")])
mut(4, "a current task put in a ready queue", [("dsched.c",
    "    if (t->on_core != 0u) {\n        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);", "    if (0) {\n        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);")])
mut(5, "timeout and give both wake the waiter", [("dsched.c",
    "    if (t->state != DSCHED_ST_BLOCKED) {\n        return false;\n    }\n    dsched_unwait_locked(t);",
    "    dsched_unwait_locked(t);")])
mut(6, "delete returns before the other core has left the task", [("dsched.c",
    "        if (t->on_core == 0u) {\n            break;\n        }", "        if (1) {\n            break;\n        }")])
mut(7, "a give wakes a suspended task", [
    ("dsched.c", "    if (t->state != DSCHED_ST_BLOCKED) {\n        return false;\n    }\n    dsched_unwait_locked(t);",
     "    if (t->state != DSCHED_ST_BLOCKED && t->state != DSCHED_ST_SUSPENDED) {\n        return false;\n    }\n    dsched_unwait_locked(t);"),
    ("dsched.c", "    } else if (t->state == DSCHED_ST_BLOCKED) {\n        dsched_unwait_locked(t);\n    }\n    t->state = DSCHED_ST_SUSPENDED;",
     "    }\n    t->state = DSCHED_ST_SUSPENDED;")])
mut(8, "inherited level kept after a waiter leaves", [("dsched_sync.c",
    "    (void)t;\n    DSCHED_ASSERT_LOCKED();\n    owner_update_locked(mutex_of(wq));", "    (void)t;\n    (void)wq;\n    DSCHED_ASSERT_LOCKED();")])
mut(9, "inherited task not re-sorted on its home core", [("dsched.c",
    "    } else if (t->state == DSCHED_ST_READY) {\n        dsched_rq_remove_locked(t);\n        dsched_rq_insert_locked(t, false);\n        dsched_place_notify_locked(t);",
    "    } else if (t->state == DSCHED_ST_READY) {\n        dsched_place_notify_locked(t);")])
mut(10, "all inheritance dropped at the first unlock", [("dsched_sync.c",
    "        uint8_t inh = inherited_locked(self);\n        if (inh != self->inh) {", "        uint8_t inh = 0;\n        if (inh != self->inh) {")])
mut(11, "steal ignores the allowed set", [("dsched_class.c",
    "            if ((p->flags & DSCHED_TF_ANY) && (p->allowed & (1u << c))) {", "            if ((p->flags & DSCHED_TF_ANY)) {")])
mut(12, "steal without removing from the home queue", [("dsched_class.c",
    "    if (t != NULL) {\n        dsched_rq_remove_locked(t);\n        credit_clamp(t, c, dsched_port_now_us());",
    "    if (t != NULL) {\n        credit_clamp(t, c, dsched_port_now_us());")])
mut(13, "stopped timer still fires", [("dsched_service.c",
    "    disarm_locked(tm);\n    dsched_unlock(s);\n    return 0;\n}\n\nbool dsched_timer_active",
    "    (void)tm;\n    dsched_unlock(s);\n    return 0;\n}\n\nbool dsched_timer_active")])
mut(14, "a field written outside the lock", [("dsched.c",
    "        dsched_list_remove(&found->link);\n        found->state = DSCHED_ST_FREE;\n    }\n    dsched_unlock(s);\n    if (found == NULL) {\n        return false;\n    }",
    "        dsched_list_remove(&found->link);\n    }\n    dsched_unlock(s);\n    if (found == NULL) {\n        return false;\n    }\n    found->state = DSCHED_ST_FREE;")],
    guard=True)
mut(15, "timer not re-armed for an earlier deadline", [("dsched_timer.c",
    "    if (h->next == &e->node) {\n        dsched_timer_rearm_locked(c);\n    }", "    (void)0;")])
mut(16, "interrupts enabled before the unlock", [("dsched_internal.h",
    "#if DSCHED_NUM_CORES > 1\n    dsched_port_unlock();\n#endif\n    dsched_port_irq_restore(s);\n}",
    "    dsched_port_irq_restore(s);\n#if DSCHED_NUM_CORES > 1\n    dsched_port_unlock();\n#endif\n}")])
mut(17, "idle sleeps without re-checking", [("dsched.c",
    "        bool work = dsched_needs_switch_locked(c);", "        bool work = false;")])
mut(18, "budget not charged across a move", [("dsched_class.c",
    "    charge(dsched_core(c), t, now);\n    if (is_hard(t)) {", "    charge(dsched_core(t->home), t, now);\n    if (is_hard(t)) {")])
mut(19, "waking task keeps its old consumed time", [("dsched_class.c",
    "    window_check(t, now);\n    credit_clamp(t, t->home, now);\n}", "    window_check(t, now);\n}")])
mut(20, "a multi-wake holds a stale waiter after releasing the lock", [("dsched_sync.c",
    "    for (;;) {\n        dsched_task_t *w = satisfied_waiter_locked(g);\n        if (w == NULL) {\n            break;\n        }\n        uint32_t snapshot = g->bits;",
    "    dsched_task_t *stale = satisfied_waiter_locked(g);\n    for (;;) {\n        dsched_task_t *w = stale;\n        if (w == NULL) {\n            break;\n        }\n        uint32_t snapshot = g->bits;"),
    ("dsched_sync.c", "        any_higher = any_higher || out;\n        dsched_relock(&s);",
     "        any_higher = any_higher || out;\n        stale = satisfied_waiter_locked(g);\n        dsched_relock(&s);")])


def apply(libdir, edits):
    for fname, old, new in edits:
        p = os.path.join(libdir, fname)
        src = open(p).read()
        n = src.count(old)
        if n != 1:
            raise RuntimeError("%s: the edit matches %d times, it must match exactly once: %r" % (fname, n, old[:60]))
        open(p, "w").write(src.replace(old, new))


def run(cmd, timeout, cwd):
    try:
        r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, text=True, errors="replace")
        return r.returncode, r.stdout
    except subprocess.TimeoutExpired as e:
        return 124, "timeout\n" + (e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or ""))


def build_and_run(work, name, sources, extra, args, guard=False, timeout=600):
    """Returns (verdict, text): 'ok', 'fail' (the suite caught something) or 'error' (did not build)."""
    exe = os.path.join(work, name)
    inc = ["-I" + os.path.join(work, "lib/sched/include"), "-I" + os.path.join(work, "lib/sched"),
           "-I" + os.path.join(HOST, "sched/sim"), "-I" + HOST]
    cmd = ["gcc"] + CFLAGS + extra + inc + sources + [os.path.join(work, "lib/sched", f) for f in LIB] + ["-o", exe]
    if guard:
        cmd += ["-no-pie", "-Wl,-T," + os.path.join(HOST, "sched/explore/guard.ld")]
    rc, out = run(cmd, 240, HOST)
    if rc != 0:
        return "error", "build failed:\n" + out[-1500:]
    rc, out = run([exe] + args, timeout, HOST)
    if rc == 0:
        return "ok", ""
    return "fail", out


def suites(work, guard):
    sched = os.path.join(HOST, "sched")
    jobs = []
    if not guard:
        for s, nc in SUITES:
            src = [os.path.join(sched, "test_dsched_%s.c" % s), os.path.join(sched, "sim/sim.c")]
            extra = ["-DDSCHED_SIM_CORES=%d" % nc]
            if s == "critical":
                extra += ["-I" + os.path.join(sched, "osal"), "-I" + os.path.join(ROOT, "kernel/duneos_kernel/include")]
            if not os.path.exists(src[0]):
                continue
            jobs.append(("test_dsched_%s_%d" % (s, nc), src, extra, [], False))
    ex = os.path.join(sched, "explore")
    exsrc = [os.path.join(ex, f) for f in ("explore.c", "scenarios.c", "test_dsched_explore.c")] + [os.path.join(sched, "sim/sim.c")]
    extra = ["-fdata-sections", "-DSIM_MAX_TASKS=24u", "-I" + ex]
    if guard:
        jobs.append(("explore_guard_2", exsrc + [os.path.join(ex, "explore_guard.c")], extra + ["-DEX_GUARD", "-DDSCHED_SIM_CORES=2"], ["mutant"], True))
    else:
        for nc in EXPLORER_CORES:
            jobs.append(("explore_%d" % nc, exsrc, extra + ["-DDSCHED_SIM_CORES=%d" % nc], ["mutant"], False))
    return jobs


def check(n, desc, edits, guard, keep, base, explorer_only=False, only_suite=""):
    work = tempfile.mkdtemp(prefix="dsched-mut%02d-" % n)
    try:
        shutil.copytree(os.path.join(ROOT, "lib/sched"), os.path.join(work, "lib/sched"), ignore=shutil.ignore_patterns("port"))
        if edits:
            apply(os.path.join(work, "lib/sched"), edits)
        for name, src, extra, args, g in suites(work, guard):
            if explorer_only and not name.startswith("explore"):
                continue
            if only_suite and only_suite not in name:
                continue
            verdict, text = build_and_run(work, name, src, extra, args, g)
            if verdict == "error":
                return n, "ERROR", name, text
            if verdict == "fail":
                lines = [l for l in text.splitlines() if l.strip()]
                first = next((l for l in lines if "FAIL" in l or "panic" in l or "violation" in l or "timeout" in l), lines[0] if lines else "")
                return n, "CAUGHT", name, first[:200]
        return n, "SURVIVED", "", ""
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--only-suite", default="", help="run only the binaries whose name contains this text (probing a new test)")
    ap.add_argument("--no-baseline", action="store_true")
    ap.add_argument("--explorer-only", action="store_true", help="skip the simulator tests: which mutations the explorer finds by itself")
    a = ap.parse_args()
    if a.list:
        for n, d, e, g in M:
            print("%2d  %s%s" % (n, d, "  [page guard]" if g else ""))
        return 0
    assert len(M) == 20 and [m[0] for m in M] == list(range(1, 21))
    only = {int(x) for x in a.only.split(",") if x}
    todo = [m for m in M if not only or m[0] in only]
    bad = 0
    if not a.no_baseline:
        for guard in (False, True):
            n, v, name, text = check(0, "unmutated", [], guard, False, True, False, a.only_suite)
            print("baseline%s: %s %s %s" % (" (guard)" if guard else "", "passes" if v == "SURVIVED" else v, name, text))
            if v != "SURVIVED":
                return 1
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        futs = {pool.submit(check, n, d, e, g, a.keep, False, a.explorer_only, a.only_suite): (n, d) for n, d, e, g in todo}
        res = {}
        for f in concurrent.futures.as_completed(futs):
            n, v, name, text = f.result()
            res[n] = (v, name, text)
    for n, d, e, g in todo:
        v, name, text = res[n]
        print("%2d %-8s %-58s %s %s" % (n, v, d, name, text))
        if v != "CAUGHT":
            bad += 1
    print("%d of %d mutations caught" % (len(todo) - bad, len(todo)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
