#!/usr/bin/env python3
"""The owner's session on an RP2350 board, as one program (about five minutes).

Run:  python3 tests/board/rp2350/session.py --board <name> [--arch riscv] [--port <device>]
      <name> is waveshare-rp2350-touch-lcd-28 or waveshare-rp2350-lcd-147, and `.duneos_board` must hold it.

It finds the board's serial port by its USB identity (2e8a:0009, product "DuneOS bare image"), never by a name, and
refuses to go on when there is none or more than one (other boards may be plugged in). It never touches a drive on its own, and stops at every
physical step to say what to do and wait for Enter. Every image is RAM-only (`dbt flash kernel --ram`), so
nothing is written to the board's flash. The first load needs the BOOT and RESET keys; each next image is
reached by the `bootsel` command of the one that runs, with no key. The order: the bare image (clocks, the
board's audio pins, the faults), then `--conformance=bringup`, `contract` and `clauses`, then `fault irqstack`.
`--arch riscv` runs the same images on the chip's RISC-V cores; a power cycle is back on Arm.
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


USB_VID, USB_PID, USB_PRODUCT = 0x2E8A, 0x0009, "DuneOS"


def _serial(port: str, timeout: float = 1.0):
    import serial
    return serial.Serial(port, 115200, timeout=timeout)


def find_ports(comports=None) -> list:
    """The serial ports of the boards that run one of these images, by USB identity, never by name."""
    if comports is None:
        from serial.tools import list_ports
        comports = list_ports.comports
    return sorted(p.device for p in comports()
                  if p.vid == USB_VID and p.pid == USB_PID and USB_PRODUCT in (p.product or ""))


def choose_port(explicit, comports=None) -> str:
    ports = find_ports(comports)
    if explicit is not None:
        if explicit not in ports:
            raise SystemExit(f"{explicit} is not a DuneOS image's serial port (USB {USB_VID:04x}:{USB_PID:04x}); "
                             f"found: {ports or 'none'}")
        return explicit
    if not ports:
        raise SystemExit("no serial port with USB identity 2e8a:0009 (\"DuneOS bare image\"): is the image running?")
    if len(ports) > 1:
        raise SystemExit(f"several DuneOS image ports ({', '.join(ports)}): unplug the others, or pass --port")
    return ports[0]


def _read_until(ser, marker: str, seconds: float) -> str:
    end = time.time() + seconds
    text = ""
    while time.time() < end and marker not in text:
        try:
            text += ser.read(4096).decode("utf-8", "replace")
        except OSError:
            break
    return text


def wait_gone(ser, command: bytes, seconds: float, comports=None) -> str:
    """Sends the command and reads until the board's port goes away (the read fails, or the port is no longer listed).
    Reopening the port that is about to leave raises on the PC, so nothing is reopened here."""
    port = ser.port if hasattr(ser, "port") else None
    ser.write(b"\r")   # ends whatever a PC service typed into the port
    time.sleep(0.2)
    ser.write(command)
    end = time.time() + seconds
    text = ""
    try:
        while time.time() < end:
            try:
                text += ser.read(4096).decode("utf-8", "replace")
            except OSError:
                break
            if port is not None and port not in find_ports(comports):
                break
        else:
            raise SystemExit(f"the board did not reset within {seconds:.0f} s after {command!r}")
    finally:
        try:
            ser.close()
        except OSError:
            pass
    return text


SETTLE_S = 0.5


def _settle(ser):
    """A service of the PC writes to a serial port that appears, and the board would glue it to our first command: an
    empty line ends whatever arrived."""
    time.sleep(SETTLE_S)
    ser.write(b"\r")
    time.sleep(SETTLE_S)
    return ser


def wait_port(seconds: float, comports=None, opener=_serial):
    """The new port of the board, once it is listed, opens and is ready for a command; refuses when several are listed."""
    end = time.time() + seconds
    while time.time() < end:
        ports = find_ports(comports)
        if len(ports) > 1:
            raise SystemExit(f"several DuneOS image ports ({', '.join(ports)}): unplug the others")
        if ports:
            try:
                return _settle(opener(ports[0]))
            except OSError:
                pass
        time.sleep(0.3)
    raise SystemExit(f"the board's port did not come back within {seconds:.0f} s")


def reset_through(ser, command: bytes, seconds: float, comports=None, opener=_serial):
    """A command after which the board resets: waits for the old port to go, then for the new one."""
    before = wait_gone(ser, command, seconds, comports)
    return wait_port(seconds, comports, opener), before


def read_report(ser, final_marker: str, seconds: float) -> str:
    """The reporter holds the image for ten seconds after a report, or until a command: one is sent once it says so."""
    text = _read_until(ser, "reporter: waiting", seconds)
    if "reporter: waiting" in text:
        ser.write(b"help\r")
    return text + _read_until(ser, final_marker, seconds)


def audio_pins(board: str) -> tuple:
    import re
    text = (REPO_ROOT / "boards" / board / "gpio_policy.h").read_text()
    mask = re.search(r"^#define RP2350_GPIO_NEVER_DRIVEN_MASK\s+(.+)$", text, re.M).group(1)
    return tuple(int(n) for n in re.findall(r"1u << (\d+)", mask))


def load(image: str, arch: str) -> int:
    import subprocess
    args = [sys.executable, "tools/dbt.py", "flash", "kernel", "--ram", "--arch", arch]
    if image != "bare":
        args.append(f"--conformance={image}")
    return subprocess.run(args, cwd=REPO_ROOT).returncode


def log_prefix(arch: str) -> str:
    return "rp2350" if arch == "arm" else f"rp2350-{arch}"


MAX_RESETS = 3


def read_through_resets(ser, marker: str, seconds: float, log: Path, text: str = "", comports=None, opener=_serial):
    """Reads until the marker or the deadline. An image that resets while it is read (the watchdog, a fault) takes its
    port away: what was read is written to the log, the new port is waited for, and reading goes on, at most MAX_RESETS
    times. Returns (the open port or None, the whole text, the number of resets)."""
    import re
    deadline = time.time() + seconds
    resets = 0
    while time.time() < deadline and not re.search(marker, text):
        try:
            chunk = ser.read(4096)
            text += chunk.decode("utf-8", "replace")
            if chunk or getattr(ser, "port", None) in find_ports(comports):
                continue
        except OSError:
            pass
        resets += 1
        text += "\n--- the port went away: the image reset ---\n"
        log.write_text(text)
        try:
            ser.close()
        except OSError:
            pass
        if resets > MAX_RESETS:
            return None, text, resets
        try:
            ser = wait_port(20, comports, opener)
        except SystemExit as why:
            text += f"--- {why} ---\n"
            log.write_text(text)
            return None, text, resets
        text += "--- reconnected ---\n"
    log.write_text(text)
    return ser, text, resets


def run_image(ser, image, marker, seconds, board, arch="arm"):
    """Asks the running image for the drive, loads the next one, reads until its verdict."""
    wait_gone(ser, b"bootsel\r", 20)
    if load(image, arch) != 0:
        return None, ["the image did not load"]
    ser = wait_port(20)
    text = _read_until(ser, "image ", 10)
    log = Path(f"{log_prefix(arch)}-{image}.log")
    ser, text, resets = read_through_resets(ser, marker, seconds, log, text)
    if ser is not None and "DuneOS bare image" not in text:
        # The PC opened the port after the first lines.
        ser.write(b"log\r")
        text += _read_until(ser, "image ", 3) + _read_until(ser, "\n", 1)
        log.write_text(text)
    problems = check_image_log(text, image, board, arch)
    if resets:
        problems.append(f"the image reset {resets} time(s) while it ran" + ("" if ser is not None else "; its port did not come back"))
    print(f"{image}: {'OK' if not problems else problems} (log {log})")
    return ser, problems


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=None, help="the device; by default the one with USB identity 2e8a:0009")
    ap.add_argument("--board", required=True, choices=BOARDS)
    ap.add_argument("--arch", choices=("arm", "riscv"), default="arm", help="the cores that run the images")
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
    rc = load("bare", args.arch)
    if rc != 0:
        return rc
    ser = wait_port(15)
    choose_port(args.port)
    text = _read_until(ser, "ready: type help", 15)
    ser.write(b"log\r")
    text += _read_until(ser, "ready: type help", 5)
    log = Path(f"{log_prefix(args.arch)}-boot.log")
    log.write_text(text)
    problems = check_boot_log(text, audio_pins(args.board), args.board)
    print(f"boot log saved to {log}: {'OK' if not problems else problems}")
    print(f"4. Look at {light}: does it blink once a second? Answer to the PC session lead, then press Enter.")
    input()
    for kind, command in FAULTS:
        started = time.time()
        ser, _ = reset_through(ser, command.encode() + b"\r", FAULT_DEADLINE_S)
        report = read_report(ser, "ready: type help", FAULT_DEADLINE_S)
        took = time.time() - started
        bad = check_fault_report(report, kind, args.arch)
        if took > FAULT_DEADLINE_S:
            bad.append(f"took {took:.0f} s")
        print(f"fault {kind}: {'OK' if not bad else bad} ({took:.1f} s)")
        problems += bad
    colour = {"waveshare-rp2350-touch-lcd-28": "steady, then blinking",
              "waveshare-rp2350-lcd-147": "blue, then green"}[args.board]
    for image, marker, seconds in IMAGES:
        print(f"5. Next image: {image}. Look at {light} while it runs and at the end: {colour} when it passes.")
        ser, bad = run_image(ser, image, marker, seconds, args.board, args.arch)
        problems += bad
        if ser is None:
            return 1
    print("6. Last check, `fault irqstack` on the clauses image: the board resets by itself within 20 s.")
    ser, _ = reset_through(ser, b"fault irqstack\r", FAULT_DEADLINE_S)
    report = read_report(ser, "image conformance", FAULT_DEADLINE_S)
    log = Path(f"{log_prefix(args.arch)}-irqstack.log")
    log.write_text(report)
    seen = "FAULT REPORT" if "=== FAULT REPORT ===" in report else "HANG REPORT" if "=== HANG REPORT ===" in report else None
    print(f"irqstack: {seen or 'NO REPORT'} (log {log}; either report is an expected answer)")
    if seen is None:
        problems.append("no report after fault irqstack")
    ser.write(b"bootsel\r")
    print("bootsel sent: the drive RP2350 should appear with no key pressed.")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
