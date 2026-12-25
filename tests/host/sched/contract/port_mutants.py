#!/usr/bin/env python3
"""SCHED-02 B1: deliberate faults of the PC port, each of which the port-contract suite must catch.

    python3 port_mutants.py [--only N[,N]] [--list]

A fault is a list of recorded edits (file, old text, new text) of the PC port's source. An edit whose old text
does not occur exactly once fails the run, so a fault never applies to the wrong place. The port is edited on a
copy in a scratch folder; the suite is built from the copy with 1 and 2 cores and a fault is caught when either
binary exits non-zero, crashes or times out. The unmutated port is run first and must pass.

The faults that only the chip (or QEMU) can show are listed in docs/adr/087: memory order, EXTEXCLALL, MTIME and
MTIMECMP behaviour, doorbell merging, the fairness of the lock, WFI with PRIMASK set.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
HOST = os.path.abspath(os.path.join(HERE, "..", ".."))
ROOT = os.path.abspath(os.path.join(HOST, "..", ".."))
PORT = os.path.join(ROOT, "lib", "sched", "port", "posix")
CFLAGS = ["-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-D_POSIX_C_SOURCE=200809L", "-U_FORTIFY_SOURCE",
          "-D_FORTIFY_SOURCE=3", "-D_DEFAULT_SOURCE"]
WRAPS = ["malloc", "calloc", "realloc", "aligned_alloc", "free", "printf", "fprintf", "vprintf", "vfprintf", "puts",
         "putchar", "fputs", "fputc", "fwrite", "fflush"]
M = []


def mut(n, desc, edits):
    M.append((n, desc, edits))


PORT_C = "dsched_port_posix.c"

mut(1, "interrupts unmasked without the switch signal (a pending switch waits)", [(PORT_C,
    "void dsched_port_irq_restore(dsched_irq_t state)\n{\n    if (!state) {\n        pthread_sigmask(SIG_UNBLOCK, &g_irqset, NULL);",
    "void dsched_port_irq_restore(dsched_irq_t state)\n{\n    if (!state) {\n        sigset_t only_timer;\n        sigemptyset(&only_timer);\n        sigaddset(&only_timer, SIG_TIMER);\n        pthread_sigmask(SIG_UNBLOCK, &only_timer, NULL);")])
mut(2, "a switch asked while masked is dropped", [(PORT_C,
    "    pc->sw = 1;\n    if (!pc->in_irq) {\n        pthread_kill(pthread_self(), SIG_SOFT);\n    }",
    "    sigset_t cur;\n    pthread_sigmask(SIG_BLOCK, NULL, &cur);\n    if (!sigismember(&cur, SIG_SOFT)) {\n        pc->sw = 1;\n    }\n    if (!pc->in_irq) {\n        pthread_kill(pthread_self(), SIG_SOFT);\n    }")])
mut(3, "directed interrupt flag cleared after the handler (a ring during it is lost)", [(PORT_C,
    "        if (atomic_exchange_explicit(&pc->pend, 0, memory_order_acquire) & PEND_IPI) {\n            dsched_on_ipi();\n        }",
    "        if (atomic_load_explicit(&pc->pend, memory_order_acquire) & PEND_IPI) {\n            dsched_on_ipi();\n            atomic_store_explicit(&pc->pend, 0, memory_order_release);\n        }")])
mut(4, "directed interrupt never sent", [(PORT_C,
    "    atomic_fetch_or_explicit(&pc->pend, PEND_IPI, memory_order_release);\n    pthread_kill(pc->th, SIG_SOFT);",
    "    atomic_fetch_or_explicit(&pc->pend, PEND_IPI, memory_order_release);")])
mut(5, "a deadline already past waits ten milliseconds", [(PORT_C,
    "    uint64_t host_deadline = deadline_us > off ? deadline_us - off : 0u;",
    "    uint64_t host_deadline = deadline_us > off ? deadline_us - off : 0u;\n    if (host_deadline < host_us() + 10000u) {\n        host_deadline = host_us() + 10000u;\n    }")])
mut(6, "UINT64_MAX does not disarm the timer", [(PORT_C,
    "    timer_settime(pc->timer, TIMER_ABSTIME, &its, NULL);\n}",
    "    if (its.it_value.tv_sec != 0 || its.it_value.tv_nsec != 0) {\n        timer_settime(pc->timer, TIMER_ABSTIME, &its, NULL);\n    }\n}")])
mut(7, "the timer repeats (an interrupt storm after the last deadline)", [(PORT_C,
    "    timer_settime(pc->timer, TIMER_ABSTIME, &its, NULL);\n}",
    "    if (its.it_value.tv_sec != 0 || its.it_value.tv_nsec != 0) {\n        its.it_interval.tv_nsec = 1000000;\n    }\n    timer_settime(pc->timer, TIMER_ABSTIME, &its, NULL);\n}")])
mut(8, "the clock is 32 bits", [(PORT_C,
    "    return host_us() + atomic_load_explicit(&g_clock_offset_us, memory_order_relaxed);",
    "    return (host_us() + atomic_load_explicit(&g_clock_offset_us, memory_order_relaxed)) & 0xFFFFFFFFu;")])
mut(9, "the scheduler lock does not exclude", [(PORT_C,
    "    while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) {\n        if (++spins >= 64u) {",
    "    while (0 && atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) {\n        if (++spins >= 64u) {")])
mut(10, "the wait for interrupt unmasks, then sleeps (a ring in between is lost)", [(PORT_C,
    "    sigsuspend(&wait);",
    "    sigset_t old;\n    pthread_sigmask(SIG_SETMASK, &wait, &old);\n    for (volatile int i = 0; i < 2000; i++) {\n    }\n    pause();\n    pthread_sigmask(SIG_SETMASK, &old, NULL);")])
mut(11, "dsched_port_in_irq() is false inside a handler", [(PORT_C,
    "    pcore_t *pc = this_core();\n    pc->in_irq = 1;\n    if (sig == SIG_TIMER) {",
    "    pcore_t *pc = this_core();\n    if (sig == SIG_TIMER) {")])
mut(12, "irq_off returns 0 whatever the state (a nested restore unmasks)", [(PORT_C,
    "    return (dsched_irq_t)sigismember(&old, SIG_SOFT);", "    (void)old;\n    return 0;")])


def run(cmd, timeout, cwd):
    try:
        r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
        return r.returncode, r.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return 124, "timeout"


def build_and_run(work, cores, timeout=150):
    exe = os.path.join(work, "t%d" % cores)
    src = [os.path.join(HERE, f) for f in ("contract_suite.c", "contract_core.c", "contract_regs.c", "contract_pc.c")]
    src += [os.path.join(work, PORT_C), os.path.join(work, "dsched_posix_guard.c")]
    cmd = ["gcc"] + CFLAGS + ["-DDSCHED_POSIX_CORES=%d" % cores, "-I" + HERE, "-I" + os.path.join(ROOT, "lib", "sched", "include"),
                              "-I" + work] + src + ["-pthread"] + ["-Wl,--wrap=" + w for w in WRAPS] + ["-o", exe]
    rc, out = run(cmd, 300, work)
    if rc != 0:
        return "build", out
    rc, out = run([exe], timeout, work)
    return rc, out


def check(n, desc, edits, keep):
    work = tempfile.mkdtemp(prefix="dsched-pmut%02d-" % n, dir=os.environ.get("TMPDIR"))
    shutil.copytree(PORT, work, dirs_exist_ok=True)
    for name, old, new in edits:
        p = os.path.join(work, name)
        s = open(p).read()
        if s.count(old) != 1:
            print("mutation %d: the old text occurs %d times in %s" % (n, s.count(old), name))
            return None
        open(p, "w").write(s.replace(old, new))
    caught = None
    for cores in (2, 1):
        rc, out = build_and_run(work, cores)
        if rc == "build":
            print("mutation %d does not compile:\n%s" % (n, out))
            return None
        if rc != 0:
            caught = "%d cores: %s" % (cores, (out.strip().splitlines() or ["rc %s" % rc])[-1][:90])
            break
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    return caught


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    if a.list:
        for n, d, _ in M:
            print("%2d  %s" % (n, d))
        return 0
    only = {int(x) for x in a.only.split(",") if x}
    base = tempfile.mkdtemp(prefix="dsched-pmut00-", dir=os.environ.get("TMPDIR"))
    shutil.copytree(PORT, base, dirs_exist_ok=True)
    for cores in (2, 1):
        rc, out = build_and_run(base, cores)
        if rc != 0:
            print("the unmutated port fails with %d cores:\n%s" % (cores, out[-800:]))
            return 1
    shutil.rmtree(base, ignore_errors=True)
    missed = 0
    for n, desc, edits in M:
        if only and n not in only:
            continue
        r = check(n, desc, edits, a.keep)
        print("%2d  %-4s %s%s" % (n, "ok" if r else "MISS", desc, ("  <- " + r) if r else ""))
        if not r:
            missed += 1
    print("%d of %d faults missed" % (missed, len([1 for n, _, _ in M if not only or n in only])))
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
