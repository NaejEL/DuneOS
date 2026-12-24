"""The sending half of YMODEM batch, for `rb` on the board (SERIAL-RX-01).

It talks to anything with `write(bytes)` and `read(n)` (pyserial semantics: `read` returns
b"" when `timeout` seconds pass), so the same code runs against a board and against the
host build of `rb` on a pseudo-terminal. Every byte that is not a protocol answer is
ignored: the board's log lines reach the PC on the same line. Block numbers, lengths and
checksums keep the result right when a log line looks like an answer.
"""
import time
from dataclasses import dataclass, field

SOH, STX, EOT, ACK, NAK, CAN, SUB = 0x01, 0x02, 0x04, 0x06, 0x15, 0x18, 0x1A
CRC_REQ = ord("C")

BLOCK = 1024
SMALL = 128
HEADER_MAX = 128
RETRIES = 10
ANSWER_S = 3.0
START_S = 30.0
POLL_S = 0.05
TEXT_PEEK_S = 0.03


class SendError(Exception):
    """The receiver stopped answering or refused to go on."""


class Cancelled(SendError):
    """The receiver sent CAN: a refused name, a full card, too many errors on its side."""


def _crc_table():
    table = []
    for i in range(256):
        crc = i << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else crc << 1
        table.append(crc & 0xFFFF)
    return table


_CRC = _crc_table()


def crc16(data: bytes) -> int:
    crc = 0
    for b in data:
        crc = ((crc << 8) & 0xFFFF) ^ _CRC[(crc >> 8) ^ b]
    return crc


def block(seq: int, payload: bytes) -> bytes:
    """One CRC block; the payload is 128 or 1024 bytes."""
    head = STX if len(payload) == BLOCK else SOH
    crc = crc16(payload)
    return bytes([head, seq & 0xFF, ~seq & 0xFF]) + payload + bytes([crc >> 8, crc & 0xFF])


def header_payload(name: str, size: int) -> bytes:
    raw = name.encode("utf-8") + b"\0" + f"{size} 0".encode()
    width = SMALL if len(raw) < HEADER_MAX else BLOCK
    return raw.ljust(width, b"\0")


@dataclass
class BatchResult:
    sent: list = field(default_factory=list)       # names the receiver took to the last block
    failed: dict = field(default_factory=dict)     # name -> why
    blocks: int = 0
    resent: int = 0
    seconds: float = 0.0


def _is_text(b: int) -> bool:
    return 0x20 <= b < 0x7F or b in (0x0A, 0x0D)


