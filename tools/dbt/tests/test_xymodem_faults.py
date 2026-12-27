"""dbt's YMODEM sender against the shipped receiver (lib/xymodem/xymodem.c, built for the host), both
real, on a line whose clock only moves when both sides wait: every answer of a transfer, then every
frame, is delayed, doubled, dropped or damaged in turn, and at random. A batch ends complete or is
reported failed; a file reported sent, or given its name by the receiver, holds the right bytes.
"""
import ctypes as C
import random
import shutil
import subprocess
import sys
import threading
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import xymodem as XM  # noqa: E402

XYM = REPO_ROOT / "lib" / "xymodem"
XYM_OK = 0
LATENCY_S = 0.005
BYTES_S = 11520.0

READ = C.CFUNCTYPE(C.c_int, C.c_void_p, C.POINTER(C.c_uint8), C.c_int, C.c_uint32)
WRITE = C.CFUNCTYPE(C.c_int, C.c_void_p, C.POINTER(C.c_uint8), C.c_int)
OPEN = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_char_p, C.c_int64)
PUT = C.CFUNCTYPE(C.c_int, C.c_void_p, C.POINTER(C.c_uint8), C.c_size_t)
COMMIT = C.CFUNCTYPE(C.c_int, C.c_void_p)
ABORT = C.CFUNCTYPE(None, C.c_void_p)


class CLine(C.Structure):
    _fields_ = [("ctx", C.c_void_p), ("read", READ), ("write", WRITE)]


class CFile(C.Structure):
    _fields_ = [("ctx", C.c_void_p), ("open", OPEN), ("write", PUT), ("commit", COMMIT), ("abort", ABORT)]


@pytest.fixture(scope="module")
def lib(tmp_path_factory):
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc:
        pytest.skip("no host C compiler")
    out = tmp_path_factory.mktemp("xym") / "xymodem.so"
    done = subprocess.run([cc, "-std=c17", "-O1", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared",
                           "-D_POSIX_C_SOURCE=200809L", f"-I{XYM / 'include'}", str(XYM / "xymodem.c"),
                           "-o", str(out)], capture_output=True, text=True)
    assert done.returncode == 0, done.stderr
    so = C.CDLL(str(out))
    so.xym_recv_batch.argtypes = [C.POINTER(CLine), C.POINTER(CFile), C.POINTER(C.c_int)]
    return so


class Wire:
    """Two one-way lines and one clock. `faults` maps (side, n) to what happens to the nth write of
    that side: ("delay", s), ("double", s), ("drop",) or ("damage",). Bytes never overtake others."""

    def __init__(self, faults):
        self.cv = threading.Condition()
        self.now = 0.0
        self.faults = faults
        self.queue = {"pc": [], "board": []}      # what is on its way to that side: [time, bytes]
        self.count = {"pc": 0, "board": 0}
        self.until = {"pc": None, "board": None}  # the deadline a waiting side is in
        self.gone = set()

    def _put(self, to, at, data):
        q = self.queue[to]
        q.append([max(at, q[-1][0] if q else 0.0), data])

    def write(self, side, data):
        to = "board" if side == "pc" else "pc"
        with self.cv:
            n = self.count[side]
            self.count[side] += 1
            kind, *arg = self.faults.get((side, n), ("ok",))
            at = self.now + LATENCY_S + len(data) / BYTES_S
            if kind == "damage":
                middle = len(data) // 2
                data = data[:middle] + bytes([data[middle] ^ 0x41]) + data[middle + 1:]
            if kind != "drop":
                self._put(to, at + (arg[0] if kind == "delay" else 0), data)
            if kind == "double":
                self._put(to, at + arg[0], data)
            self.cv.notify_all()

    def ready(self, side):
        return sum(len(d) for t, d in self.queue[side] if t <= self.now)

    def _next(self, side):
        q = self.queue[side]
        return min(self.until[side], q[0][0]) if q else self.until[side]

    def read(self, side, n, timeout):
        other = "board" if side == "pc" else "pc"
        with self.cv:
            self.until[side] = self.now + timeout
            try:
                while True:
                    out = b""
                    q = self.queue[side]
                    while q and q[0][0] <= self.now and len(out) < n:
                        take = n - len(out)
                        out += q[0][1][:take]
                        q[0][1] = q[0][1][take:]
                        if not q[0][1]:
                            q.pop(0)
                    if out or self.now >= self.until[side]:
                        return out
                    if other not in self.gone and (self.until[other] is None or self._next(other) <= self.now):
                        self.cv.wait(20)
                        continue
                    self.now = min(self._next(s) for s in (side, other) if s not in self.gone)
                    self.cv.notify_all()
            finally:
                self.until[side] = None

    def leave(self, side):
        with self.cv:
            self.gone.add(side)
            self.cv.notify_all()


