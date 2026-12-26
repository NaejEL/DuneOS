#!/usr/bin/env python3
"""The scheduler's test images on a CardPuter, one after the other, with no hand on the board (about three minutes).

    python tests/board/esp32s3/session.py --usb PATH [--logs DIR]       with dbt's Python (it needs pyserial)

`--usb` is the physical USB port of the board: every DuneOS board has the same identity, and only the one there is
touched. The images live in RAM, so DuneOS stays in flash. The order: bare and `reboot`, bringup, contract, clauses, then
two ordered faults, a hang and an overflow of the interrupt stack. After each of these three the board must come back as
DuneOS by itself. Stops at the first step that fails; the board is then left as it is, or goes back to DuneOS alone.
"""
import argparse
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))

from dbt import serial_ports as sp  # noqa: E402

BOARD = "m5stack-cardputer"
LOAD_S, DUNEOS_S = 30, 30
VERDICTS = {"bare": (r"ready: type help", 15), "bringup": (r"bringup (PASSED|FAILED)", 30),
            "contract": (r"contract (PASSED|FAILED)", 90), "clauses": (r"faults of tasks (PASSED|FAILED)", 120)}
REPORT_END = r"=== END"


class Stop(Exception):
    pass


def board_at(usb: str, records=None):
    """The one Espressif port at a USB path, or None."""
    here = [r for r in (sp.list_records() if records is None else records)
            if sp.usb_port_path(r.location) == usb and r.cls != sp.CLASS_OTHER]
    return here[0] if len(here) == 1 else None


def wait_class(usb: str, cls: str, seconds: float):
    end = time.time() + seconds
    while time.time() < end:
        r = board_at(usb)
        if r is not None and r.cls == cls:
            return r
        time.sleep(0.1)
    now = board_at(usb)
    raise Stop(f"no {cls} on USB port {usb} within {seconds:.0f} s; there now: {now.cls if now else 'nothing'}")


def read_until(ser, pattern: str, seconds: float) -> str:
    """Reads until the pattern, a report's end, the deadline, or the port going away."""
    text, end = "", time.time() + seconds
    while time.time() < end and not re.search(pattern + r".*\n", text) and not re.search(REPORT_END, text):
        try:
            text += ser.read(4096).decode("utf-8", "replace")
        except OSError:
            text += "\n--- the port went away ---\n"
            break
    return text


def problems(text: str, image: str) -> list[str]:
    """What a log of `image` lacks, or shows that it must not."""
    out = []
    if f"image {image}, built" not in text:
        out.append("the image did not name itself")
    if "REPORT ===" in text:
        out.append("a fault or hang report")
    out += sorted({m.strip() for m in re.findall(r"^.*\bFAIL.*$", text, re.M)})
    for core in (0,) if image == "bare" else (0, 1):
        if f"core {core}: PRID" not in text:
            out.append(f"no register line of core {core}")
    if not re.search(VERDICTS[image][0], text):
        out.append("no verdict")
    if image == "clauses" and "conformance PASSED" not in text:
        out.append("the conformance suite did not pass")
    return out


def load(usb: str, image: str):
    """dbt loads the image; returns the open console."""
    import serial
    before = board_at(usb)
    if before is None:
        raise Stop(f"no board on USB port {usb}")
    cmd = [sys.executable, "tools/dbt.py", "flash", "kernel", "--ram", "--port", before.device]
    if image != "bare":
        cmd.append(f"--conformance={image}")
    if subprocess.run(cmd, cwd=ROOT).returncode != 0:
        raise Stop(f"dbt did not load {image}")
    # Linux raises DTR and RTS together at open and pyserial leaves them so. Never set one apart: RTS alone resets the chip.
    return serial.Serial(wait_class(usb, sp.CLASS_JTAG, LOAD_S).device, 115200, timeout=0.2)


def run(usb: str, image: str, logs: Path):
    ser = load(usb, image)
    pattern, seconds = VERDICTS[image]
    ser.write(b"log\r")    # from the start: the image printed before the port was open
    text = read_until(ser, pattern, seconds)
    (logs / f"s3-{image}.log").write_text(text)
    bad = problems(text, image)
    print(f"{image}: {'OK' if not bad else bad}")
    if bad:
        raise Stop(f"see {logs / f's3-{image}.log'}")
    return ser


def back_to_duneos(usb: str, ser, command: str, report, logs: Path):
    """Types a command after which the board must be DuneOS again; `report` must be printed first."""
    started = time.time()
    ser.write(command.encode() + b"\r")
    text = read_until(ser, r"$^", 20)
    ser.close()
    (logs / f"s3-{command.replace(' ', '-')}.log").write_text(text)
    if report and report not in text:
        raise Stop(f"`{command}`: no {report!r} in the log")
    wait_class(usb, sp.CLASS_CDC, DUNEOS_S)
    print(f"{command}: OK, DuneOS is back after {time.time() - started:.0f} s")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--usb", required=True, help="the USB port path of the CardPuter now, as `dbt` prints it (3-4.1)")
    ap.add_argument("--logs", type=Path, default=Path("."))
    a = ap.parse_args()
    marked = ROOT / ".duneos_board"
    if not marked.exists() or marked.read_text().strip() != BOARD:
        print(f"`.duneos_board` must hold {BOARD}")
        return 2
    try:
        back_to_duneos(a.usb, run(a.usb, "bare", a.logs), "reboot", None, a.logs)
        for image in ("bringup", "contract"):
            run(a.usb, image, a.logs).close()
        back_to_duneos(a.usb, run(a.usb, "clauses", a.logs), "fault hang", "HANG REPORT", a.logs)
        back_to_duneos(a.usb, run(a.usb, "bare", a.logs), "fault irqstack", "FAULT REPORT", a.logs)
    except Stop as why:
        print(f"STOPPED: {why}")
        return 1
    print("session PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
