#!/usr/bin/env python3
"""SCHED-01 S4, AC21-AC23: measured sizes against the design, and the one-core object check.

    python3 figures.py [--out project/sched-figures.md] [--lock-section FILE]

Compiles lib/sched for ESP32-S3 (xtensa), RV32IMAC (riscv32-esp-elf-gcc) and Cortex-M33 (clang) at -Os,
with 1 and 2 cores, reads object sizes with the target's own `size`/`nm`, and writes the figures page.
A missing compiler is an error that names it. Nothing is linked: the port functions stay undefined.
"""
import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
LIB = os.path.join(ROOT, "lib/sched")
FILES = ["dsched.c", "dsched_timer.c", "dsched_class.c", "dsched_sync.c", "dsched_service.c"]
ESP = os.path.expanduser("~/.espressif/tools")


def tool(pattern):
    """The prefix (path up to and including the dash) of the newest toolchain whose gcc matches `pattern`+gcc."""
    hits = sorted(glob.glob(os.path.join(ESP, pattern + "gcc")))
    return hits[-1][:-3] if hits else None


XT = tool("xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-")
RV = tool("riscv32-esp-elf/*/riscv32-esp-elf/bin/riscv32-esp-elf-")

# name, [compile command prefix], size tool, nm tool, objdump tool, target name for the page
TARGETS = [
    ("xtensa", "ESP32-S3 (Xtensa LX7)", lambda: [XT + "gcc", "-mlongcalls"], lambda: XT + "size", lambda: XT + "nm", lambda: XT + "objdump",
     "xtensa-esp32s3-elf-gcc (ESP-IDF toolchain)"),
    ("riscv", "RV32IMAC", lambda: [RV + "gcc", "-march=rv32imac_zicsr", "-mabi=ilp32"], lambda: RV + "size", lambda: RV + "nm", lambda: RV + "objdump",
     "riscv32-esp-elf-gcc (ESP-IDF toolchain)"),
    ("cortexm33", "Cortex-M33", lambda: ["clang", "--target=thumbv8m.main-none-eabi", "-mcpu=cortex-m33", "-mthumb"], lambda: "llvm-size",
     lambda: "llvm-nm", lambda: "llvm-objdump", "clang (Cortex-M33, thumbv8m.main)"),
]

DESIGN = {"task": 112, "sem": 16, "mutex": 20, "queue": 28, "timer": 32}


def need(path, what):
    if path is None or not os.path.exists(path + "gcc"):
        raise SystemExit("error: %s not found (needed for the figures)" % what)


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode != 0:
        raise SystemExit("error: %s failed:\n%s" % (" ".join(cmd[:3]), r.stdout[-2000:]))
    return r.stdout


def compile_obj(cc, src, out, cores):
    cmd = cc + ["-Os", "-std=c17", "-ffunction-sections", "-fdata-sections", "-DFIG_CORES=%d" % cores,
                "-I" + os.path.join(LIB, "include"), "-I" + LIB, "-I" + os.path.join(HERE, "include"), "-c", src, "-o", out]
    run(cmd)


def sizes(size_tool, objs):
    """text (code + read-only data) and bss+data of each object, from the target's size tool (berkeley format)."""
    tot = {"text": 0, "data": 0, "bss": 0}
    per = {}
    for o in objs:
        out = run([size_tool, o]).strip().splitlines()[-1].split()
        text, data, bss = int(out[0]), int(out[1]), int(out[2])
        per[os.path.basename(o)] = text
        tot["text"] += text
        tot["data"] += data
        tot["bss"] += bss
    return tot, per


def probe(cc, nm, tmp, cores, tag):
    out = os.path.join(tmp, "probe_%s_%d.o" % (tag, cores))
    compile_obj(cc, os.path.join(HERE, "probe.c"), out, cores)
    res = {}
    for line in run([nm, "-S", out]).splitlines():
        m = re.match(r"\s*[0-9a-fA-F]+\s+([0-9a-fA-F]+)\s+\w\s+probe_(\w+)", line)
        if m:
            res[m.group(2)] = int(m.group(1), 16)
    return res


FORBIDDEN_SYMS = ["dsched_port_lock", "dsched_port_unlock", "dsched_port_ipi", "dsched_port_core_id"]
STEAL_SYMS = ["dsched_place_steal_locked", "dsched_place_stealable_locked"]
ATOMIC = re.compile(r"\b(ldrex\w*|strex\w*|ldaex\w*|stlex\w*|ldrexb|strexb|amo\w+\.w|lr\.w|sc\.w|s32c1i|l32ai|s32ri|l32ex|s32ex|getex|clrex)\b")


