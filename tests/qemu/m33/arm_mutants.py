#!/usr/bin/env python3
"""SPEC-SCHED-02 B2: seeded faults of the Arm port, the chip half of the QEMU image and the lock.

    python3 arm_mutants.py [--only N[,N]] [--list]

Each fault is one edit of a copy of the sources; the image is built with the edit and run on QEMU, and the fault is
caught when the run fails or times out. The unmutated image runs first and must pass. A fault QEMU cannot show is not
here: it is listed in docs/adr/088 under what only the chip proves (memory order on a real bus, EXTEXCLALL, the
doorbell and MTIME hardware, the 16-byte exclusive granule, flash writes, the speed of anything), and so is the
fault "no ISB after cpsie": QEMU takes a pending exception at the end of the translation block that cpsie closes,
whatever follows, and the run of that fault passed.
"""
import argparse
import os
import shutil
import sys
import tempfile

import run_qemu as rq

ARM = os.path.join(rq.ROOT, "arch", "arm_cortex_m", "sched")
LOCK = os.path.join(rq.ROOT, "arch", "rp2350", "sched", "dsched_ticket_lock.c")
AN = os.path.join(rq.HERE, "an5xx.c")
PORT = os.path.join(ARM, "dsched_port_armv8m.c")
HDR = os.path.join(ARM, "dsched_armv8m.h")
ARCH = os.path.join(ARM, "include", "duneos", "dsched_port_arch.h")

# (name, file, old, new, machine, image kind)
M = [
    ("the s16-s31 of a task are not saved", PORT, 'SAVE_FP\n    "stmdb', '"stmdb', "an505", "contract"),
    ("PSPLIM of a task is not restored", PORT, '    "msr psplim, r1\\n"\n    "cpsie i', '    "cpsie i', "an521", "contract"),
    ("r4-r11 are not restored", PORT, '"ldmia r0!, {r1, r4-r11, lr}\\n"\n    RESTORE_FP', '"ldmia r0!, {r1, lr}\\n"\n    RESTORE_FP', "an521", "contract"),
    ("a switch asked while masked is not pended", PORT, '    DSCHED_ARM_SCS(DSCHED_ARM_ICSR) = DSCHED_ARM_ICSR_PENDSVSET;\n    /* Without the ISB a request made with interrupts on is taken a few instructions late. */\n    __asm__ volatile("dsb\\n\\tisb" : : : "memory");\n}\n\n/*', '}\n\n/*', "an521", "contract"),
    ("the timer handler does not disarm", AN, "    g_deadline[c] = UINT64_MAX;\n    dsched_irq_t s", "    dsched_irq_t s", "an521", "contract"),
    ("a directed interrupt is never raised", AN, "    R(MHU_SET(core)) = 1u;", "    (void)core;", "an521", "contract"),
    ("the directed interrupt is cleared after the handler", AN, "    R(MHU_CLR(c)) = 0xFu;\n    dsched_irq_t s = dsched_port_irq_off();\n    dsched_on_ipi();\n    dsched_port_irq_restore(s);",
     "    dsched_irq_t s = dsched_port_irq_off();\n    dsched_on_ipi();\n    dsched_port_irq_restore(s);\n    R(MHU_CLR(c)) = 0xFu;", "an521", "contract"),
    ("the clock is 32 bits", AN, "        return ((uint64_t)h << 31) | (lo & 0x7FFFFFFFu);", "        return (uint64_t)lo;", "an521", "contract"),
    ("the lock does not exclude", LOCK, "    while (atomic_load_explicit(&g_lock.serving, memory_order_acquire) != ticket) {\n        atomic_signal_fence(memory_order_seq_cst);\n    }", "    (void)ticket;", "an521", "contract"),
    ("the lock is a test-and-set (unfair)", LOCK, "    uint32_t ticket = atomic_fetch_add_explicit(&g_lock.next, 1u, memory_order_relaxed);\n    while (atomic_load_explicit(&g_lock.serving, memory_order_acquire) != ticket) {\n        atomic_signal_fence(memory_order_seq_cst);\n    }",
     "    for (;;) {\n        uint32_t z = 0u;\n        if (atomic_compare_exchange_weak_explicit(&g_lock.next, &z, 1u, memory_order_acquire, memory_order_relaxed)) {\n            break;\n        }\n    }", "an521", "contract"),
    ("PendSV, SysTick and the directed interrupt are not one priority", HDR, "#define DSCHED_ARM_PRIO_IRQ      0xFFu", "#define DSCHED_ARM_PRIO_IRQ      0x40u", "an521", "contract"),
    ("the wait for interrupt unmasks, then sleeps", PORT, '__asm__ volatile("dsb\\n\\twfi" : : : "memory");', '__asm__ volatile("cpsie i\\n\\tisb\\n\\twfi\\n\\tcpsid i" : : : "memory");', "an521", "contract"),
    ("the exception return value is not saved", PORT, '"stmdb r0!, {r1, r4-r11, lr}\\n"', '"stmdb r0!, {r1, r4-r11}\\n\\tsub r0, r0, #4\\n"', "an521", "contract"),
]


def prepare(scratch, edit):
    for src in (PORT, HDR, AN, LOCK):
        shutil.copy(src, scratch)
    os.makedirs(os.path.join(scratch, "duneos"), exist_ok=True)
    shutil.copy(ARCH, os.path.join(scratch, "duneos"))
    if edit is None:
        return
    name, path, old, new, _, _ = edit
    p = os.path.join(scratch, "duneos" if path == ARCH else "", os.path.basename(path))
    text = open(p).read()
    if text.count(old) != 1:
        raise SystemExit("edit %r matches %d times" % (name, text.count(old)))
    open(p, "w").write(text.replace(old, new))


def run_one(edit, machine, kind, timeout):
    scratch = tempfile.mkdtemp(prefix="m33mut-", dir=os.environ.get("TMPDIR"))
    prepare(scratch, edit)
    srcs = [s for s in rq.sources(kind)]
    mapping = {PORT: "dsched_port_armv8m.c", LOCK: "dsched_ticket_lock.c", AN: "an5xx.c"}
    srcs = [os.path.join(scratch, mapping[s]) if s in mapping else s for s in srcs]
    elf = os.path.join(scratch, "image.elf")
    rq.build(kind, machine, elf, [], srcs=srcs, extra_inc=[scratch])
    return rq.run(machine, elf, timeout)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--timeout", type=int, default=150)
    a = ap.parse_args()
    if a.list:
        for i, m in enumerate(M, 1):
            print(i, m[0], "(%s)" % m[4])
        return 0
    only = {int(x) for x in a.only.split(",") if x}
    rc, out = run_one(None, "an521", "contract", a.timeout)
    if rc != 0:
        print("the unmutated image fails:\n" + out)
        return 1
    missed = 0
    for i, m in enumerate(M, 1):
        if only and i not in only:
            continue
        rc, out = run_one(m, m[4], m[5], a.timeout)
        caught = rc != 0
        tail = [l for l in out.splitlines() if "FAIL" in l or "timeout" in l or "failed=" in l][:1]
        print("%2d %s  %s  <- %s: %s" % (i, "ok  " if caught else "MISS", m[0], m[4], tail[0] if tail else "rc=%d" % rc))
        missed += 0 if caught else 1
    print("%d of %d faults missed" % (missed, len([1 for i in range(1, len(M) + 1) if not only or i in only])))
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
