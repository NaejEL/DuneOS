"""SHOTS-01 — `dbt screenshot`: a real capture of a board's screen, as a PNG.

The board writes a `.shot` file (16-byte header, RGB565 pixels; ADR 061, format in
docs/dev/screenshots.md) with its `shot` command. This module drives that command
over the serial shell, pulls the file through the SD target layer, and converts it
with `zlib` and `struct` only. Every side effect goes through an injectable seam,
so the flow is tested without a board.
"""
import re
import struct
import sys
import time
import zlib
from array import array
from dataclasses import dataclass
from pathlib import Path

from . import serial_ports as SP
from . import board_reset

MAGIC = b"DSHT"
VERSION = 1
FMT_RGB565 = 1
ORDER_LE = 0
ORDER_BE = 1
HEADER_SIZE = 16
FLAG_MIRROR = 0x0001

SHELL_RATE = board_reset.SHELL_RATE
SHOT_TIMEOUT_S = 15.0
# `shot NAME` first waits for the mirror to go quiet (up to 20 s on the board).
SHOT_TAKE_TIMEOUT_S = 40.0
RUN_TIMEOUT_S = 10.0
DEFAULT_DELAY_S = 3.0
DEFAULT_STEM = "screen"
SD_PREFIX = "/sd/"
_SHOT_PATH = re.compile(r"/sd/shots/([A-Za-z0-9_-]+-[0-9]+\.shot)$")

_ANY = re.compile(r"(?:^|\s)shot: (\S.*?)\s*$")


class ShotError(Exception):
    pass


@dataclass(frozen=True)
class Shot:
    width: int
    height: int
    byte_order: int
    rotation: int
    flags: int
    pixels: bytes


def parse(data: bytes) -> Shot:
    if len(data) < HEADER_SIZE:
        raise ShotError(f"truncated header: {len(data)} bytes, need {HEADER_SIZE}")
    magic, version, fmt, order, rotation, width, height, flags, _res = \
        struct.unpack("<4sBBBBHHHH", data[:HEADER_SIZE])
    if magic != MAGIC:
        raise ShotError(f"bad magic {magic!r}, want {MAGIC!r}")
    if version != VERSION:
        raise ShotError(f"unsupported version {version}, want {VERSION}")
    if fmt != FMT_RGB565:
        raise ShotError(f"unsupported pixel format {fmt}, want {FMT_RGB565} (RGB565)")
    if order not in (ORDER_LE, ORDER_BE):
        raise ShotError(f"bad byte order {order}, want 0 or 1")
    if rotation > 3:
        raise ShotError(f"bad rotation {rotation}, want 0..3")
    if width == 0 or height == 0:
        raise ShotError(f"zero dimension {width}x{height}")
    want = HEADER_SIZE + width * height * 2
    if len(data) != want:
        raise ShotError(f"size mismatch: {len(data)} bytes, want {want} "
                        f"for {width}x{height}")
    return Shot(width, height, order, rotation, flags, data[HEADER_SIZE:])


_LUT5 = [(v << 3) | (v >> 2) for v in range(32)]
_LUT6 = [(v << 2) | (v >> 4) for v in range(64)]


def rgb565(value: int) -> bytes:
    return bytes((_LUT5[value >> 11], _LUT6[(value >> 5) & 0x3F], _LUT5[value & 0x1F]))


def decode(shot: Shot) -> list[list[bytes]]:
    """Rows of 3-byte RGB pixels, as stored (before rotation)."""
    values = array("H")
    values.frombytes(shot.pixels)
    native = ORDER_LE if sys.byteorder == "little" else ORDER_BE
    if shot.byte_order != native:
        values.byteswap()
    memo: dict[int, bytes] = {}
    rows = []
    for y in range(shot.height):
        row = []
        for v in values[y * shot.width:(y + 1) * shot.width]:
            px = memo.get(v)
            if px is None:
                px = memo[v] = rgb565(v)
            row.append(px)
        rows.append(row)
    return rows


