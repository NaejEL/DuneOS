#!/usr/bin/env python3
"""SPEC-SCHED-02 B2: build a test image for QEMU's Cortex-M33 machines and run it.

    python3 run_qemu.py contract an505|an521 [--src-root DIR] [--keep] [--timeout S] [--define NAME=VALUE]

`contract` is the port-contract suite (tests/host/sched/contract) over the Arm half of the port, with the stand-in
core; `conformance` is the unchanged OSAL conformance suite over the real scheduler core.
an505 has one core and a floating-point unit (hard float); an521 has two cores, and QEMU gives core 0 of it no
FPU, so it is built without (soft float).

The compiler and QEMU are the pinned xPack packages fetched by dbt into ~/.cache/duneos/tools; ARM_GCC_BIN and
QEMU_ARM override. What QEMU proves and does not is written in SPEC-SCHED-02: never read a time from it.
Exit status: the image's own (0 = every check passed), 124 on a timeout, 70 when a tool is missing.
"""
import argparse
import glob
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TOOLS = os.path.expanduser("~/.cache/duneos/tools")

MACHINES = {
    "an505": {"qemu": "mps2-an505", "cores": 1, "cpu": "cortex-m33", "arch": ["-mcpu=cortex-m33", "-mfloat-abi=hard", "-mfpu=fpv5-sp-d16"]},
    "an521": {"qemu": "mps2-an521", "cores": 2, "cpu": "cortex-m33", "arch": ["-mcpu=cortex-m33+nofp", "-mfloat-abi=soft"]},
}


def tool(env, pattern):
    if os.environ.get(env):
        return os.environ[env]
    hits = sorted(glob.glob(os.path.join(TOOLS, pattern)))
    return hits[-1] if hits else None


def sources(kind):
    arm = os.path.join(ROOT, "arch", "arm_cortex_m", "sched")
    chip = os.path.join(ROOT, "arch", "rp2350", "sched")
    contract = os.path.join(ROOT, "tests", "host", "sched", "contract")
    common = [os.path.join(arm, "dsched_port_armv8m.c"), os.path.join(chip, "dsched_ticket_lock.c"),
              os.path.join(HERE, "an5xx.c"), os.path.join(HERE, "startup.c"), os.path.join(HERE, "semihost.c")]
    if kind == "contract":
        return common + [os.path.join(HERE, "contract_qemu.c")] + [os.path.join(contract, f) for f in
                                                                    ("contract_core.c", "contract_suite.c", "contract_regs.c")]
    if kind in ("conformance", "stackfault"):
        host = os.path.join(ROOT, "tests", "host")
        core = [os.path.join(ROOT, "lib", "sched", f) for f in
                ("dsched.c", "dsched_timer.c", "dsched_class.c", "dsched_sync.c", "dsched_service.c")]
        main = "conformance_qemu.c" if kind == "conformance" else "stackfault_qemu.c"
        tail = [os.path.join(host, "osal_conformance_runner.c"), os.path.join(host, "osal_conformance_suite.c")] \
            if kind == "conformance" else [os.path.join(host, "osal_conformance_runner.c")]
        return common + core + [os.path.join(HERE, "conformance", main), os.path.join(HERE, "conformance", "libc_qemu.c"),
                                os.path.join(ROOT, "kernel", "duneos_kernel", "src", "osal_dsched.c")] + tail
    raise SystemExit("unknown image kind %s" % kind)


def build(kind, machine, out, defines, srcs=None, extra_inc=()):
    gcc = tool("ARM_GCC_BIN", "xpack-arm-none-eabi-gcc-*/bin/arm-none-eabi-gcc")
    if gcc is None:
        print("the pinned Arm GCC is not fetched (dbt fetches it into ~/.cache/duneos/tools)", file=sys.stderr)
        sys.exit(70)
    m = MACHINES[machine]
    inc = [os.path.join(ROOT, "lib", "sched", "include"), os.path.join(ROOT, "arch", "arm_cortex_m", "sched", "include"),
           os.path.join(ROOT, "arch", "arm_cortex_m", "sched"), os.path.join(HERE, "include"),
           os.path.join(ROOT, "tests", "host", "sched", "contract"), HERE]
    inc = list(extra_inc) + inc
    cmd = [gcc, "-mthumb"] + m["arch"] + ["-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-common",
                                          "-ffunction-sections", "-fdata-sections", "-DDSCHED_CHIP_CORES=%d" % m["cores"]]
    if kind in ("conformance", "stackfault"):
        inc += [os.path.join(ROOT, "kernel", "duneos_kernel", "include", "duneos", "backend", "dsched"),
                os.path.join(ROOT, "kernel", "duneos_kernel", "include"), os.path.join(ROOT, "tests", "host")]
    cmd += ["-D" + d for d in defines] + ["-I" + i for i in inc]
    cmd += srcs or sources(kind)
    cmd += ["-nostartfiles", "-specs=nosys.specs", "-Wl,--gc-sections", "-Wl,-T," + os.path.join(HERE, "m33.ld"), "-Wl,-Map," + out + ".map", "-Wl,--start-group", "-lc", "-lgcc", "-Wl,--end-group", "-o", out]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        print(r.stdout.decode(errors="replace"))
        sys.exit(1)


def run(machine, elf, timeout):
    qemu = tool("QEMU_ARM", "xpack-qemu-arm-*/bin/qemu-system-arm")
    if qemu is None:
        print("the pinned qemu-arm is not fetched", file=sys.stderr)
        sys.exit(70)
    m = MACHINES[machine]
    cmd = [qemu, "-M", m["qemu"], "-cpu", m["cpu"], "-accel", "tcg,thread=multi", "-display", "none", "-nodefaults", "-serial", "null",
           "-semihosting-config", "enable=on,target=native", "-kernel", elf]
    try:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    except subprocess.TimeoutExpired as e:
        return 124, (e.stdout or b"").decode(errors="replace") + "\ntimeout\n"
    out = r.stdout.decode(errors="replace")
    out = "\n".join(l for l in out.splitlines() if "has no peer" not in l)
    return r.returncode, out + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("kind")
    ap.add_argument("machine", choices=sorted(MACHINES))
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--define", action="append", default=[])
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    d = tempfile.mkdtemp(prefix="m33-%s-%s-" % (a.kind, a.machine), dir=os.environ.get("TMPDIR"))
    elf = os.path.join(d, "image.elf")
    build(a.kind, a.machine, elf, a.define)
    rc, out = run(a.machine, elf, a.timeout)
    sys.stdout.write(out)
    print("%s on %s: exit %d" % (a.kind, a.machine, rc))
    return rc


if __name__ == "__main__":
    sys.exit(main())
