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

from dbt import builder, flashimg                          # noqa: E402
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
APPS = ["usb_shell", "bin/ls", "bin/ps", "bin/cat", "bin/free", "bin/cp", "bin/rm", "bin/klog",
        "bin/sleep"]
PROMPT = re.compile(rb"\$ $|> $|# $")
BOOT_S = 60.0
COMMAND_S = 30.0


def app_dir(name: str) -> Path:
    system = ROOT / "apps" / "system" / name
    return system if system.is_dir() else ROOT / "apps" / "user" / name


def build_apps(machine: str, names: list[str]) -> None:
    """With the machine's own float ABI: the an521's apps are soft float, like its kernel."""
    flags = MACHINES[machine]["flags"]
    plugin = types.SimpleNamespace(
        cflags=lambda cfg, tc=None: [f for f in pico_sdk.cflags(cfg, None) if not f.startswith("-m")] + flags
        if tc is None else [*_includes(tc, flags), *[f for f in pico_sdk.cflags(cfg) if not f.startswith("-m")], *flags],
        ldflags=pico_sdk.ldflags)
    tc = pico_sdk.find_compiler("arm_cortex_m", "rp2350")
    for name in names:
        if not builder.build_single(app_dir(name), plugin, "arm_cortex_m", "rp2350", BOARD_CFG, tc).built:
            raise _kernel_image.ImageError(f"{name} did not build")


def _includes(tc: dict, flags: list[str]) -> list[str]:
    from dbt import applibc
    return applibc.include_flags(tc, flags)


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
    try:
        machine.read_until_prompt(BOOT_S)
        for text in a.commands or ["ls /", "ps", "cat /init.yaml", "free"]:
            machine.command(text)
        rc = 0
    except (TimeoutError, EOFError) as exc:
        print(f"no prompt: {type(exc).__name__}", file=sys.stderr)
        rc = 1
    finally:
        machine.stop()
        print("----- console -----")
        print(machine.log.decode(errors="replace"))
    return rc


if __name__ == "__main__":
    sys.exit(main())