def one_core_check(tag, cc, nm, objdump, tmp, objs1):
    """AC23: no reference to the lock, IPI or core id, no atomic instruction, no steal function."""
    problems = []
    for o in objs1:
        undef = run([nm, "-u", o]) if True else ""
        defined = run([nm, "--defined-only", o])
        for s in FORBIDDEN_SYMS:
            if re.search(r"\b%s\b" % s, undef):
                problems.append("%s references %s" % (os.path.basename(o), s))
        for s in STEAL_SYMS:
            if re.search(r"\b%s\b" % s, defined):
                problems.append("%s defines %s" % (os.path.basename(o), s))
        dis = run([objdump, "-d", o])
        m = ATOMIC.search(dis)
        if m:
            problems.append("%s contains the atomic instruction %s" % (os.path.basename(o), m.group(1)))
    return problems


MEM_RE = re.compile(r"\(%[a-z0-9]+(?:,%[a-z0-9]+(?:,\d)?)?\)|\b0x[0-9a-f]+\(%rip\)|\b\w+\(%rip\)")


PORT_FUNCS = {"dsched_port_now_us", "dsched_port_lock", "dsched_port_unlock", "dsched_port_irq_off", "dsched_port_irq_restore",
              "dsched_port_ipi", "dsched_port_core_id", "dsched_port_timer_arm", "dsched_port_in_irq", "dsched_port_request_switch"}


def classify(line):
    """'load', 'store' or None for one AT&T-syntax x86-64 instruction of the profiled host build."""
    m = re.match(r"\s*[0-9a-f]+:\s+(?:[0-9a-f]{2} )+\s*(\S+)\s*(.*)", line)
    if not m:
        return None
    mn, ops = m.group(1), m.group(2).split("#")[0].strip()
    if mn.startswith(("lea", "nop", "jmp", "j", "call", "ret", "push", "pop", "endbr")):
        return None
    parts = re.split(r",(?![^()]*\))", ops)
    mem = [i for i, o in enumerate(parts) if MEM_RE.search(o) and "%rsp" not in o and "%rbp" not in o]
    if not mem:
        return None
    if mem[-1] == len(parts) - 1 and not mn.startswith(("cmp", "test")):
        return "store"
    return "load"


def lock_profile(tmp):
    """AC22: run the profiler (host build of the real core with 2 virtual cores), classify its instructions."""
    exe = os.path.join(tmp, "lockprof")
    host = os.path.join(ROOT, "tests/host")
    sched = os.path.join(host, "sched")
    cmd = ["gcc", "-std=c17", "-O1", "-g", "-D_POSIX_C_SOURCE=200809L", "-D_DEFAULT_SOURCE", "-DDSCHED_SIM_CORES=2",
           "-fdata-sections", "-no-pie", "-I" + os.path.join(LIB, "include"), "-I" + LIB, "-I" + os.path.join(sched, "sim"), "-I" + host,
           os.path.join(sched, "figures/lock_profile.c"), os.path.join(sched, "sim/sim.c")] + [os.path.join(LIB, f) for f in FILES] + [
           "-Wl,--wrap=dsched_on_timer,--wrap=dsched_on_ipi,--wrap=dsched_switch", "-o", exe]
    run(cmd)
    dis = run(["objdump", "-d", exe])
    syms = []
    for line in run(["nm", "-n", "--defined-only", exe]).splitlines():
        f = line.split()
        if len(f) == 3 and f[1] in "tT":
            syms.append((int(f[0], 16), f[2]))
    import bisect
    starts = [a for a, _ in syms]

    def owner(addr):
        i = bisect.bisect_right(starts, addr) - 1
        return syms[i][1] if i >= 0 else "?"
    kind = {}
    for line in dis.splitlines():
        m = re.match(r"\s*([0-9a-f]+):", line)
        if m:
            kind[int(m.group(1), 16)] = classify(line)
    ratio = static_ratio(tmp)
    rows = []
    seen_labels = set()
    for mode in PROFILE_MODES:
        out = run([exe, mode])
        sec = {}
        for line in out.splitlines():
            if line.startswith("SECTION "):
                name, ins, nodes, count, total = [x.strip() for x in line[8:].split("|")]
                sec[name] = [int(ins), int(nodes), int(count), 0, 0, 0, int(total)]
            elif line.startswith("RIPS "):
                name, rest = line[5:].split("|", 1)
                name = name.strip()
                for tok in rest.split():
                    a, n = tok.split(":")
                    k = kind.get(int(a, 16))
                    nm_ = owner(int(a, 16))
                    if not (nm_.startswith(("dsched_port_", "sim_", "tracef", "guard", "holds_lock", "me", "park", "run_", "swap")) or nm_ in PORT_FUNCS):
                        sec[name][5] += int(n)
                    if k == "load":
                        sec[name][3] += int(n)
                    elif k == "store":
                        sec[name][4] += int(n)
        for name, v in sec.items():
            seen_labels.add((name, v[2]))
            if v[0] > 1 and not name.startswith("("):
                rows.append((name, v))
    check_coverage(seen_labels)
    return rows, ratio


