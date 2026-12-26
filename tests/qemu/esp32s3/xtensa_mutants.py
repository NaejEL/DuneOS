#!/usr/bin/env python3
"""Seeded faults of the Xtensa port and the ESP32-S3 half: each is one edit of a copy of a source, built and run on QEMU,
and is caught when the run fails or times out. The unmutated images run first and must pass.

    python3 xtensa_mutants.py [--only N[,N]] [--list]

Not here, because nothing on QEMU could catch it: the second read of the clock's low half, for a carry or another core's
latch between the two halves.
"""
import argparse
import os
import sys
import tempfile
from pathlib import Path

import run_qemu as rq
from dbt.toolchain import _esp_image

VEC = "arch/xtensa_lx7/sched/dsched_vectors_xtensa.S"
PORT = "arch/xtensa_lx7/sched/dsched_port_xtensa.c"
CHIP = "arch/xtensa_esp32s3/sched/dsched_esp32s3.c"
LOCK = "arch/rp2350/sched/dsched_ticket_lock.c"

# (name, file, old, new, image)
M = [
    ("the windows are not spilled before a switch", VEC, "    spill_windows\n    rsr.m0", "    rsr.m0", "contract"),
    ("the spill stops one step early", VEC, "    .rept   4\n    and     a12, a12, a12\n    rotw    3\n    .endr\n    and     a12, a12, a12\n    rotw    4",
     "    .rept   3\n    and     a12, a12, a12\n    rotw    3\n    .endr\n    rotw    7", "contract"),
    ("CALL12's overflow loses a11", VEC, "    s32e    a11, a0, -20\n", "", "contract"),
    ("CALL8's underflow loses a6", VEC, "    l32e    a6, a7, -24\n", "", "contract"),
    ("a9 is not restored", VEC, "    l32i    a9, a3, DSCHED_XT_F_A(9)\n", "", "contract"),
    ("SAR is not restored", VEC, "    wsr.sar a0\n", "", "contract"),
    ("LCOUNT is not restored", VEC, "    wsr.lcount a0\n    l32i    a0, a3, DSCHED_XT_F_BR", "    l32i    a0, a3, DSCHED_XT_F_BR", "contract"),
    ("SCOMPARE1 is not restored", VEC, "    wsr.scompare1 a0\n", "", "contract"),
    ("THREADPTR stays the previous task's", VEC, "    wur.threadptr a4\n", "", "contract"),
    ("M3 is not saved", VEC, "    s32i    a4, a3, DSCHED_XT_F_M(3)\n", "", "contract"),
    ("the FPU registers are not saved", VEC, "    ssi     f\\n, a5, 4 * \\n\n", "    nop\n", "contract"),
    ("FCR is not restored", VEC, "    wur.fcr a7\n", "", "contract"),
    ("the vector registers are not loaded", VEC, "    ee.vld.128.ip q\\n, a6, 16\n", "    addi    a6, a6, 16\n", "contract"),
    ("an interrupt turns the task's coprocessors off", VEC, "    l32i    a0, a3, DSCHED_XT_F_CPENABLE\n    wsr.cpenable a0\n", "", "bringup"),
    ("the FPU is on from its first use, not zeroed", VEC, "    wfr     f\\n, a2\n    .endr\n    wur.fcr a2", "    nop\n    .endr\n    wur.fcr a2", "bringup"),
    ("alloca is fatal", VEC, "    beqi    a0, 5, alloca\n    addi", "    addi", "bringup"),
    ("alloca brings the wrong window back", VEC, "    bbsi    a8, 30, 2f\n", "    bbci    a8, 30, 2f\n", "bringup"),
    ("the watched zone stays the previous task's", VEC, "    wsr.dbreaka0 a4\n", "", "contract"),
    ("a store in the watched zone is fatal", VEC, "    bnez    a0, level6\n    j       overflow\n", "    j       level6\n", "clauses"),
    ("a frame is saved below the limit", VEC, "    bltu    a3, a2, overflow\n    s32i    a1", "    s32i    a1", "clauses"),
    ("the lost task is not reported", VEC, "    movi    a4, dsched_stack_fault\n    callx4  a4\n", "", "clauses"),
    ("the watchpoint is never armed", VEC, "    wsr.dbreakc0 a4\n", "", "clauses"),
    ("a switch asked while masked is dropped", PORT, "    if (cpu->first == 0u) {\n        __asm__",
     "    if (cpu->first == 0u && (s & 15u) != 0u) {\n    } else if (cpu->first == 0u) {\n        __asm__", "contract"),
    ("handlers do not say they are handlers", VEC, "    slli    \\at, \\at, 18\n    addi    \\at, \\at, \\level\n",
     "    slli    \\at, \\at, 18\n    addi    \\at, \\at, \\level + 32\n", "contract"),
    ("the wait sleeps with everything masked", PORT, "waiti 0", "waiti 3", "contract"),
    ("a new task starts with interrupts masked", PORT, "#define PS_TASK 0x40030u", "#define PS_TASK 0x40033u", "contract"),
    ("a task that returns does not exit", VEC, "    callx4  a2\n    movi    a4, dsched_task_exit\n    callx4  a4\n", "    callx4  a2\n1:  j       1b\n", "clauses"),
    ("atomics without their bus setting", PORT, "    WSR(atomctl, 0x15u);\n", "", "bringup"),
    ("the clock keeps 32 bits", CHIP, "return (((uint64_t)hi << 32) | lo) >> 4;", "(void)hi; return (uint64_t)lo >> 4;", "contract"),
    ("the alarm keeps 32 bits", CHIP, "    R(TARGET_HI(core)) = (uint32_t)(ticks >> 32);\n", "    R(TARGET_HI(core)) = 0u;\n", "contract"),
    ("the timer handler does not disarm", CHIP, "    g_deadline[c] = UINT64_MAX;\n    alarm_set(c, UINT64_MAX);\n    dsched_on_timer", "    dsched_on_timer", "contract"),
    ("both cores use core 0's alarm", CHIP, "    alarm_set(c, deadline_us);\n    BARRIER", "    alarm_set(0u, deadline_us);\n    BARRIER", "contract"),
    ("a directed interrupt goes to its sender", CHIP, "    R(FROM_CPU(core)) = 1u;\n", "    R(FROM_CPU(1u - core)) = 1u;\n", "bringup"),
    ("a directed interrupt is cleared after its handler", CHIP,
     "    R(FROM_CPU(c)) = 0u;\n    (void)R(FROM_CPU(c));\n    BARRIER();\n    dsched_on_ipi();\n",
     "    dsched_on_ipi();\n    R(FROM_CPU(c)) = 0u;\n    (void)R(FROM_CPU(c));\n", "contract"),
    ("the lock does not exclude", LOCK,
     "    while (atomic_load_explicit(&g_lock.serving, memory_order_acquire) != ticket) {\n        atomic_signal_fence(memory_order_seq_cst);\n    }",
     "    (void)ticket;", "contract"),
]


