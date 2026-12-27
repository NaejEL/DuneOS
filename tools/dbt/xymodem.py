"""The sending half of YMODEM batch, for `rb` on the board (SERIAL-RX-01).

It talks to anything with `write(bytes)` and `read(n)` (pyserial semantics: `read` returns
b"" when `timeout` seconds pass), so the same code runs against a board and against the
host build of `rb` on a pseudo-terminal. Every byte that is not a protocol answer is
ignored: the board's log lines reach the PC on the same line. Block numbers, lengths and
checksums keep the result right when a log line looks like an answer.

An answer says nothing of the frame it is for, so a frame sent twice may bring two of them, and
an ACK left over would be taken for the next frame's: the two sides then stay one step apart.
After a repeat the sender therefore reads the line until nothing is left (`_settle`). The end of
a file is where a step too many would lose one: it takes the NAK, then the ACK and the 'C' that two
EOTs bring, each in time, or the ACK of an EOT sent on a settled line.
"""
import time
from dataclasses import dataclass, field

SOH, STX, EOT, ACK, NAK, CAN, SUB = 0x01, 0x02, 0x04, 0x06, 0x15, 0x18, 0x1A
CRC_REQ = ord("C")

BLOCK = 1024
SMALL = 128
HEADER_MAX = 128
RETRIES = 10
ANSWER_S = 6.0         # over the 2 s of silence after which the receiver asks again by itself
SILENT_MAX = 5         # answers in a row that never came
QUIET_S = 0.5          # nothing more to come after a repeat, on a line that answers fast
SETTLE_MAX_S = 4.0     # with ANSWER_S, under the silence after which the receiver gives up
IDLE_S = 1.5           # what comes after so much silence is the receiver asking again (2 s), no answer
START_S = 30.0
POLL_S = 0.05
TEXT_PEEK_S = 0.03


class SendError(Exception):
    """The receiver stopped answering or refused to go on."""


class Cancelled(SendError):
    """The receiver sent CAN: a refused name, a full card, too many errors on its side."""


