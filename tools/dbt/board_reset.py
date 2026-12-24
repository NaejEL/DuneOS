"""RESET-01 — take a running DuneOS board (native USB, 303a:4dae) to download
mode or through a plain reboot, from the PC.

Two attempts, in order: the shell command (`reboot download` / `reboot`), then
the 1200-baud touch (2400 for a plain reboot) that the kernel's TinyUSB task
answers even when the shell is blocked (kernel `usb_touch.c`). Every side effect
goes through an injectable seam, so the flow is tested without pyserial or a board.
"""
import re
import sys
import time
from dataclasses import dataclass

from . import serial_ports as SP

SHELL_RATE = 115200
TOUCH_RATE_DOWNLOAD = 1200
TOUCH_RATE_REBOOT = 2400
SHELL_WAIT_S = 3.0
ENUM_WAIT_S = 20.0
HANDSHAKE_TRIES = 5
HANDSHAKE_TRY_S = 1.0
REPLY_WAIT_S = 1.5
REFUSAL = "cannot pass arguments"
_PROMPT_TAIL = re.compile(r"\[[^\]\n]*\]\$ $")
POLL_S = SP.REENUM_POLL_S

_DOCS_HINT = ("See docs/user/flashing.md, \"If the board seems frozen\", for the "
              "recovery steps documented for your board.")


class ResetError(Exception):
    pass


def _open_serial(device: str, rate: int):
    import serial
    return serial.Serial(device, rate, timeout=0.2, write_timeout=1.0)


@dataclass
class Seams:
    list_records: object = None
    serial_factory: object = None
    sleep: object = None
    monotonic: object = None
    say: object = None

    def __post_init__(self):
        self.list_records = self.list_records or SP.list_records
        self.serial_factory = self.serial_factory or _open_serial
        self.sleep = self.sleep or time.sleep
        self.monotonic = self.monotonic or time.monotonic
        self.say = self.say or print


def _listen(ser, window: float, seams: Seams) -> str:
    """Whatever the port returns for `window` seconds; a port that goes away ends it."""
    deadline = seams.monotonic() + window
    got = b""
    while True:
        try:
            chunk = ser.read(256)
        except OSError:
            break
        got += chunk or b""
        if seams.monotonic() >= deadline:
            break
        if not chunk:
            seams.sleep(0.05)
    return got.decode("utf-8", "replace")


def shell_command(device: str, command: str, seams: Seams) -> str:
    """Type `command` at the board's shell, at a rate that is no touch trigger.

    The usb_shell discards every byte it receives for about 2 s after it starts, while
    the CDC port is already there: a carriage return is sent until the prompt comes back, so the
    command is never typed into that window. Prints what was sent and what came back
    and returns the shell's reply to the command."""
    ser = seams.serial_factory(device, SHELL_RATE)
    transcript: list[tuple[str, str]] = []

    def hear(text: str) -> None:
        transcript.extend(("<", ln) for ln in text.splitlines() if ln.strip())

    reply = ""
    try:
        ready = False
        for _ in range(HANDSHAKE_TRIES):
            ser.write(b"\r")
            transcript.append((">", "\\r"))
            heard = _listen(ser, HANDSHAKE_TRY_S, seams)
            hear(heard)
            if _PROMPT_TAIL.search(heard):
                ready = True
                break
        if not ready:
            transcript.append(("!", "no prompt came back; sending the command anyway"))
        ser.write(command.encode() + b"\r")
        transcript.append((">", command))
        reply = _listen(ser, REPLY_WAIT_S, seams)
        hear(reply)
    finally:
        seams.say(f"  Shell transcript on {device} (> sent, < received):")
        for mark, line in transcript:
            seams.say(f"    {mark} {line}")
        try:
            ser.close()
        except OSError:
            pass
    return reply


def touch(device: str, rate: int, seams: Seams) -> None:
    """Open at `rate`, raise DTR, drop it, close: the kernel resets on the drop."""
    ser = seams.serial_factory(device, rate)
    try:
        ser.dtr = True
        ser.dtr = False
    finally:
        ser.close()


EN_RESET_S = 0.2