class Port:
    def __init__(self, wire):
        self.wire = wire
        self.timeout = 0.0

    def write(self, data):
        self.wire.write("pc", bytes(data))

    def read(self, n=1):
        return self.wire.read("pc", n, self.timeout or 0.0)

    @property
    def in_waiting(self):
        with self.wire.cv:
            return self.wire.ready("pc")


class Board(threading.Thread):
    """The receiver, writing its files in memory."""

    def __init__(self, lib, wire):
        super().__init__(daemon=True)
        self.lib, self.wire = lib, wire
        self.files, self.name, self.data, self.status = {}, None, b"", None

    def run(self):
        w = self.wire

        def rd(_c, buf, n, ms):
            got = w.read("board", n, ms / 1000.0)
            C.memmove(buf, got, len(got))
            return len(got)

        def wr(_c, buf, n):
            w.write("board", C.string_at(buf, n))
            return n

        def opn(_c, name, _size):
            self.name, self.data = name.decode(), b""
            return 0

        def put(_c, buf, n):
            self.data += C.string_at(buf, n)
            return 0

        def commit(_c):
            self.files[self.name] = self.data
            return 0

        line = CLine(None, READ(rd), WRITE(wr))
        side = CFile(None, OPEN(opn), PUT(put), COMMIT(commit), ABORT(lambda _c: None))
        done = C.c_int(0)
        self.status = self.lib.xym_recv_batch(C.byref(line), C.byref(side), C.byref(done))
        w.leave("board")


def _bytes(seed, n):
    return random.Random(seed).randbytes(n)


SMALL_BATCH = [("a.bin", _bytes(1, 610)), ("empty", b""), ("b.bin", _bytes(2, 610)), ("c.bin", _bytes(3, 2500))]


def transfer(lib, files, faults):
    wire = Wire(faults)
    board = Board(lib, wire)
    board.start()
    result = XM.Sender(Port(wire), now=lambda: wire.now).send_batch(files)
    wire.leave("pc")
    board.join(30)
    assert not board.is_alive(), f"{faults}: the receiver never ended"
    want = dict(files)
    for name, data in board.files.items():
        assert want.get(name) == data, f"{faults}: {name!r} was given its name with other bytes"
    for name in result.sent:
        assert board.files.get(name) == want[name], f"{faults}: {name} is reported sent and is not there"
    assert sorted([*result.sent, *result.failed]) == sorted(want), f"{faults}: a file has no verdict"
    return result, board, wire


def _steps(lib):
    _, _, wire = transfer(lib, SMALL_BATCH, {})
    return dict(wire.count)


def test_a_clean_line_repeats_nothing(lib):
    result, board, wire = transfer(lib, SMALL_BATCH, {})
    assert not result.failed and result.resent == 0 and board.status == XYM_OK
    assert wire.now < 5


ONE_FAULT = [("drop",), ("double", 0.0), ("double", 0.02), ("double", 0.2), ("double", 1.0), ("double", 3.0),
             ("delay", 0.4), ("delay", 1.9), ("delay", 2.5), ("delay", 4.0), ("delay", 7.0)]