class Refused(SendError):
    """The receiver answered to the end, and never with an ACK."""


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
        self._ahead = None       # a byte read to judge the one before it, still to be handed out
        self._slowest = 0.0      # the longest a frame has waited for its first answer
        self._started = False
        self._at_header = False
        self._done = 0
        self._total = 0

    # ----- the line ------------------------------------------------------------

    def _read(self, timeout: float):
        if self._ahead is not None:
            b, self._ahead = self._ahead, None
            return b
        self.port.timeout = timeout
        data = self.port.read(1)
        return data[0] if data else None

    def _c_alone(self, prev: int) -> bool:
        """A 'C' that is not a letter of a log line: the byte before it was not part of a
        word and nothing text-like but more of them follows it at once."""
        if prev and (chr(prev).isalnum() or prev in b"_-:."):
            return False
        nxt = CRC_REQ
        while nxt == CRC_REQ:
            nxt = self._read(TEXT_PEEK_S)
        if nxt is None:
            return True
        self._ahead = nxt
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
                self._prev = 0          # a line that was quiet is no longer inside a word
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
        """What came before a new frame is no answer to it, but a CAN CAN still counts."""
        self._ahead = None
        waiting = getattr(self.port, "in_waiting", 0)
        if waiting:
            self.port.timeout = 0
            if bytes([CAN, CAN]) in self.port.read(waiting):
                raise Cancelled("the receiver cancelled the transfer")

    def _settle(self) -> None:
        """Read the answers that may still come, until none has for longer than one has taken so
        far. What the receiver sends by itself while it waits does not put the end off."""
        quiet = min(SETTLE_MAX_S, max(QUIET_S, 2 * self._slowest))
        last = self.now()
        until = last + quiet
        give_up = last + 10 * self.answer_s
        while (left := min(until, give_up) - self.now()) > 0:
            got = self._wait({ACK, NAK, CRC_REQ}, left)
            if got == ACK or (got is not None and self.now() - last < IDLE_S):
                until = self.now() + quiet
            last = self.now()

    def _ask(self, frame: bytes, accept) -> tuple:
        """Send `frame` and wait for one of `accept`: the answer, or None, and how long it took."""
        asked = self.now()
        self.port.write(frame)
        answer = self._wait(accept, self.answer_s)
        took = self.now() - asked if answer is not None else self.answer_s
        self._slowest = max(self._slowest, took)
        return answer, took

    # ----- blocks --------------------------------------------------------------

    def _send_reliably(self, frame: bytes, accept_nak=(NAK,), counted=True, before=None,
                       last=False) -> bool:
        """Send `frame` until the receiver ACKs it; resend on NAK or silence. `before` is the
        frame it follows, sent again when the receiver keeps refusing this one: it may be the one
        it lacks, and one it has is only ACKed. True when the line was settled after a repeat."""
        self._drain()
        silent = refused = 0
        for attempt in range(self.retries + 1):
            if counted:
                self.result.blocks += 1
            answer, _ = self._ask(frame, {ACK, *accept_nak})
            if answer == ACK:
                if attempt and not last:
                    self._settle()
                return attempt > 0
            self.result.resent += 1
            if answer is None:
                silent += 1
                if silent >= SILENT_MAX:
                    break
            else:
                refused += 1
                if refused == 2 and before is not None:
                    self._ask(before, {ACK, NAK})
                    self._settle()
        if answer is not None:
            raise Refused(f"the receiver refused a block {refused} times")
        raise SendError(f"no answer from the receiver after {attempt + 1} tries")

    def _await_c(self, timeout: float, required: bool = True) -> None:
        """The receiver's 'C'. Only the first one of a batch must be certain; the ones after
        a header or a file are a nudge, and a log line may hide them: the block that follows
        is retried until it is ACKed, so an early block costs nothing."""
        accept = {CRC_REQ} if required else {CRC_REQ, NAK}
        if self._wait(accept, timeout, strict=required) is None and required:
            raise SendError("the receiver did not ask for the next file")

    def _send_file(self, name: str, data: bytes) -> None:
        self._at_header = True
        before = block(0, header_payload(name, len(data)))
        if not self._send_reliably(before, accept_nak=(NAK, CRC_REQ), counted=False):
            self._await_c(self.answer_s, required=False)
        self._at_header = False
        seq = 1
        for off in range(0, len(data), BLOCK):
            chunk = data[off:off + BLOCK]
            width = SMALL if len(chunk) <= SMALL else BLOCK
            frame = block(seq, chunk.ljust(width, b"\0"))
            self._send_reliably(frame, before=before)
            before = frame
            seq = (seq + 1) & 0xFF
            self._done += len(chunk)
            if self.progress:
                self.progress(self._done, self._total)
        self._end_file()

    def _end_file(self) -> None:
        """The receiver refuses the first EOT and ACKs the next, once the file has its name; then
        it asks for a header ('C'), as after no block of data."""
        self._drain()
        eot = bytes([EOT])
        in_time, silent = True, 0
        for sent in range(1, self.retries + 2):
            self.result.resent += sent > 2
            answer, took = self._ask(eot, {NAK} if sent == 1 else {ACK, NAK})
            if in_time and sent <= 2 and took < IDLE_S:
                if answer == NAK and sent == 1:
                    continue
                if answer == ACK and self._wait({CRC_REQ}, IDLE_S, strict=False):
                    return
            elif answer == ACK and not in_time:
                self._settle()
                return
            in_time = False
            silent = silent + 1 if answer is None else 0
            if silent >= SILENT_MAX:
                break
            self._settle()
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
                self._send_file(name, data)
                self.result.sent.append(name)
            index = len(files)
            if not files and not self._started:
                self._await_c(start_s)
            self._at_header = True
            self._send_reliably(block(0, bytes(SMALL)), accept_nak=(NAK, CRC_REQ), counted=False,
                                last=True)
        except SendError as exc:
            self._fail(files, index, str(exc))
            # Silence after the empty header is its lost ACK; anything else puts the file before in doubt.
            if index and self._at_header and (index < len(files) or isinstance(exc, (Cancelled, Refused))):
                self.result.failed[self.result.sent.pop()] = "the receiver may still be in this file"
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