# Silicon Labs CP210x, WCH CH340/CH341 and FTDI: the USB-UART bridges on the boards' DTR/RTS lines.
BRIDGE_VIDS = frozenset({0x10C4, 0x1A86, 0x0403})


def needs_en_reset(record: SP.PortRecord | None) -> bool:
    """A USB-UART bridge wires DTR/RTS to EN and IO0, and nothing else resets the board. A
    native-USB class either resets by itself or must not be touched, and a port whose vendor
    is no known bridge (an unknown Espressif PID included) is left alone."""
    return record is not None and record.vid in BRIDGE_VIDS


def en_reset(ser, sleep=time.sleep) -> None:
    """Pulse EN through the bridge with IO0 released: DTR low, RTS high, RTS low."""
    ser.dtr = False
    ser.rts = True
    sleep(EN_RESET_S)
    ser.rts = False


def _wait(pick, timeout: float, seams: Seams):
    deadline = seams.monotonic() + timeout
    while True:
        found = pick(seams.list_records())
        if found:
            return found
        if seams.monotonic() >= deadline:
            return None
        seams.sleep(POLL_S)


def _same_port(rec: SP.PortRecord, target: SP.PortRecord) -> bool:
    """Same physical USB port when both know it; the serial number is the same
    on every DuneOS board, so it only serves when no location is available."""
    here, there = SP.usb_port_path(rec.location), SP.usb_port_path(target.location)
    if here and there:
        return here == there
    return target.serial is None or rec.serial == target.serial


def _same_usb_path(rec: SP.PortRecord, target: SP.PortRecord) -> bool:
    here, there = SP.usb_port_path(rec.location), SP.usb_port_path(target.location)
    return bool(here and there and here == there)


def _rom(target: SP.PortRecord):
    """What a board offers esptool after `reboot download`: the ROM's own port (the ESP32-S3),
    or, on a board whose one connector is shared with USB-Serial-JTAG (the ESP32-P4), the
    USB-Serial-JTAG port, from which esptool resets the chip into the ROM itself. The latter
    counts only on the very USB port the board was on: two boards must never be mixed up."""
    def pick(records):
        for r in records:
            if r.cls == SP.CLASS_ROM and _same_port(r, target):
                return r
        return next((r for r in records
                     if r.cls == SP.CLASS_JTAG and _same_usb_path(r, target)), None)
    return pick


def _same_board(rec: SP.PortRecord, target: SP.PortRecord) -> bool:
    return rec.cls == SP.CLASS_CDC and _same_port(rec, target)


def _restarted(rec: SP.PortRecord, target: SP.PortRecord) -> bool:
    """A device on the board's port that is not the one we started from: a new
    USB device number, or a new tty name. Catches a drop faster than the poll."""
    if rec.devnum is not None and target.devnum is not None:
        return rec.devnum != target.devnum
    return rec.device != target.device


def _gone_then_back(target: SP.PortRecord, timeout: float, seams: Seams,
                    back_timeout: float | None = None):
    deadline = seams.monotonic() + timeout
    seen = {}

    def left(recs):
        boards = [r for r in recs if _same_board(r, target)]
        if not boards:
            return True
        if _restarted(boards[0], target):
            seen["back"] = boards[0]
            return True
        return None

    if not _wait(left, timeout, seams):
        return None
    if "back" in seen:
        return seen["back"]
    if back_timeout is None:
        back_timeout = max(deadline - seams.monotonic(), 0.0)
    return _wait(lambda recs: next((r for r in recs if _same_board(r, target)), None),
                 back_timeout, seams)


def _attempt(device: str, act, seams: Seams) -> str | None:
    try:
        act()
    except OSError as exc:
        return f"could not open {device} ({exc})"
    return None