# The conformance suite has limits in milliseconds, which a loaded PC breaks: a fault is never judged on them.
DEFINES = ["IMAGE_ON_QEMU", "IMAGE_FAULTS_ONLY"]


def run_one(tools, edit, image, timeout):
    idf, tc, qemu = tools
    out = Path(tempfile.mkdtemp(prefix="xtmut-", dir=os.environ.get("TMPDIR")))
    replace = {}
    if edit is not None:
        name, path, old, new = edit[:4]
        text = (rq.ROOT / path).read_text()
        if text.count(old) != 1:
            raise SystemExit("edit %r matches %d times" % (name, text.count(old)))
        replace[path] = out / Path(path).name
        replace[path].write_text(text.replace(old, new))
    if _esp_image.build(idf, out, tc, image, defines=DEFINES, replace=replace) != 0:
        raise SystemExit("the image does not build: %r" % (edit and edit[0],))
    return rq.run(qemu, out / "image.elf", image, timeout)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--timeout", type=int, default=75)
    a = ap.parse_args()
    if a.list:
        for i, m in enumerate(M, 1):
            print(i, m[0], "(%s)" % m[4])
        return 0
    only = {int(x) for x in a.only.split(",") if x}
    tools = rq.tools()
    for image in ("bringup", "contract", "clauses"):
        rc, out = run_one(tools, None, image, a.timeout)
        if rc != 0:
            print("the unmutated %s image fails:\n%s" % (image, out))
            return 1
    missed = ran = 0
    for i, m in enumerate(M, 1):
        if only and i not in only:
            continue
        ran += 1
        rc, out = run_one(tools, m, m[4], a.timeout)
        why = [line for line in out.splitlines() if "FAIL" in line or "REPORT" in line or line.startswith("panic")][:1]
        print("%2d %s  %s  <- %s" % (i, "ok  " if rc != 0 else "MISS", m[0], why[0].strip() if why else "rc=%d" % rc),
              flush=True)
        missed += rc == 0
    print("%d of %d faults missed" % (missed, ran))
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