@pytest.mark.parametrize("fault", ONE_FAULT, ids=lambda f: "-".join(map(str, f)))
@pytest.mark.parametrize("side", ["board", "pc"])
def test_one_fault_at_any_step_still_ends_complete(lib, side, fault):
    bad = {}
    for n in range(_steps(lib)[side]):
        result, _, _ = transfer(lib, SMALL_BATCH, {(side, n): fault})
        if result.failed:
            bad[n] = result.failed
    assert not bad


def test_one_damaged_frame_or_answer_still_ends_complete(lib):
    bad = {}
    for side, count in _steps(lib).items():
        for n in range(count):
            result, _, _ = transfer(lib, SMALL_BATCH, {(side, n): ("damage",)})
            if result.failed:
                bad[side, n] = result.failed
    assert not bad


def test_a_line_that_is_slow_all_along_ends_complete(lib):
    """The loaded PC: the answers late, by more than the receiver's patience and the sender's."""
    bad = {}
    for late in (0.5, 1.5, 2.2, 3.0, 4.0, 5.0):
        faults = {("board", n): ("delay", late * (n % 3) / 2) for n in range(4000)}
        result, _, _ = transfer(lib, SMALL_BATCH, faults)
        if result.failed:
            bad[late] = result.failed
    assert not bad


def test_many_faults_never_give_altered_bytes_and_a_success(lib):
    files = [*SMALL_BATCH, ("wrap.bin", _bytes(4, 256 * 1024 + 300)), ("d.bin", _bytes(5, 100))]
    complete = 0
    for seed in range(400):
        rng = random.Random(seed)
        batch = files if seed % 40 == 0 else SMALL_BATCH
        rate = rng.choice((0.03, 0.1, 0.25))
        faults = {}
        for side in ("board", "pc"):
            for n in range(1500):
                if rng.random() < rate:
                    faults[side, n] = rng.choice([("drop",), ("damage",), ("double", rng.random() * 4),
                                                  ("delay", rng.random() * 8)])
        result, _, _ = transfer(lib, batch, faults)
        complete += not result.failed
    print(f"{complete} of 400 complete")
    assert complete > 350


def _receive(lib, frames):
    """The receiver against frames sent one after the other whatever it answers."""
    wire = Wire({})
    board = Board(lib, wire)
    board.start()
    port, answers = Port(wire), []
    for frame in frames:
        port.write(frame)
        port.timeout = 0.5
        got = b""
        while more := port.read(16):
            got += more
        answers.append(got.lstrip(b"C") if not answers else got)
    wire.leave("pc")
    board.join(30)
    return board, answers


EOT, ACK, NAK = bytes([XM.EOT]), bytes([XM.ACK]), bytes([XM.NAK])
A, B = bytes(range(256)) * 4, bytes(1024)


def _header(name, size):
    return XM.block(0, XM.header_payload(name, size))


def test_the_next_files_header_is_no_repeat_of_the_open_ones(lib):
    board, answers = _receive(lib, [_header("a", 1024), _header("a", 1024), _header("b", 1024),
                                    XM.block(1, B), EOT, EOT])
    assert answers[:2] == [ACK + b"C"] * 2
    assert board.status != XYM_OK and board.files == {}


def test_a_block_past_the_end_of_the_file_is_not_dropped_in_silence(lib):
    board, _ = _receive(lib, [_header("a", 1024), XM.block(1, A), XM.block(2, B), EOT, EOT])
    assert board.status != XYM_OK and board.files == {}


def test_an_eot_inside_a_broken_block_ends_nothing(lib):
    broken = EOT + bytes(200)
    board, answers = _receive(lib, [_header("a", 2048), XM.block(1, A), broken, broken, XM.block(2, A),
                                    EOT, EOT, XM.block(0, bytes(128))])
    assert answers[1:7] == [ACK, NAK, NAK, ACK, NAK, ACK + b"C"]
    assert board.status == XYM_OK and board.files == {"a": A + A}