def static_ratio(tmp):
    """Xtensa -Os instructions per host -O1 instruction over the five core files (static counts of the objects)."""
    def count(cc, od, tag):
        n = 0
        for f in FILES:
            o = os.path.join(tmp, "r_%s_%s.o" % (tag, f))
            run(cc + ["-c", os.path.join(LIB, f), "-o", o, "-I" + os.path.join(LIB, "include"), "-I" + LIB,
                      "-I" + os.path.join(HERE, "include"), "-std=c17", "-DFIG_CORES=2"])
            n += sum(1 for l in run([od, "-d", o]).splitlines() if re.match(r"\s*[0-9a-f]+:\s", l))
        return n
    xt = count([XT + "gcc", "-Os", "-mlongcalls"], XT + "objdump", "x")
    hs = count(["gcc", "-O1", "-D_DEFAULT_SOURCE"], "objdump", "h")
    return xt / hs


HOLD_LIMIT_CYCLES = 2400
PROFILE_MODES = ["base", "chain:1", "chain:2", "chain:4", "chain:8", "chain:16", "evdeinit", "mutex", "queue", "demoted", "reap"]
COVERAGE = os.path.join(HERE, "calls.txt")


def coverage_rows():
    """calls.txt: `function | measured | label`, `function | unlocked | label` (the profile must show the label with no
    section) or `function | exempt | reason` (called once before the system runs, or only stores into the caller's object)."""
    rows = []
    with open(COVERAGE) as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                parts = [x.strip() for x in line.split("|")]
                rows.append((parts[0], parts[1], parts[2]))
    return rows


def check_coverage(seen):
    """Every call that calls.txt names as measured must have produced a locked section in the profile, every one it
    names as unlocked must have been run and held no section; a missing label fails the run."""
    labels = {n: c for n, c in seen}
    bad = []
    for fn, kind, label in coverage_rows():
        if kind == "exempt":
            continue
        if label not in labels:
            bad.append("%s: label '%s' was not run by the profile" % (fn, label))
        elif kind == "measured" and labels[label] == 0:
            bad.append("%s: label '%s' ran and held no lock" % (fn, label))
        elif kind == "unlocked" and labels[label] != 0:
            bad.append("%s: label '%s' is listed as unlocked and held the lock" % (fn, label))
    if bad:
        raise SystemExit("error: the lock profile does not measure what calls.txt says:\n  " + "\n  ".join(bad))


def lock_profile_md(tmp):
    rows, ratio = lock_profile(tmp)
    return lock_md(rows, ratio)


