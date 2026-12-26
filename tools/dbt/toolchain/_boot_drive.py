"""The USB drive of the RP2350's boot ROM: which board's, and how a running board is sent to it.

A board that runs DuneOS says its name in its USB product string, so two different boards can stay plugged in. The
drive says nothing: only its USB port tells whose it is.
"""
import os
import re
import sys
import time
from dataclasses import dataclass
from pathlib import Path

from .. import serial_ports

LABEL = "RP2350"
BARE_NAME = "DuneOS bare image"    # platform/pico_sdk/bare_usb.c: it does not say on which board it runs
TOUCH_RATE_DOWNLOAD = 1200   # duneos/usb_touch.h
KEYS = ("Hold BOOT, press and release RESET, then release BOOT, and let the desktop mount the drive "
        "(docs/dev/rp2350-recovery.md).")


class Refusal(Exception):
    """Why no board was chosen, for the person at the PC."""


@dataclass(frozen=True)
class Board:
    device: str
    usb: str | None
    name: str | None


@dataclass(frozen=True)
class Drive:
    path: Path
    usb: str | None


def drives(mounts: str | None = None, sys_block: Path = Path("/sys/dev/block")) -> list[Drive]:
    """The mounted boot drives, with the USB port of each where the system tells it."""
    if mounts is None:
        try:
            mounts = Path("/proc/self/mounts").read_text()
        except OSError:
            mounts = ""
    found = []
    for line in mounts.splitlines():
        path = Path(line.split(" ")[1].replace("\\040", " ")) if line.count(" ") > 2 else None
        if path is None or not re.fullmatch(LABEL + r"\d?", path.name) or not (path / "INFO_UF2.TXT").exists():
            continue
        found.append(Drive(path, _usb_of(path, sys_block)))
    if not found:
        volume = Path("/Volumes") / LABEL
        if (volume / "INFO_UF2.TXT").exists():
            found.append(Drive(volume, None))
    return found


def _usb_of(path: Path, sys_block: Path) -> str | None:
    try:
        dev = os.stat(path).st_dev
        where = os.path.realpath(sys_block / f"{os.major(dev)}:{os.minor(dev)}")
    except OSError:
        return None
    ports = re.findall(r"/(\d+-[\d.]+):\d", where)
    return ports[-1] if ports else None


def boards() -> list[Board]:
    return [Board(p.device, serial_ports.usb_port_path(p.location), p.product) for p in serial_ports._comports()
            if (p.vid, p.pid) == serial_ports.RP2350_CDC]


def _describe(found) -> str:
    return "\n".join(f"    {getattr(f, 'device', None) or f.path}  usb {f.usb or '?'}"
                     + (f"  {f.name}" if getattr(f, "name", None) else "") for f in found)


def choose(running: list[Board], mounted: list[Drive], board_name: str, port: str | None = None,
           usb: str | None = None) -> Drive | Board:
    """The drive to write, or the running board to send there first."""
    if port:
        named = [b for b in running if os.path.realpath(b.device) == os.path.realpath(port)]
        if not named:
            raise Refusal(f"{port} is not an RP2350 that runs DuneOS. Attached:\n" + (_describe(running) or "    none"))
        usb = usb or named[0].usb
        running = named
    if usb:
        running = [b for b in running if b.usb == usb]
        mounted = [d for d in mounted if d.usb == usb]
        if not running and not mounted:
            raise Refusal(f"no RP2350 on USB port {usb}, neither its boot drive nor a running DuneOS. {KEYS}")
    if len(mounted) > 1:
        raise Refusal(f"{len(mounted)} boot drives are mounted; choose with --usb:\n" + _describe(mounted))
    if mounted:
        return mounted[0]
    named_by_hand = bool(port or usb)
    mine = [b for b in running if b.name == board_name or (named_by_hand and b.name == BARE_NAME)]
    if len(mine) == 1:
        return mine[0]
    if len(mine) > 1:
        raise Refusal(f"{len(mine)} boards run DuneOS as {board_name}; choose with --port or --usb:\n" + _describe(mine))
    if running:
        raise Refusal(f"this image is for {board_name}, and the board attached is another:\n" + _describe(running)
                      + "\n  A board that runs a bare image does not say which it is: name it with --port or --usb."
                      f"\n  To write another board all the same, put it on its boot drive. {KEYS}")
    raise Refusal(f"no boot drive is mounted and no RP2350 runs DuneOS. {KEYS}")


def send_to_drive(board: Board, seams) -> None:
    """The 1200-baud touch for DuneOS; the bare image takes a typed command instead."""
    from .. import board_reset
    if board.name != BARE_NAME:
        board_reset.touch(board.device, TOUCH_RATE_DOWNLOAD, seams)
        return
    ser = seams.serial_factory(board.device, 115200)
    try:
        ser.dtr = True
        ser.write(b"\rbootsel\r")
        ser.flush()
    finally:
        ser.close()


def find(board_name: str, port: str | None = None, usb: str | None = None, wait_s: float = 30.0) -> Drive:
    """The mounted drive to copy to, sending the board there first when it runs DuneOS."""
    chosen = choose(boards(), drives(), board_name, port, usb)
    if isinstance(chosen, Drive):
        return chosen
    from .. import board_reset
    print(f"  sending {chosen.name or 'the board'} on {chosen.device} to its boot drive", flush=True)
    try:
        send_to_drive(chosen, board_reset.Seams())
    except OSError as exc:
        # The port goes away under the close that follows the touch: that is the board leaving.
        print(f"  ({exc})", file=sys.stderr)
    end = time.monotonic() + wait_s
    while time.monotonic() < end:
        for d in drives():
            if d.usb == chosen.usb or d.usb is None:
                return d
        time.sleep(0.3)
    raise Refusal(f"the board on USB port {chosen.usb} was asked for its boot drive, and none was mounted within "
                  f"{wait_s:.0f} s: mount the drive named {LABEL} and run the command again. {KEYS}")


START_S = 25.0       # the ROM restarts on the last block; the kernel's USB is there two seconds later


def wait_for_start(drive: Drive, before: list[Board], look=None, wait_s: float = START_S, seams=None) -> Board | None:
    """The board that came back as DuneOS after a copy, None when it did not. The ROM leaves its drive only once every
    block has arrived, so a copy that was cut leaves the board there."""
    from .. import board_reset
    seams, look = seams or board_reset.Seams(), look or boards
    known = {b.device for b in before}
    end = seams.monotonic() + wait_s
    while seams.monotonic() < end:
        for b in look():
            if b.usb == drive.usb if drive.usb else b.device not in known:
                return b
        seams.sleep(0.3)
    return None
