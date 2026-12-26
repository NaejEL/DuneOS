#!/usr/bin/env python3
"""Build a test image for QEMU's riscv32 `virt` machine and run it.

    python3 run_qemu.py contract|conformance|stackfault 1|2 [--timeout S] [--define NAME=VALUE]

The number is the count of cores. The compiler flags are the RP2350 image's own, and the core is given the same
extensions. The compiler and QEMU are the pinned xPack packages; RISCV_GCC_BIN and QEMU_RISCV override.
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

ARCH = os.path.join(ROOT, "arch", "riscv_hazard3")
SCHED = os.path.join(ARCH, "sched")
LOCK = os.path.join(ROOT, "arch", "rp2350", "sched", "dsched_ticket_lock.c")
MARCH = ["-march=rv32ima_zicsr_zifencei_zba_zbb_zbs_zbkb_zca_zcb_zcmp", "-mabi=ilp32", "-msmall-data-limit=0"]
# Zcmp shares its encodings with the D extension: both cannot be on.
CPU = "rv32,f=off,d=off,zfa=off,zba=on,zbb=on,zbs=on,zbkb=on,zcb=on,zcmp=on,smepmp=on"


def tool(env, pattern):
    if os.environ.get(env):
        return os.environ[env]
    hits = sorted(glob.glob(os.path.join(TOOLS, pattern)))
    return hits[-1] if hits else None


def sources(kind):
    host = os.path.join(ROOT, "tests", "host")
    contract = os.path.join(host, "sched", "contract")
    shared = os.path.join(ROOT, "tests", "qemu", "m33", "conformance")
    common = [os.path.join(HERE, f) for f in ("entry.S", "virt.c", "semihost.c")]
    common += [os.path.join(ARCH, "rv_vectors.S"), os.path.join(SCHED, "dsched_port_riscv.c"),
               os.path.join(SCHED, "dsched_trap_riscv.S"), LOCK]
    if kind == "contract":
        return common + [os.path.join(HERE, "contract_virt.c")] + [
            os.path.join(contract, f) for f in ("contract_core.c", "contract_suite.c", "contract_regs.c")]
    if kind in ("conformance", "stackfault"):
        core = [os.path.join(ROOT, "lib", "sched", f) for f in
                ("dsched.c", "dsched_timer.c", "dsched_class.c", "dsched_sync.c", "dsched_service.c")]
        tail = [os.path.join(host, "osal_conformance_runner.c")]
        if kind == "conformance":
            tail.append(os.path.join(host, "osal_conformance_suite.c"))
        return common + core + [os.path.join(shared, kind + "_qemu.c"), os.path.join(shared, "libc_qemu.c"),
                                os.path.join(ROOT, "kernel", "duneos_kernel", "src", "osal_dsched.c")] + tail
    raise SystemExit("unknown image kind %s" % kind)


def build(kind, cores, out, defines, srcs=None, extra_inc=()):
    gcc = tool("RISCV_GCC_BIN", "xpack-riscv-none-elf-gcc-*/bin/riscv-none-elf-gcc")
    if gcc is None:
        print("the pinned RISC-V GCC is not fetched (_neutral_fetch.py fetch riscv-none-elf-gcc)", file=sys.stderr)
        sys.exit(70)
    inc = list(extra_inc) + [os.path.join(ROOT, "lib", "sched", "include"), os.path.join(SCHED, "include"), SCHED, ARCH,
                             os.path.join(HERE, "include"), HERE, os.path.join(ROOT, "tests", "qemu", "m33"),
                             os.path.join(ROOT, "tests", "host", "sched", "contract")]
    if kind != "contract":
        inc += [os.path.join(ROOT, "kernel", "duneos_kernel", "include", "duneos", "backend", "dsched"),
                os.path.join(ROOT, "kernel", "duneos_kernel", "include"), os.path.join(ROOT, "tests", "host")]
    cmd = [gcc] + MARCH + ["-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-common",
                           "-ffunction-sections", "-fdata-sections", "-DDSCHED_CHIP_CORES=%d" % cores]
    cmd += ["-D" + d for d in defines] + ["-I" + i for i in inc] + (srcs or sources(kind))
    cmd += ["-nostartfiles", "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments", "-Wl,-T," + os.path.join(HERE, "virt.ld"),
            "-Wl,--start-group", "-lc", "-lgcc", "-Wl,--end-group", "-o", out]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        print(r.stdout.decode(errors="replace"))
        sys.exit(1)


def run(cores, elf, timeout):
    qemu = tool("QEMU_RISCV", "xpack-qemu-riscv-*/bin/qemu-system-riscv32")
    if qemu is None:
        print("the pinned qemu-riscv is not fetched (_neutral_fetch.py fetch qemu-riscv)", file=sys.stderr)
        sys.exit(70)
    cmd = [qemu, "-M", "virt", "-cpu", CPU, "-smp", str(cores), "-m", "16M", "-accel", "tcg,thread=multi", "-bios", "none",
           "-display", "none", "-nodefaults", "-serial", "null", "-semihosting-config", "enable=on,target=native",
           "-kernel", elf]
    try:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    except subprocess.TimeoutExpired as e:
        return 124, (e.stdout or b"").decode(errors="replace") + "\ntimeout\n"
    return r.returncode, r.stdout.decode(errors="replace")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("kind")
    ap.add_argument("cores", type=int, choices=(1, 2))
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--define", action="append", default=[])
    a = ap.parse_args()
    d = tempfile.mkdtemp(prefix="riscv-%s-%d-" % (a.kind, a.cores), dir=os.environ.get("TMPDIR"))
    elf = os.path.join(d, "image.elf")
    build(a.kind, a.cores, elf, a.define)
    rc, out = run(a.cores, elf, a.timeout)
    sys.stdout.write(out)
    print("%s on virt, %d core(s): exit %d" % (a.kind, a.cores, rc))
    return rc


if __name__ == "__main__":
    sys.exit(main())
