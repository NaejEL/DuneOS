#!/usr/bin/env python3
"""Seeded faults of arch/rp2350/sched/dsched_rp2350.c: each must make test_dsched_rp2350 fail.

    python3 mutants.py        (from tests/host)
"""
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
SCHED = os.path.join(ROOT, "arch", "rp2350", "sched")
SRC = os.path.join(SCHED, "dsched_rp2350.c")
HDR = os.path.join(SCHED, "rp2350_sio.h")
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.environ.get("TMPDIR", "/tmp"), "rp2350-chip-mutants")

M = [
    ("the compare register is written high half first",
     "    RP2350_SIO(SIO_MTIMECMP) = 0xFFFFFFFFu;\n    RP2350_SIO(SIO_MTIMECMPH) = (uint32_t)(value >> 32);\n    RP2350_SIO(SIO_MTIMECMP) = (uint32_t)value;",
     "    RP2350_SIO(SIO_MTIMECMPH) = (uint32_t)(value >> 32);\n    RP2350_SIO(SIO_MTIMECMP) = (uint32_t)value;"),
    ("the compare register is written low half only",
     "    RP2350_SIO(SIO_MTIMECMPH) = (uint32_t)(value >> 32);\n    RP2350_SIO(SIO_MTIMECMP) = (uint32_t)value;",
     "    RP2350_SIO(SIO_MTIMECMP) = (uint32_t)value;\n    RP2350_SIO(SIO_MTIMECMPH) = (uint32_t)(value >> 32);"),
    ("the clock is read low half first and not repeated",
     "    uint32_t hi = RP2350_SIO(SIO_MTIMEH);\n    for (;;) {\n        uint32_t lo = RP2350_SIO(SIO_MTIME);\n        uint32_t hi2 = RP2350_SIO(SIO_MTIMEH);\n        if (hi2 == hi) {\n            return ((uint64_t)hi << 32) | lo;\n        }\n        hi = hi2;\n    }",
     "    uint32_t lo = RP2350_SIO(SIO_MTIME);\n    uint32_t hi = RP2350_SIO(SIO_MTIMEH);\n    return ((uint64_t)hi << 32) | lo;"),
    ("the timer handler does not disarm before the call",
     "    g_deadline[c] = UINT64_MAX;\n    cmp_write(UINT64_MAX);\n", "    g_deadline[c] = UINT64_MAX;\n"),
    ("the timer handler calls the core with nothing due",
     "    if (deadline == UINT64_MAX || dsched_port_now_us() < deadline) {\n        return;\n    }", "    if (deadline == UINT64_MAX) {\n        return;\n    }"),
    ("the doorbell flags are cleared after the handler",
     "    uint32_t flags = RP2350_SIO(SIO_DOORBELL_IN_CLR);\n    RP2350_SIO(SIO_DOORBELL_IN_CLR) = flags;\n    RP2350_SIO_FENCE();\n    dsched_irq_t s = dsched_port_irq_off();\n    dsched_on_ipi();\n    dsched_port_irq_restore(s);",
     "    uint32_t flags = RP2350_SIO(SIO_DOORBELL_IN_CLR);\n    dsched_irq_t s = dsched_port_irq_off();\n    dsched_on_ipi();\n    dsched_port_irq_restore(s);\n    RP2350_SIO(SIO_DOORBELL_IN_CLR) = flags;"),
    ("a ring to the other core is written to its own flags",
     "        RP2350_SIO(SIO_DOORBELL_OUT_SET) = 1u;", "        RP2350_SIO(SIO_DOORBELL_IN_SET) = 1u;"),
    ("a wrong echo of the ROM is taken as right",
     "        if (reply == cmd) {\n            i++;", "        if (1) {\n            i++;"),
    ("core 1 start waits for ever",
     "        if (dsched_port_now_us() > end) {\n            return -1;\n        }", ""),
    # The faults the reviewer of the port found the model did not see (REVIEW-PORT-2): the registers' numbers, the
    # events a sleeping core needs, the fences, the masking.
    ("no event before a command 0: a core asleep in WFE does not wake",
     "            dsched_arch_send_event();\n        }\n        if (fifo_wait(SIO_FIFO_RDY)", "        }\n        if (fifo_wait(SIO_FIFO_RDY)"),
    ("no event at all", "        dsched_arch_send_event();\n        if (fifo_wait(SIO_FIFO_VLD)", "        if (fifo_wait(SIO_FIFO_VLD)"),
    ("the clock is never enabled", "| SIO_MTIME_CTRL_EN);", "| 0u);"),
    ("the compare register is not disarmed when a core starts",
     "    cmp_write(UINT64_MAX);\n    dsched_arch_irq_enable(RP2350_IRQ_SIO_MTIMECMP);", "    dsched_arch_irq_enable(RP2350_IRQ_SIO_MTIMECMP);"),
    ("the timer's interrupt number is 30", "RP2350_IRQ_SIO_MTIMECMP 29u", "RP2350_IRQ_SIO_MTIMECMP 30u", HDR),
    ("the doorbell's interrupt number is 28", "RP2350_IRQ_SIO_BELL     26u", "RP2350_IRQ_SIO_BELL     28u", HDR),
    ("the flags are cleared at the wrong offset", "SIO_DOORBELL_IN_CLR  0x18Cu", "SIO_DOORBELL_IN_CLR  0x184u", HDR),
    ("the high compare register is at the wrong offset", "SIO_MTIMECMPH      0x1BCu", "SIO_MTIMECMPH      0x1C0u", HDR),
    ("no fence before a ring", "    RP2350_SIO_FENCE();\n    if (core ==", "    if (core =="),
    ("no fence between the flag clear and the core", "    RP2350_SIO(SIO_DOORBELL_IN_CLR) = flags;\n    RP2350_SIO_FENCE();", "    RP2350_SIO(SIO_DOORBELL_IN_CLR) = flags;"),
    ("the compare register is written with interrupts unmasked",
     "    dsched_irq_t s = dsched_port_irq_off();\n    g_deadline[dsched_port_core_id()] = deadline_us;\n    cmp_write(deadline_us);\n    dsched_port_irq_restore(s);",
     "    g_deadline[dsched_port_core_id()] = deadline_us;\n    cmp_write(deadline_us);"),
]