def rotate(rows: list[list[bytes]], quarters: int) -> list[list[bytes]]:
    for _ in range(quarters % 4):
        rows = [list(r) for r in zip(*rows[::-1])]
    return rows


def crop(rows: list[list[bytes]], x: int, y: int, w: int, h: int) -> list[list[bytes]]:
    height = len(rows)
    width = len(rows[0]) if rows else 0
    if w <= 0 or h <= 0 or x < 0 or y < 0 or x + w > width or y + h > height:
        raise ShotError(f"crop {x},{y},{w},{h} is outside the {width}x{height} image")
    return [r[x:x + w] for r in rows[y:y + h]]


def scale(rows: list[list[bytes]], factor: int) -> list[list[bytes]]:
    if factor == 1:
        return rows
    out = []
    for r in rows:
        wide = [px for px in r for _ in range(factor)]
        out.extend(list(wide) for _ in range(factor))
    return out


def _chunk(kind: bytes, body: bytes) -> bytes:
    return (struct.pack(">I", len(body)) + kind + body
            + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))


def encode_png(rows: list[list[bytes]]) -> bytes:
    height = len(rows)
    width = len(rows[0])
    raw = b"".join(b"\x00" + b"".join(r) for r in rows)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr)
            + _chunk(b"IDAT", zlib.compress(raw, 9)) + _chunk(b"IEND", b""))


def convert(data: bytes, factor: int = 1,
            region: tuple[int, int, int, int] | None = None) -> bytes:
    shot = parse(data)
    rows = rotate(decode(shot), shot.rotation)
    if region:
        rows = crop(rows, *region)
    return encode_png(scale(rows, factor))


def parse_crop(text: str) -> tuple[int, int, int, int]:
    try:
        x, y, w, h = (int(p) for p in text.split(","))
    except ValueError:
        raise ShotError(f"--crop wants X,Y,W,H as four integers, got '{text}'") from None
    return x, y, w, h


# ---------------------------------------------------------------------------
# Online capture
# ---------------------------------------------------------------------------

@dataclass
class Seams:
    resolve_port: object = None
    serial_factory: object = None
    open_target: object = None
    sleep: object = None
    monotonic: object = None
    say: object = None

    def __post_init__(self):
        from . import sdtarget
        self.resolve_port = self.resolve_port or SP.resolve
        self.serial_factory = self.serial_factory or board_reset._open_serial
        self.open_target = self.open_target or (
            lambda args: sdtarget.open_target(args, auto=True, must_exist=True))
        self.sleep = self.sleep or time.sleep
        self.monotonic = self.monotonic or time.monotonic
        self.say = self.say or print


def _send(ser, command: str) -> None:
    flush = getattr(ser, "reset_input_buffer", None)
    if flush:
        flush()
    ser.write(command.encode() + b"\r")


def _await_match(ser, seams: Seams, timeout: float, pattern):
    """The first match of `pattern` on a line of the board's output, or None on
    timeout. Echo of the typed command matches neither pattern in use."""
    deadline = seams.monotonic() + timeout
    buf = b""
    while True:
        chunk = ser.read(256)
        if chunk:
            buf += chunk
            *lines, buf = buf.split(b"\n")
            for raw in lines:
                m = pattern.search(raw.decode("utf-8", "replace").strip())
                if m:
                    return m
        else:
            if seams.monotonic() >= deadline:
                return None
            seams.sleep(0.01)
        if seams.monotonic() >= deadline:
            return None


def _await_reply(ser, seams: Seams, timeout: float) -> str | None:
    """The text after the first `shot: ` line, or None on timeout."""
    m = _await_match(ser, seams, timeout, _ANY)
    return m.group(1) if m else None


_RUN_REPLY = re.compile(r"^(\[\d+\] \d+|\S+: .+)$")
_JOB_LINE = re.compile(r"^\[\d+\] \d+$")


