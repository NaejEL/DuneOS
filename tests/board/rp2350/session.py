#!/usr/bin/env python3
"""The owner's session on the RP2350 board, as one program (about five minutes).

Run:  python3 tests/board/rp2350/session.py [--port /dev/ttyACM0]

It reads the board's USB serial port, never touches a drive on its own, and stops at every
physical step to say what to do and wait for Enter. The image it expects is the RAM-only one
(`dbt flash kernel --ram`), so nothing is written to the board's flash.
"""
import argparse
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_log import check_boot_log, check_fault_report  # noqa: E402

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


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/ttyACM0")
    args = ap.parse_args()
    print("1. Plug the board in with a USB-C data cable, volume knob turned down.\n"
          "   Tell us whether a battery is connected. Then press Enter.")
    input()
    print("2. Recovery gesture: hold BOOT, press and release RESET, release BOOT.\n"
          "   A drive named RP2350 must appear. Press RESET: the maker's demo must return.\n"
          "   Press Enter when you saw both.")
    input()
    print("3. Gesture again, then answer yes to load the RAM image (nothing is written to flash).")
    if input("   load it? [yes/no] ").strip().lower() != "yes":
        return 1
    import subprocess
    rc = subprocess.run([sys.executable, "tools/dbt.py", "flash", "kernel", "--ram"]).returncode
    if rc != 0:
        return rc
    ser = _wait_port(args.port, 15)
    text = _read_until(ser, "ready: type help", 15)
    ser.write(b"log\r")
    text += _read_until(ser, "ready: type help", 5)
    log = Path("rp2350-boot.log")
    log.write_text(text)
    problems = check_boot_log(text)
    print(f"boot log saved to {log}: {'OK' if not problems else problems}")
    print("Does the screen's light blink once a second? (answer to the PC session lead)")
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
    ser.write(b"bootsel\r")
    print("bootsel sent: the drive RP2350 should appear with no key pressed.")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
