#!/usr/bin/env python3
"""The DuneOS kernel on QEMU's Cortex-M33 machines: the same sources, loader and shell as on the RP2350, over
the chip half in kernel/. Boots it with a system image in RAM, types commands at the shell and checks the answers.

    PYTHONPATH=tools python3 tests/qemu/m33/run_kernel.py an505|an521 [--build-only] [--keep] [COMMAND ...]

Exit status: 0 when every check passed, 70 when a tool is missing.
"""
import argparse
import os
import re
import select
import shutil
import subprocess
import sys
import time
import types
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(HERE)]

from dbt import applibc, builder, flashimg                 # noqa: E402
from dbt.toolchain import _kernel_image, pico_sdk          # noqa: E402

MACHINES = {
    "an505": {"cores": 1, "flags": ["-mcpu=cortex-m33", "-mthumb", "-mfloat-abi=hard", "-mfpu=fpv5-sp-d16"]},
    # QEMU gives core 0 of the an521 no FPU and no DSP instructions.
    "an521": {"cores": 2, "flags": ["-mcpu=cortex-m33+nodsp+nofp", "-mthumb", "-mfloat-abi=soft"]},
}
CONFIG = ["CONFIG_DUNEOS_DRV_NULL=y", "CONFIG_DUNEOS_DRV_UART=y", "CONFIG_DUNEOS_DRV_KLOG=y",
          "CONFIG_DUNEOS_DRV_GPIO=y", "CONFIG_DUNEOS_DRV_USB_CDC=y", "CONFIG_DUNEOS_APP_ARENA_KB=256"]
BOARD_CONFIG_H = """#pragma once
#define DUNEOS_BOARD_NAME "qemu-m33"
#define DUNEOS_HAS_SD 0
#define DUNEOS_PSRAM_SIZE_MB 0
#define DUNEOS_HAS_BATTERY 0
#define DUNEOS_HAS_WIFI 0
#define DUNEOS_HAS_BACKLIGHT 0
"""


def build_kernel(machine: str, out: Path) -> Path:
    m = MACHINES[machine]
    board = out / "board"
    board.mkdir(parents=True, exist_ok=True)
    if not (board / "board_config.h").exists():
        (board / "board_config.h").write_text(BOARD_CONFIG_H)
    chip = _kernel_image.Platform(
        arch="arm_cortex_m", core_flags=m["flags"], link_script=HERE / "kernel" / "kernel.ld",
        sources=[HERE / "an5xx.c", HERE / "startup.c", HERE / "semihost.c", HERE / "kernel" / "bench_hal.c",
                 HERE / "kernel" / "bench_start.c", ROOT / "arch/rp2350/sched/dsched_ticket_lock.c"],
        includes=[HERE / "include", HERE], defines=[f"-DDSCHED_CHIP_CORES={m['cores']}"])
    return _kernel_image.build(chip, board, out, pico_sdk.find_compiler("arm_cortex_m", "rp2350"), m["flags"], CONFIG)


BOARD_CFG = {"board": {"name": "qemu-m33", "arch": "arm_cortex_m", "cpu": "rp2350", "sdk": "pico-sdk",
                       "usb": {"mode": "otg", "cdc": {"enabled": True}}}}
DISK = 0x80100000
DISK_BYTES = 1024 * 1024
APPS = ["usb_shell", "test_posix_threads", "test_posix_signals", "test_posix_libc", "test_spawn", "test_pthread",
        "bin/ls", "bin/ps", "bin/cat", "bin/free", "bin/cp", "bin/rm", "bin/dmesg", "bin/sleep", "bin/wc", "bin/grep",
        "bin/sha256sum", "bin/reboot", "test_hang", "bin/service"]
# What the shell is asked and what its answer must hold (a regular expression, over several lines).
CHECKS = [
    ("ls /", r"^bin$[\s\S]*^init\.yaml$[\s\S]*^dev$"),
    ("ls / | grep ^dev | wc", r"^\s+1\s+1\s+4\s*$"),
    ("ps", r"usb_shell\s*$[\s\S]* ps\s*$"),
    ("cat /init.yaml", r"path: /bin/usb_shell\.dap"),
    ("free", r"^Mem:\s+\d+"),
    ("ls /bin | grep ^ls.dap | wc", r"^\s+1\s+1\s+7\s*$"),
    ("cp /bin/usb_shell.dap /data/copy", None),
    ("sha256sum /bin/usb_shell.dap /data/copy", r"^([0-9a-f]{64})  /bin/usb_shell\.dap\s+\1  /data/copy"),
    ("test_pthread", r"thread ran=1"),
    ("test_posix_threads", r"checks, 0 failed"),
    ("test_posix_signals", r"checks, 0 failed"),
    ("test_posix_libc", r"checks, 0 failed"),
    ("test_spawn", r"checks, 0 failed"),        # one of its children faults: the kernel must live
    ("for i in 1 2 3 4 5 6 7 8 9 10; do cp /bin/ls.dap /data/$i; rm /data/$i; done", None),
    ("sleep 2 &", r"^\[1\]"),
    ("ps", r" sleep\s*$"),
    ("test_hang &", r"^\[2\]"),             # spins on a core: its budget leaves the others their turn
    ("sleep 5", None),                      # longer than the bench's watchdog allows a silent core
    ("ls /", r"^init\.yaml$"),
    ("service test_hang stop", None),
    ("dmesg | wc", None),
]
PROMPT = re.compile(rb"\$ $|> $|# $")
BOOT_S = 60.0
COMMAND_S = 30.0