def _launch(ser, seams: Seams, app: str) -> None:
    """`APP > /dev/null 2>&1 &`, and the shell's answer. Anything but a job line
    `[N] PID` means the app did not start (`APP: not found`, `shell: too many
    jobs`): capturing would only photograph a blank screen."""
    line = f"{app} > /dev/null 2>&1 &"
    _send(ser, line)
    m = _await_match(ser, seams, RUN_TIMEOUT_S, _RUN_REPLY)
    if m is None:
        raise ShotError(f"no answer from `{line}` after {RUN_TIMEOUT_S:.0f} s")
    if not _JOB_LINE.match(m.group(1)):
        raise ShotError(f"`{line}` did not start the app: {m.group(1)}")


def _stem_of(path: str) -> str:
    return Path(path).name.removesuffix(".shot")


def _disarm(ser) -> None:
    """A capture that did not complete leaves the board armed, which slows every
    app (each drawn area is an SD write): put it back. Never raises."""
    try:
        _send(ser, "shot off")
    except Exception:
        pass


def capture(args, seams: Seams) -> tuple[bytes, str]:
    """Arm, optionally launch the app, take the capture and fetch it.
    Returns the file's bytes and its name stem (`snake-1`)."""
    res = seams.resolve_port(getattr(args, "port", None))
    if res.refusal:
        raise ShotError(res.refusal.removeprefix("ERROR: "))
    if not res.device:
        raise ShotError("no board serial port found; pass --port <device>")
    app = getattr(args, "app", None)
    stem = app or DEFAULT_STEM

    ser = seams.serial_factory(res.device, SHELL_RATE)
    armed = False
    try:
        _send(ser, "shot arm")
        reply = _await_reply(ser, seams, SHOT_TIMEOUT_S)
        if reply is None:
            raise ShotError(f"no answer from `shot arm` after {SHOT_TIMEOUT_S:.0f} s")
        if reply.startswith("error: "):
            raise ShotError(reply[len("error: "):])
        if reply != "armed":
            raise ShotError(f"unexpected answer from the board: shot: {reply}")
        armed = True
        if app:
            _launch(ser, seams, app)
            seams.sleep(args.delay)
        _send(ser, f"shot {stem}")
        reply = _await_reply(ser, seams, SHOT_TAKE_TIMEOUT_S)
        if reply is not None and reply.startswith("wrote "):
            armed = False
    finally:
        if armed:
            _disarm(ser)
        ser.close()

    if reply is None:
        raise ShotError(f"no answer from `shot {stem}` after {SHOT_TAKE_TIMEOUT_S:.0f} s")
    if reply.startswith("error: "):
        raise ShotError(reply[len("error: "):])
    m = re.match(r"wrote (\S+)$", reply)
    pm = _SHOT_PATH.match(m.group(1)) if m else None
    if not pm:
        raise ShotError(f"unexpected answer from the board: shot: {reply}")
    path = m.group(1)

    target = seams.open_target(args)
    try:
        try:
            data = target.get_file(path[len(SD_PREFIX):])
        except Exception as exc:
            raise ShotError(str(exc)) from exc
    finally:
        release = getattr(target, "release", None)
        if release:
            release()
    return data, _stem_of(path)


def cmd_screenshot(args, seams: Seams | None = None) -> None:
    try:
        region = parse_crop(args.crop) if args.crop else None
        if getattr(args, "from_file", None):
            src = Path(args.from_file)
            try:
                data = src.read_bytes()
            except OSError as exc:
                raise ShotError(f"cannot read {src}: {exc.strerror or exc}") from exc
            name = src.name.removesuffix(".shot")
        else:
            data, name = capture(args, seams or Seams())
        png = convert(data, args.scale, region)
    except ShotError as exc:
        sys.exit(f"ERROR: {exc}")

    out = Path(args.out) if args.out else Path(f"{name}.png")
    try:
        out.write_bytes(png)
    except OSError as exc:
        sys.exit(f"ERROR: cannot write {out}: {exc.strerror or exc}")
    print(f"Wrote {out}")