class Sender:
    def __init__(self, port, progress=None, now=time.monotonic, sleep=time.sleep,
                 answer_s: float = ANSWER_S, retries: int = RETRIES):
        self.port = port
        self.progress = progress
        self.now = now
        self.sleep = sleep
        self.answer_s = answer_s
        self.retries = retries
        self.result = BatchResult()
        self._prev = 0
        self._started = False
        self._done = 0
        self._total = 0

    # ----- the line ------------------------------------------------------------

    def _read(self, timeout: float):
        self.port.timeout = timeout
        data = self.port.read(1)
        return data[0] if data else None

    def _c_alone(self, prev: int) -> bool:
        """A 'C' that is not a letter of a log line: the byte before it was not part of a
        word and nothing text-like follows it at once."""
        if prev and (chr(prev).isalnum() or prev in b"_-:."):
            return False
        nxt = self._read(TEXT_PEEK_S)
        if nxt is None:
            return True
        self._prev = nxt
        return not _is_text(nxt)

    def _wait(self, accept, timeout: float, strict: bool = True):
        """The first byte of `accept` within `timeout` s, else None. CAN CAN raises."""
        deadline = self.now() + timeout
        while True:
            left = deadline - self.now()
            if left <= 0:
                return None
            b = self._read(min(left, POLL_S * 4))
            if b is None:
                continue
            prev, self._prev = self._prev, b
            if b == CAN:
                nxt = self._read(0.3)
                if nxt == CAN:
                    raise Cancelled("the receiver cancelled the transfer")
                if nxt is not None:
                    self._prev = nxt
                continue
            if b not in accept:
                continue
            if b == CRC_REQ and strict and not self._c_alone(prev):
                continue
            return b

    def _drain(self) -> None:
        waiting = getattr(self.port, "in_waiting", 0)
        if waiting:
            self.port.timeout = 0
            self.port.read(waiting)

    # ----- blocks --------------------------------------------------------------

    def _send_reliably(self, frame: bytes, accept_nak=(NAK,), counted=True) -> None:
        """Send `frame` until the receiver ACKs it; resend on NAK or silence."""
        self._drain()
        for attempt in range(self.retries + 1):
            self.port.write(frame)
            if counted:
                self.result.blocks += 1
            answer = self._wait({ACK, *accept_nak}, self.answer_s)
            if answer == ACK:
                return
            self.result.resent += 1
        raise SendError("no answer from the receiver after "
                        f"{self.retries} resends")

    def _await_c(self, timeout: float, required: bool = True) -> None:
        """The receiver's 'C'. Only the first one of a batch must be certain; the ones after
        a header or a file are a nudge, and a log line may hide them: the block that follows
        is retried until it is ACKed, so an early block costs nothing."""
        if self._wait({CRC_REQ}, timeout, strict=required) is None and required:
            raise SendError("the receiver did not ask for the next file")

    def _send_file(self, name: str, data: bytes) -> None:
        self._send_reliably(block(0, header_payload(name, len(data))),
                            accept_nak=(NAK, CRC_REQ), counted=False)
        self._await_c(self.answer_s, required=False)
        seq = 1
        for off in range(0, len(data), BLOCK):
            chunk = data[off:off + BLOCK]
            width = SMALL if len(chunk) <= SMALL else BLOCK
            self._send_reliably(block(seq, chunk.ljust(width, b"\0")))
            seq = (seq + 1) & 0xFF
            self._done += len(chunk)
            if self.progress:
                self.progress(self._done, self._total)
        self._end_file()

    def _end_file(self) -> None:
        for attempt in range(self.retries + 1):
            self.port.write(bytes([EOT]))
            answer = self._wait({ACK, NAK}, self.answer_s)
            if answer == ACK:
                return
            if answer is None or attempt > 0:
                self.result.resent += 1
        raise SendError("the receiver did not acknowledge the end of the file")

    # ----- a batch -------------------------------------------------------------

    def wait_start(self, timeout: float) -> bool:
        """Whether the receiver asks for the first header within `timeout` s; the request is
        kept for send_batch."""
        self._started = self._wait({CRC_REQ}, timeout) is not None
        return self._started

    def send_batch(self, files, start_s: float = START_S) -> BatchResult:
        """`files` is a list of (name, bytes). The receiver is waiting for the first header
        ('C'); a file it refuses or loses ends the batch, and that file and the ones after
        it are named in `failed`."""
        started = self.now()
        self._total = sum(len(d) for _, d in files)
        self._done = 0
        index = 0
        try:
            for index, (name, data) in enumerate(files):
                if index == 0 and not self._started:
                    self._await_c(start_s)
                elif index:
                    self._await_c(self.answer_s, required=False)
                self._send_file(name, data)
                self.result.sent.append(name)
            index = len(files)
            if files:
                self._await_c(self.answer_s, required=False)
            elif not self._started:
                self._await_c(start_s)
            self._send_reliably(block(0, bytes(SMALL)), accept_nak=(NAK, CRC_REQ), counted=False)
        except SendError as exc:
            self._fail(files, index, str(exc))
            if not isinstance(exc, Cancelled):
                self._cancel()
        self.result.seconds = self.now() - started
        return self.result

    def _fail(self, files, index: int, why: str) -> None:
        for i, (name, _) in enumerate(files[index:]):
            self.result.failed[name] = why if i == 0 else "not sent: the batch stopped"

    def _cancel(self) -> None:
        try:
            self.port.write(bytes([CAN]) * 5)
        except OSError:
            pass