def main():
    os.makedirs(OUT, exist_ok=True)
    missed = 0
    for n, (name, old, new, *where) in enumerate(M, 1):
        target = where[0] if where else SRC
        text = open(target).read()
        if text.count(old) != 1:
            print("%2d  BAD EDIT %s (%d matches)" % (n, name, text.count(old)))
            return 2
        mutated = os.path.join(OUT, "dsched_rp2350.c")
        open(mutated, "w").write(open(SRC).read())
        open(os.path.join(OUT, "rp2350_sio.h"), "w").write(open(HDR).read())
        if target == HDR:
            open(os.path.join(OUT, "rp2350_sio.h"), "w").write(text.replace(old, new))
        else:
            open(mutated, "w").write(text.replace(old, new))
        exe = os.path.join(OUT, "t")
        cmd = ["gcc", "-std=c17", "-O1", "-g", "-w", "-D_POSIX_C_SOURCE=200809L", "-include", os.path.join(HERE, "rp2350_fake.h"),
               "-I" + HERE, "-I" + os.path.join(ROOT, "lib", "sched", "include"), "-I" + os.path.join(ROOT, "arch", "rp2350", "sched"),
               os.path.join(HERE, "test_dsched_rp2350.c"), mutated, "-o", exe]
        subprocess.run(cmd, check=True)
        try:
            r = subprocess.run([exe], capture_output=True, timeout=20)
            caught = r.returncode != 0
        except subprocess.TimeoutExpired:
            caught = True
        print("%2d  %s  %s" % (n, "ok  " if caught else "MISS", name))
        missed += not caught
    print("%d of %d faults missed" % (missed, len(M)))
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