def app_dir(name: str) -> Path:
    system = ROOT / "apps" / "system" / name
    return system if system.is_dir() else ROOT / "apps" / "user" / name


def build_apps(machine: str, names: list[str]) -> None:
    """With the machine's own float ABI: the an521's apps are soft float, like its kernel."""
    flags = MACHINES[machine]["flags"]

    def cflags(cfg, tc=None):
        own = [f for f in pico_sdk.cflags(cfg) if not f.startswith("-m")] + flags
        return applibc.include_flags(tc, own) + own if tc else own

    plugin = types.SimpleNamespace(cflags=cflags, ldflags=pico_sdk.ldflags)
    tc = pico_sdk.find_compiler("arm_cortex_m", "rp2350")
    for name in names:
        if not builder.build_single(app_dir(name), plugin, "arm_cortex_m", "rp2350", BOARD_CFG, tc).built:
            raise _kernel_image.ImageError(f"{name} did not build")


def make_disk(out: Path, names: list[str]) -> Path:
    stage = out / "stage"
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "bin").mkdir(parents=True)
    for name in names:
        shutil.copyfile(app_dir(name) / "build" / "app.elf", stage / "bin" / f"{Path(name).name}.dap")
    (stage / "init.yaml").write_text("services:\n  - path: /bin/usb_shell.dap\n    restart: always\n")
    (stage / "share" / "usb_shell").mkdir(parents=True)
    shutil.copyfile(ROOT / "apps/system/shell_core/help.txt", stage / "share/usb_shell/help.txt")
    disk = out / "sysbin.bin"
    flashimg._create_image(stage, disk, DISK_BYTES, "qemu-m33", "bench")
    return disk


class Machine:
    """QEMU with the board's console on its standard output, semihosting beside it."""

    def __init__(self, machine: str, elf: Path, disk: Path):
        qemu = pico_sdk.tool_dir("qemu-arm")
        if qemu is None:
            print("the pinned qemu-arm is not fetched", file=sys.stderr)
            sys.exit(70)
        self.log = bytearray()
        self.proc = subprocess.Popen(
            [str(qemu / "bin" / "qemu-system-arm"), "-M", f"mps2-{machine}", "-cpu", "cortex-m33", "-accel",
             "tcg,thread=multi", "-display", "none", "-nodefaults", "-serial", "stdio", "-semihosting-config",
             "enable=on,target=native", "-kernel", str(elf), "-device",
             f"loader,file={disk},addr={DISK:#x},force-raw=on"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def read_until_prompt(self, seconds: float) -> str:
        """The text up to a prompt followed by silence. Raises TimeoutError, or EOFError when QEMU ends."""
        end = time.monotonic() + seconds
        got = bytearray()
        while time.monotonic() < end:
            ready, _, _ = select.select([self.proc.stdout], [], [], 0.3)
            if not ready:
                if PROMPT.search(got):
                    return got.decode(errors="replace")
                continue
            data = os.read(self.proc.stdout.fileno(), 4096)
            if not data:
                raise EOFError(got.decode(errors="replace"))
            got += data
            self.log += data
        raise TimeoutError(got.decode(errors="replace"))

    def command(self, text: str, seconds: float = COMMAND_S) -> str:
        self.proc.stdin.write(text.encode() + b"\r")
        self.proc.stdin.flush()
        return self.read_until_prompt(seconds)

    def stop(self) -> None:
        self.proc.kill()
        self.proc.wait()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("machine", choices=sorted(MACHINES))
    ap.add_argument("commands", nargs="*", help="shell commands to run instead of the checks")
    ap.add_argument("--build-only", action="store_true")
    a = ap.parse_args()
    out = Path(os.environ.get("TMPDIR", "/var/tmp")) / f"m33-kernel-{a.machine}"
    try:
        elf = build_kernel(a.machine, out)
        if a.build_only:
            return 0
        build_apps(a.machine, APPS)
    except _kernel_image.ImageError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    machine = Machine(a.machine, elf, make_disk(out, APPS))
    bad = []
    try:
        text = "boot"
        machine.read_until_prompt(BOOT_S)
        for text, want in [(c, None) for c in a.commands] or CHECKS:
            answer = re.sub(r"\x1b\[K|\r", "", machine.command(text))
            if want and not re.search(want, answer, re.M):
                bad.append(text)
            elif not a.commands:
                print(f"ok   {text}")
    except (TimeoutError, EOFError) as exc:
        bad.append(f"no prompt after `{text}` ({type(exc).__name__})")
        if b"heap: " in machine.log:            # osal_mem.c says so when it refuses a block or an interrupt
            bad.append("the heap refused a call")
    finally:
        machine.stop()
        if bad or a.commands:
            print("----- console -----")
            print(machine.log.decode(errors="replace"))
    for text in bad:
        print(f"FAIL {text}")
    print(f"kernel on {a.machine}: {'FAILED' if bad else 'PASSED'}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
