#!/usr/bin/env python3
"""The owner's session on an RP2350 board, as one program (about five minutes).

Run:  python3 tests/board/rp2350/session.py --board <name> [--port /dev/ttyACM0]
      <name> is waveshare-rp2350-touch-lcd-28 or waveshare-rp2350-lcd-147, and `.duneos_board` must hold it.

It reads the board's USB serial port, never touches a drive on its own, and stops at every
physical step to say what to do and wait for Enter. Every image is RAM-only (`dbt flash kernel --ram`), so
nothing is written to the board's flash. The first load needs the BOOT and RESET keys; each next image is
reached by the `bootsel` command of the one that runs, with no key. The order: the bare image (clocks, the
board's audio pins, the faults), then `--conformance=bringup`, `contract` and `clauses`, then `fault irqstack`.
A log is kept in the current folder for each image; a PC that connects late still gets the totals, because the
image keeps them across the reset and prints them first at the next boot.
"""
import argparse
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_log import check_boot_log, check_fault_report, check_image_log  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARDS = ("waveshare-rp2350-touch-lcd-28", "waveshare-rp2350-lcd-147")
LIGHT = {"waveshare-rp2350-touch-lcd-28": "the screen's light",
         "waveshare-rp2350-lcd-147": "the small RGB light next to the screen"}
IMAGES = (("bringup", "bringup (PASSED|FAILED)", 60), ("contract", "contract (PASSED|FAILED)", 90),
          ("clauses", "faults of tasks (PASSED|FAILED)", 150))

FAULTS = (("bad", "fault bad"), ("illegal", "fault illegal"), ("hang", "fault hang"))
FAULT_DEADLINE_S = 20


def _serial(port: str, timeout: float = 1.0):
    import serial
    return serial.Serial(port, 115200, timeout=timeout)


def _read_until(ser, marker: str, seconds: float) -> str:
    end = time.time() + seconds
    text = ""
    while time.time() < end and marker not in text:
        text += ser.read(4096).decode("utf-8", "replace")
    return text


def _wait_port(port: str, seconds: float):
    end = time.time() + seconds
    while time.time() < end:
        try:
            return _serial(port)
        except OSError:
            time.sleep(0.3)
    raise SystemExit(f"{port} did not come back within {seconds:.0f} s")


def audio_pins(board: str) -> tuple:
    import yaml
    data = yaml.safe_load((REPO_ROOT / "boards" / board / "board.yaml").read_text())
    speaker = (data.get("audio") or {}).get("speaker") or {}
    return tuple(speaker[k] for k in ("bclk_pin", "ws_pin", "dout_pin") if k in speaker)


def load(image: str, board: str) -> int:
    import subprocess
    args = [sys.executable, "tools/dbt.py", "flash", "kernel", "--ram"]
    if image != "bare":
        args.append(f"--conformance={image}")
    return subprocess.run(args, cwd=REPO_ROOT).returncode


def run_image(ser, port, image, marker, seconds, board):
    """Asks the running image for the drive, loads the next one, reads until its verdict."""
    import re
    ser.write(b"bootsel\r")
    ser.close()
    time.sleep(3)
    if load(image, board) != 0:
        return None, ["the image did not load"]
    ser = _wait_port(port, 20)
    text = _read_until(ser, "image ", 10)
    deadline = time.time() + seconds
    while time.time() < deadline and not re.search(marker, text):
        text += ser.read(4096).decode("utf-8", "replace")
    Path(f"rp2350-{image}.log").write_text(text)
    problems = check_image_log(text, image)
    print(f"{image}: {'OK' if not problems else problems} (log rp2350-{image}.log)")
    return ser, problems


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--board", required=True, choices=BOARDS)
    args = ap.parse_args()
    marked = (REPO_ROOT / ".duneos_board").read_text().strip() if (REPO_ROOT / ".duneos_board").exists() else ""
    if marked != args.board:
        print(f"`.duneos_board` holds {marked!r}: run `echo {args.board} > .duneos_board` first.")
        return 2
    light = LIGHT[args.board]
    print("1. Plug the board in with a USB-C data cable. Then press Enter.")
    input()
    print("2. Recovery gesture: hold the BOOT key, press and release the RESET key, release BOOT.\n"
          "   A drive named RP2350 must appear. Press RESET alone: the maker's demo must return.\n"
          "   Press Enter when you saw both.")
    input()
    print("3. Gesture again, then answer yes to load the RAM image (nothing is written to flash).")
    if input("   load it? [yes/no] ").strip().lower() != "yes":
        return 1
    rc = load("bare", args.board)
    if rc != 0:
        return rc
    ser = _wait_port(args.port, 15)
    text = _read_until(ser, "ready: type help", 15)
    ser.write(b"log\r")
    text += _read_until(ser, "ready: type help", 5)
    log = Path("rp2350-boot.log")
    log.write_text(text)
    problems = check_boot_log(text, audio_pins(args.board))
    print(f"boot log saved to {log}: {'OK' if not problems else problems}")
    print(f"4. Look at {light}: does it blink once a second? Answer to the PC session lead, then press Enter.")
    input()
    for kind, command in FAULTS:
        ser.write(command.encode() + b"\r")
        started = time.time()
        ser.close()
        ser = _wait_port(args.port, FAULT_DEADLINE_S)
        report = _read_until(ser, "ready: type help", FAULT_DEADLINE_S)
        took = time.time() - started
        bad = check_fault_report(report, kind)
        if took > FAULT_DEADLINE_S:
            bad.append(f"took {took:.0f} s")
        print(f"fault {kind}: {'OK' if not bad else bad} ({took:.1f} s)")
        problems += bad
    colour = {"waveshare-rp2350-touch-lcd-28": "steady, then blinking",
              "waveshare-rp2350-lcd-147": "blue, then green"}[args.board]
    for image, marker, seconds in IMAGES:
        print(f"5. Next image: {image}. Look at {light} while it runs and at the end: {colour} when it passes.")
        ser, bad = run_image(ser, args.port, image, marker, seconds, args.board)
        problems += bad
        if ser is None:
            return 1
    print("6. Last check, `fault irqstack` on the clauses image: the board resets by itself within 20 s.")
    ser.write(b"fault irqstack\r")
    ser.close()
    ser = _wait_port(args.port, FAULT_DEADLINE_S)
    report = _read_until(ser, "image conformance", FAULT_DEADLINE_S)
    Path("rp2350-irqstack.log").write_text(report)
    seen = "FAULT REPORT" if "=== FAULT REPORT ===" in report else "HANG REPORT" if "=== HANG REPORT ===" in report else None
    print(f"irqstack: {seen or 'NO REPORT'} (log rp2350-irqstack.log; either report is an expected answer)")
    if seen is None:
        problems.append("no report after fault irqstack")
    ser.write(b"bootsel\r")
    print("bootsel sent: the drive RP2350 should appear with no key pressed.")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
