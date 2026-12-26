#!/usr/bin/env python3
"""Seeded faults of the RISC-V port, its QEMU machine and the lock: each is one edit of a copy of the sources, built and
run on QEMU, and is caught when the run fails or times out. The unmutated images run first and must pass.

    python3 riscv_mutants.py [--only N[,N]] [--list]

What dsched_rp2350_riscv.c does (Xh3irq, PMPCFGM0) is not reached here: QEMU has neither.
"""
import argparse
import os
import shutil
import sys
import tempfile

import run_qemu as rq

PORT = os.path.join(rq.SCHED, "dsched_port_riscv.c")
TRAP = os.path.join(rq.SCHED, "dsched_trap_riscv.S")
ARCH = os.path.join(rq.SCHED, "include", "duneos", "dsched_port_arch.h")
VIRT = os.path.join(rq.HERE, "virt.c")

# (name, file, old, new, cores, image kind)
M = [
    ("s7 is not restored", TRAP, "    lw      s7, DSCHED_RV_F_S0+28(s1)\n", "", 2, "contract"),
    ("t5 is not restored", TRAP, "    lw      t5, DSCHED_RV_F_T5(sp)\n", "", 2, "contract"),
    ("the stack zone stays the previous task's", TRAP, "    csrw    pmpaddr0, t1\n", "", 1, "contract"),
    ("a switch asked while masked is dropped", PORT, "    if (cpu->first == 0u) {\n        dsched_riscv_pend_switch();",
     "    if (cpu->first == 0u) {\n        if (s != 0u) dsched_riscv_pend_switch();", 2, "contract"),
    ("handlers do not say they are handlers", TRAP, "1:  csrw    mscratch, zero\n", "1:  csrw    mscratch, s0\n", 1, "contract"),
    ("the timer handler does not disarm", VIRT, "    g_deadline[c] = UINT64_MAX;\n    cmp_write(c, UINT64_MAX);\n", "", 2, "contract"),
    ("a directed interrupt is cleared after its handler", VIRT,
     "    R(MSIP(dsched_port_core_id())) = 0u;\n    __atomic_thread_fence(__ATOMIC_SEQ_CST);\n    dsched_on_ipi();\n",
     "    dsched_on_ipi();\n    R(MSIP(dsched_port_core_id())) = 0u;\n", 2, "contract"),
    ("the lock does not exclude", rq.LOCK,
     "    while (atomic_load_explicit(&g_lock.serving, memory_order_acquire) != ticket) {\n        atomic_signal_fence(memory_order_seq_cst);\n    }",
     "    (void)ticket;", 2, "contract"),
    ("the wait for interrupt unmasks, then sleeps", PORT, '"fence\\n\\twfi"', '"csrsi mstatus, 8\\n\\twfi\\n\\tcsrci mstatus, 8"', 2, "contract"),
    ("a write into the stack zone is fatal", TRAP, "    bltu    t0, t1, overflow\n1:  lw", "1:  lw", 2, "stackfault"),
    ("a frame is saved below the limit", TRAP, "    addi    t0, t0, -DSCHED_RV_FRAME\n    bltu    t0, t1, overflow\n",
     "    addi    t0, t0, -DSCHED_RV_FRAME\n", 2, "stackfault"),
    ("the lost task keeps its frame", TRAP, "    call    dsched_stack_fault\n    li      a0, 0\n",
     "    csrr    a0, mepc\n", 2, "stackfault"),
]


def run_one(edit, cores, kind, timeout):
    scratch = tempfile.mkdtemp(prefix="rvmut-", dir=os.environ.get("TMPDIR"))
    os.makedirs(os.path.join(scratch, "duneos"))
    shutil.copy(ARCH, os.path.join(scratch, "duneos"))
    copies = {src: os.path.join(scratch, os.path.basename(src)) for src in (PORT, TRAP, VIRT, rq.LOCK)}
    for src, dst in copies.items():
        shutil.copy(src, dst)
    if edit is not None:
        name, path, old, new = edit[:4]
        text = open(copies[path]).read()
        if text.count(old) != 1:
            raise SystemExit("edit %r matches %d times" % (name, text.count(old)))
        open(copies[path], "w").write(text.replace(old, new))
    elf = os.path.join(scratch, "image.elf")
    rq.build(kind, cores, elf, [], srcs=[copies.get(s, s) for s in rq.sources(kind)], extra_inc=[scratch])
    return rq.run(cores, elf, timeout)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--timeout", type=int, default=120)
    a = ap.parse_args()
    if a.list:
        for i, m in enumerate(M, 1):
            print(i, m[0], "(%d core(s), %s)" % m[4:])
        return 0
    only = {int(x) for x in a.only.split(",") if x}
    for kind in ("contract", "stackfault"):
        rc, out = run_one(None, 2, kind, a.timeout)
        if rc != 0:
            print("the unmutated %s image fails:\n%s" % (kind, out))
            return 1
    missed = ran = 0
    for i, m in enumerate(M, 1):
        if only and i not in only:
            continue
        ran += 1
        rc, out = run_one(m, m[4], m[5], a.timeout)
        tail = [l for l in out.splitlines() if "FA" in l or "PANIC" in l or "timeout" in l][:1]
        print("%2d %s  %s  <- %s" % (i, "ok  " if rc != 0 else "MISS", m[0], tail[0] if tail else "rc=%d" % rc), flush=True)
        missed += rc == 0
    print("%d of %d faults missed" % (missed, ran))
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