def lock_md(rows, ratio):
    md = ["## Longest locked section per call (AC22)\n",
          "Measured by running the real core in the simulator (2 virtual cores) with 32 ready tasks, 32 timers and 32 waiters, "
          "single-stepping the host process while the running activity holds the scheduler lock (`tests/host/sched/figures/lock_profile.c`). "
          "A node visit is a touch of a task block or object that follows a touch of another one (a page each in the profiler): a node walked twice counts twice. Loads and stores are classified from the "
          "disassembly of the host build (x86-64, `-O1`, stack traffic excluded). The cycle column is an ESTIMATE, not a measurement: "
          "the instructions executed inside the core's own functions (the simulator's port functions are excluded), scaled by the static ratio of Xtensa -Os to host -O1 instructions over the five files (%.2f), plus one extra cycle per load, at one cycle per instruction, with no cache or flash wait states; "
          "it is a guide to the order of magnitude and can be 50 %% off in either direction. The design's figure is 620 cycles.\n" % ratio,
          "| Call | Instructions | Of them in the core itself | Node visits | Loads | Stores | Estimated Xtensa cycles (core only) | Sections seen |",
          "|---|---|---|---|---|---|---|---|"]
    worst = 0
    nodes_ok = True
    over = []
    for name, (ins, nodes, count, ld, st, core, total) in rows:
        est = int(core * ratio) + int(ld * core / max(ins, 1) * ratio)
        worst = max(worst, est)
        if est > HOLD_LIMIT_CYCLES:
            nodes_ok = False
            over.append("%s (%d)" % (name, est))
        md.append("| %s | %d | %d | %d | %d | %d | %d | %d |" % (name, ins, core, nodes, ld, st, est, count))
    md.append("")
    for name, (ins, nodes, count, ld, st, core, total) in rows:
        if name.startswith(("evgrp_set", "evgrp_deinit")):
            md.append("`%s` takes the lock %d times, and keeps its own core's interrupts off through all of them: about %d instructions in all "
                      "(about %d estimated Xtensa cycles at the ratio above, %d us at 240 MHz), against %d for its longest hold.\n"
                      % (name, count, total, int(total * ratio), int(total * ratio) // 240, ins))
    md.append("The instruction column includes the simulator's port functions (lock, trace, interrupt mask); the core column leaves them out. "
              "The build has no DSCHED_CHECKS. The interrupt-handler rows are the timer-expiry or timeout work of the same call; "
              "a row labelled twice is the same measurement from the task side and from the handler side. Read the figures as an upper "
              "bound on the core's own work, not as a promise about a port.\n")
    md.append("Worst single hold: about %d estimated cycles (design: 620; limit %d, 10 us at 240 MHz). Rows over the limit: %s.\n" % (worst, HOLD_LIMIT_CYCLES, "none" if nodes_ok else ", ".join(over)))
    return "\n".join(md), nodes_ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "project/sched-figures.md"))
    a = ap.parse_args()
    for label, path in (("xtensa-esp32s3-elf-gcc", XT), ("riscv32-esp-elf-gcc", RV)):
        need(path, label)
    if subprocess.run(["clang", "--version"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
        raise SystemExit("error: clang not found (needed for the Cortex-M33 figures)")
    for t in ("llvm-size", "llvm-nm", "llvm-objdump"):
        if subprocess.run([t, "--version"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
            raise SystemExit("error: %s not found (needed for the Cortex-M33 figures)" % t)

    rows = []
    code = {}
    objs_by = {}
    obj_sizes = {}
    problems = []
    with tempfile.TemporaryDirectory(prefix="dsched-fig-") as tmp:
        for tag, name, cc, size, nm, od, tool_name in TARGETS:
            for cores in (1, 2):
                objs = []
                for f in FILES:
                    o = os.path.join(tmp, "%s_%d_%s.o" % (tag, cores, f))
                    compile_obj(cc(), os.path.join(LIB, f), o, cores)
                    objs.append(o)
                tot, per = sizes(size(), objs)
                code[(tag, cores)] = tot
                obj_sizes[(tag, cores)] = per
                objs_by[(tag, cores)] = objs
                obj_sizes[(tag, cores, "probe")] = probe(cc(), nm(), tmp, cores, tag)
            problems += ["%s: %s" % (name, p) for p in one_core_check(tag, cc(), nm(), od(), tmp, objs_by[(tag, 1)])]

    md = []
    md.append("# Scheduler core figures\n")
    md.append("Produced by `make -C tests/host sched-figures` (`tests/host/sched/figures/figures.py`); do not edit by hand. "
              "Compilers: " + "; ".join(t[6] for t in TARGETS) + ". Flags `-Os -ffunction-sections`, nothing linked.\n")
    md.append("## Object sizes (32-bit targets, bytes)\n")
    md.append("| Figure | Design | Xtensa | RV32IMAC | Cortex-M33 | Note |")
    md.append("|---|---|---|---|---|---|")
    for key, label in (("task", "Task block"), ("sem", "Semaphore"), ("mutex", "Mutex"), ("queue", "Queue"), ("timer", "Timer")):
        v = [obj_sizes[(t[0], 2, "probe")][key] for t in TARGETS]
        d = DESIGN[key]
        note = "pinned by `_Static_assert` (<= design)" if all(x <= d for x in v) else "OVER the design: explain"
        md.append("| %s | %d | %d | %d | %d | %s |" % (label, d, v[0], v[1], v[2], note))
    v = [obj_sizes[(t[0], 2, "probe")]["evgrp"] for t in TARGETS]
    md.append("| Event group | no estimate | %d | %d | %d | measured |" % tuple(v))
    for cores in (1, 2):
        v = [obj_sizes[(t[0], cores, "probe")]["core"] for t in TARGETS]
        md.append("| Record of one core with its idle task block, %d core%s | about 300 (study) | %d | %d | %d | the idle task block is the 112-byte task block, stack excluded |"
                  % (cores, "s" if cores > 1 else "", v[0], v[1], v[2]))
    md.append("")
    md.append("## Code at -Os (text + read-only data, the five files)\n")
    md.append("| Cores | Design | Xtensa | RV32IMAC | Cortex-M33 |")
    md.append("|---|---|---|---|---|")
    for cores in (1, 2):
        v = [code[(t[0], cores)]["text"] for t in TARGETS]
        md.append("| %d | 7000-10000 | %d | %d | %d |" % (cores, v[0], v[1], v[2]))
    md.append("")
    md.append("Per file, 2 cores:\n")
    md.append("| File | Xtensa | RV32IMAC | Cortex-M33 |")
    md.append("|---|---|---|---|")
    for f in FILES:
        v = []
        for t in TARGETS:
            per = obj_sizes[(t[0], 2)]
            v.append(next(sz for k, sz in per.items() if k.endswith("_" + f + ".o")))
        md.append("| %s | %d | %d | %d |" % (f, v[0], v[1], v[2]))
    md.append("")
    md.append("Static data of the core (bss + data, 2 cores): " +
              ", ".join("%s %d B" % (t[1], code[(t[0], 2)]["bss"] + code[(t[0], 2)]["data"]) for t in TARGETS) + ".\n")
    over = []
    for t in TARGETS:
        for cores in (1, 2):
            if code[(t[0], cores)]["text"] > 10000 * 1.25:
                over.append("%s with %d core(s): %d B, more than 25 %% above the 10 KB upper estimate" % (t[1], cores, code[(t[0], cores)]["text"]))
    md.append("## One core (AC23)\n")
    if problems:
        md.append("**FAILED**:\n")
        for p in problems:
            md.append("- " + p)
    else:
        md.append("With `DSCHED_NUM_CORES=1` the objects of all three instruction sets contain no reference to `dsched_port_lock`, "
                  "`dsched_port_unlock`, `dsched_port_ipi` or `dsched_port_core_id`, no atomic instruction (`ldrex`/`strex`, `amo*`/`lr.w`/`sc.w`, "
                  "`s32c1i`/`l32ai`/`s32ri`) and define no steal function.\n")
    smaller = []
    for t in TARGETS:
        c1 = code[(t[0], 1)]["text"]
        c2 = code[(t[0], 2)]["text"]
        r1 = obj_sizes[(t[0], 1, "probe")]["core"]
        r2 = obj_sizes[(t[0], 2, "probe")]["core"]
        smaller.append((t[1], c1, c2, r1, r2))
        if not (c1 < c2 and r1 * 1 < r2 * 2):
            problems.append("%s: one core is not smaller than two (code %d vs %d, records %d vs %d)" % (t[1], c1, c2, r1, 2 * r2))
    md.append("| Target | Code, 1 core | Code, 2 cores | Core record x cores, 1 | Core record x cores, 2 |")
    md.append("|---|---|---|---|---|")
    for n, c1, c2, r1, r2 in smaller:
        md.append("| %s | %d | %d | %d | %d |" % (n, c1, c2, r1, 2 * r2))
    md.append("")
    if over:
        md.append("## Rows more than 25 % over their estimate\n")
        for o in over:
            md.append("- " + o)
        md.append("")
    with tempfile.TemporaryDirectory(prefix="dsched-lp-") as tmp:
        text, nodes_ok = lock_profile_md(tmp)
    md.append(text)
    if not nodes_ok:
        problems.append("a single locked hold is over %d estimated cycles" % HOLD_LIMIT_CYCLES)
    open(a.out, "w").write("\n".join(md) + "\n")
    if problems:
        print("\n".join(problems), file=sys.stderr)
        return 1
    print("wrote", a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
