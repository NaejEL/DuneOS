#!/usr/bin/env python3
"""Builds a test image of the ESP32-S3 and runs it on Espressif's QEMU, two cores.

    python3 run_qemu.py bare|bringup|contract|clauses [--timeout S] [--tries N] [--send COMMAND]

`--tries` runs a failed image again: the conformance suite has limits in milliseconds, which a loaded PC breaks.
`--send` types a console command once the image is ready and passes when the image answers with a report.
The compiler, the headers and QEMU are those of the ESP-IDF that dbt finds. What QEMU cannot show: the interrupt and
memory timing of the chip, its USB, its RTC watchdog, the second core's start by the ROM. Never read a time from it.
Exit status: 0 when the image printed its PASSED line, 1 when it did not, 124 on a timeout, 70 when a tool is missing.
"""
import argparse
import os
import re
import select
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))

from dbt.toolchain import _esp_image, esp_idf  # noqa: E402

VERDICT = {"bare": r"ready: type help", "bringup": r"bringup (PASSED|FAILED)", "contract": r"contract (PASSED|FAILED)",
           "clauses": r"faults of tasks (PASSED|FAILED)", "sent": r"$^never"}
DEAD = r"=== (HANG|FAULT) REPORT ===[\s\S]*=== END"


def tools():
    idf, qemu = esp_idf.find_toolchain_root(), esp_idf.find_qemu()
    if idf is None or qemu is None:
        print("ESP-IDF or its qemu-xtensa is missing (dbt setup; dbt qemu --install)", file=sys.stderr)
        sys.exit(70)
    return idf, esp_idf.find_compiler("xtensa-esp32s3", "esp32s3"), qemu


def run(qemu, elf: Path, image: str, timeout: float, send=None):
    rom = Path(qemu).parents[1] / "share" / "qemu" / "esp32s3_rev0_rom.bin"
    # Core 0 starts in the image. Core 1 has its own copy of the ROM and waits there for its entry point, as on the chip;
    # the second loader only sets its program counter to the reset vector.
    cmd = [str(qemu), "-M", "esp32s3", "-m", "2M", "-kernel", str(elf), "-accel", "tcg,thread=multi",
           "-device", f"loader,file={rom},addr=0x40000000,cpu-num=1,force-raw=on",
           "-device", "loader,addr=0x40000400,cpu-num=1",
           "-display", "none", "-serial", "stdio", "-monitor", "none", "-nic", "none"]
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text, end, rc = "", time.time() + timeout, 124
    try:
        while time.time() < end:
            if not select.select([proc.stdout], [], [], 0.2)[0]:
                continue
            chunk = os.read(proc.stdout.fileno(), 65536)
            if not chunk:
                rc = 1
                break
            text += chunk.decode("utf-8", "replace")
            if re.search(DEAD, text):
                rc = 0 if send else 1
                break
            m = re.search(VERDICT[image] + r".*\n", text)
            if m and send:
                proc.stdin.write(send.encode() + b"\r")
                proc.stdin.flush()
                image = "sent"
            elif m:
                rc = 1 if "FAILED" in m.group(0) or re.search(r"^\w+ FAILED", text, re.M) else 0
                break
    finally:
        proc.kill()
        proc.wait()
    return rc, text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image", choices=sorted(_esp_image.IMAGES))
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--tries", type=int, default=1)
    ap.add_argument("--send")
    a = ap.parse_args()
    idf, tc, qemu = tools()
    out = Path(tempfile.mkdtemp(prefix=f"s3-{a.image}-", dir=os.environ.get("TMPDIR")))
    if _esp_image.build(idf, out, tc, a.image, defines=["IMAGE_ON_QEMU"]) != 0:
        return 1
    for i in range(a.tries):
        rc, text = run(qemu, out / "image.elf", a.image, a.timeout, a.send)
        sys.stdout.write(text)
        print(f"{a.image}: exit {rc}, try {i + 1} of {a.tries}")
        if rc == 0:
            break
    return rc


if __name__ == "__main__":
    sys.exit(main())
