#!/usr/bin/env python3
"""Boots a built kernel of a plain ESP32 board on Espressif's QEMU and prints its serial line.

    python3 tests/qemu/esp32/run_image.py BUILD_DIR [--profile NAME | --sysbin FILE] [--seconds S] [--send COMMAND ...]

It shows the start, the heap and the shell before a board does; `dbt qemu` has no such board. With --until-prompt the
exit status is 0 when the shell's prompt came without a reset, 1 otherwise; without it, it says only that QEMU ran. What
this QEMU lacks: SRAM1's second address (0x400A0000 is separate memory from 0x3FFE0000 here), so an app whose code goes
there dies; the audio PLL, so a board whose Ethernet clock comes from it (kincony-A16) waits for ever; reads on
four data lines (`flash_read: qio`), refused here by name; the flash, the SD card and the screen of a real board.
"""
import argparse
import os
import re
import select
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))

from dbt import flashimg, qemu, system  # noqa: E402
from dbt.toolchain import esp_idf  # noqa: E402

TABLE = "partition_table/partition-table.bin"
QIO = re.compile(r"^#define CONFIG_ESPTOOLPY_FLASHMODE_QIO 1$", re.M)
PROMPT = b"]$ "
ANSWER_S = 5.0            # what a command gets to print before the next one, or the end
RESET = b"rst:0x"          # the ROM's first line; the power-on is the only one expected


def sysbin_offset(table):
    """Where the build's own partition table puts `sysbin` (gen_esp32part.py: 32 bytes a row, AA 50 first)."""
    for magic, _, _, offset, _, label, _ in struct.iter_unpack("<2sBBII16sI", table[:len(table) // 32 * 32]):
        if magic == b"\xaa\x50" and label.rstrip(b"\0") == b"sysbin":
            return offset
    raise SystemExit("the build has no sysbin partition")


def pack(profile, build_dir):
    """The system image of a profile whose apps are built: what `dbt system flash` writes to a board, kept as a file."""
    flashimg.cmd_flashimg(argparse.Namespace(build=False, port=None, board=profile["board"], image_only=True,
                                             no_init=False, out_dir=build_dir, profile=profile))
    return build_dir / "sysbin.bin"


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("build_dir", type=Path)
    image = ap.add_mutually_exclusive_group()
    image.add_argument("--profile", help="pack the system image of this profile, whose apps `dbt system build` built")
    image.add_argument("--sysbin", type=Path, metavar="FILE", help="a system image there is already")
    ap.add_argument("--seconds", type=int, default=90)
    ap.add_argument("--send", nargs="*", default=[], help="commands typed once the shell has a prompt")
    ap.add_argument("--until-prompt", action="store_true", help="stop at the shell's prompt; fail on a reset or no prompt")
    a = ap.parse_args(argv)
    if QIO.search((a.build_dir / "config" / "sdkconfig.h").read_text()):
        print("this QEMU cannot read the flash on four data lines: build with `flash_read: dio`", file=sys.stderr)
        return 1
    emulator = esp_idf.find_qemu()
    if emulator is None and esp_idf.install_qemu():
        emulator = esp_idf.find_qemu()
    if emulator is None:
        print("ESP-IDF's qemu-xtensa is missing and could not be installed", file=sys.stderr)
        return 70
    opts, parts = qemu.parse_flash_args((a.build_dir / "flash_args").read_text())
    blobs = [(offset, (a.build_dir / name).read_bytes()) for offset, name in parts]
    if a.profile:
        a.sysbin = pack(system.load_profile(a.profile), a.build_dir)
    if a.sysbin:
        blobs.append((sysbin_offset(blobs[[n for _, n in parts].index(TABLE)][1]), a.sysbin.read_bytes()))
    flash = Path(tempfile.mkdtemp(prefix="esp32-", dir=os.environ.get("TMPDIR"))) / "flash.bin"
    flash.write_bytes(qemu.compose_flash_image(blobs, qemu.flash_size_from_opts(opts)))
    proc = subprocess.Popen([str(emulator), "-M", "esp32", "-m", "4M", "-drive", f"file={flash},if=mtd,format=raw",
                             "-global", "driver=timer.esp32.timg,property=wdt_disable,value=true",
                             "-nic", "none", "-display", "none", "-monitor", "none", "-serial", "stdio"],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    end, typed, seen = time.time() + a.seconds, 0.0, b""
    commands = list(a.send)
    while time.time() < end:
        if select.select([proc.stdout], [], [], 0.3)[0]:
            data = os.read(proc.stdout.fileno(), 65536)
            if not data:
                break
            seen += data
            sys.stdout.write(data.decode("utf-8", "replace").replace("\r", ""))
            sys.stdout.flush()
        if a.until_prompt and (seen.count(RESET) > 1 or (PROMPT in seen and not commands and time.time() - typed > ANSWER_S)):
            break
        if commands and PROMPT in seen and time.time() - typed > ANSWER_S:
            proc.stdin.write(commands.pop(0).encode() + b"\r")
            proc.stdin.flush()
            typed = time.time()
    proc.kill()
    if not a.until_prompt:
        return 0
    resets = seen.count(RESET) - 1
    if resets > 0 or PROMPT not in seen:
        print(f"\n{a.build_dir}: {'reset during the start' if resets > 0 else f'no prompt in {a.seconds} s'}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