def recover(target: SP.PortRecord, download: bool, seams: Seams | None = None):
    """Run the shell command, then the touch; return the record that appeared.

    The ROM download record for `download`, the returned CDC record otherwise.
    Raises ResetError when neither attempt worked.
    """
    seams = seams or Seams()
    device = target.device
    command = "reboot download" if download else "reboot"
    rate = TOUCH_RATE_DOWNLOAD if download else TOUCH_RATE_REBOOT
    if download:
        def await_result(timeout, back_timeout=None):
            return _wait(_rom(target), timeout, seams)
    else:
        def await_result(timeout, back_timeout=None):
            return _gone_then_back(target, timeout, seams, back_timeout)

    seams.say(f"  Sending `{command}` to the shell on {device}…")
    replies: list[str] = []
    problem = _attempt(
        device, lambda: replies.append(shell_command(device, command, seams)), seams)
    if problem:
        seams.say(f"  Shell command failed: {problem}")
    elif replies and REFUSAL in replies[0]:
        seams.say(f"  The shell refused to run `{command}` ({REFUSAL}, /tmp may be full): "
                  f"the command did not run.")
        problem = REFUSAL
    # The shell has SHELL_WAIT_S to make the CDC leave; the reboot that follows
    # gets the full enumeration budget, or a slow boot would be touched again.
    found = None if problem else await_result(SHELL_WAIT_S, ENUM_WAIT_S)
    if found:
        return found

    seams.say(f"  No answer from the shell; touching {device} at {rate} baud…")
    problem = _attempt(device, lambda: touch(device, rate, seams), seams)
    if problem:
        raise ResetError(f"ERROR: both attempts failed on {device}: the shell "
                         f"command `{command}` and the {rate}-baud touch ({problem}).\n"
                         f"  {_DOCS_HINT}")
    found = await_result(ENUM_WAIT_S)
    if found:
        return found
    wanted = ("ROM download port (303a:0009) or USB-Serial-JTAG port (303a:1001)"
              if download else "board's CDC port")
    raise ResetError(f"ERROR: the {wanted} did not appear after both attempts on "
                     f"{device}: the shell command `{command}` and the {rate}-baud "
                     f"touch.\n  The shell and the TinyUSB task may both be stuck, or the port changed; list the ports with your OS and retry with --port. "
                     f"{_DOCS_HINT}")


def ensure_flashable(res: SP.Resolution, seams: Seams | None = None) -> SP.Resolution:
    """`res` unchanged unless it is a running DuneOS CDC; that one is taken to
    download mode and the ROM device it becomes is returned instead."""
    if res.cls != SP.CLASS_CDC or not res.device or res.record is None:
        return res
    seams = seams or Seams()
    for note in res.notes:
        seams.say(f"  {note}")
    try:
        rom = recover(res.record, True, seams)
    except ResetError as exc:
        sys.exit(str(exc))
    seams.say(f"  ROM download port: {rom.device}")
    return SP.resolve_port([rom], rom.device, None, None)


def _nothing_to_do(res: SP.Resolution) -> str:
    if res.cls == SP.CLASS_JTAG:
        return (f"ERROR: {res.device} is a USB-Serial-JTAG board; esptool resets "
                f"it, `dbt reboot` has nothing to do.")
    if res.cls == SP.CLASS_ROM:
        return (f"ERROR: {res.device} is already in ROM download mode; esptool "
                f"resets it, `dbt reboot` has nothing to do.")
    return ("ERROR: no running DuneOS board (303a:4dae) found; `dbt reboot` only "
            "reaches a board that is running DuneOS over native USB.")


def cmd_reboot(args, seams: Seams | None = None) -> None:
    """`dbt reboot [--download] [--port P]` for a running DuneOS CDC board."""
    res = SP.resolve(getattr(args, "port", None), getattr(args, "usb", None))
    if res.refusal:
        sys.exit(res.refusal)
    if res.cls != SP.CLASS_CDC or res.record is None:
        sys.exit(_nothing_to_do(res))
    seams = seams or Seams()
    if getattr(args, "download", False):
        ensure_flashable(res, seams)
        return
    for note in res.notes:
        seams.say(f"  {note}")
    try:
        back = recover(res.record, False, seams)
    except ResetError as exc:
        sys.exit(str(exc))
    seams.say(f"  Board rebooted; CDC port: {back.device}")
    if getattr(args, "wait_prompt", False):
        from . import shell
        try:
            device = shell.wait_after_reboot(back, seams)
        except shell.ShellError as exc:
            print(str(exc), file=sys.stderr)
            sys.exit(exc.code)
        seams.say(f"  Shell prompt answered on {device}")
