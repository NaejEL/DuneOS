"""SERIAL-RX-01 AC3 and AC4: the receiver is the shipped `rb`/`rx` source built for the host and
run on a pseudo-terminal, the terminal the shell would have exported as TTY.

AC3: dbt's sender against it, with bytes flipped, lost and inserted in both directions and log
lines arriving from the board: every file is identical or reported failed, never different.
AC4: lrzsz's sx and sb against it (skipped, with the reason, when lrzsz is absent; CI installs it).
"""
import os
import pty
import random
import select
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import xymodem as XM  # noqa: E402

HOST = REPO_ROOT / "tests" / "host"
KINC = REPO_ROOT / "kernel" / "duneos_kernel" / "include"
XYM = REPO_ROOT / "lib" / "xymodem"
BIN = REPO_ROOT / "apps" / "system" / "bin"

LOG_LINE = b"I (1234) wifi: Connected, ACK C 192.168.4.1\r\n"


def _build(tmp_path_factory, which: str) -> Path:
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc:
        pytest.skip("no host C compiler")
    out = tmp_path_factory.mktemp(f"bin_{which}") / which
    done = subprocess.run(
        [cc, "-std=c17", "-O1", "-Wall", "-Wextra", "-Werror", "-D_POSIX_C_SOURCE=200809L",
         "-D_DEFAULT_SOURCE", "-Wno-format-truncation", "-Wno-unused-result",
         f"-I{KINC}", f"-I{REPO_ROOT / 'sdk' / 're' / 'include'}",
         '-DDUNEOS_EXEC_ARGS_PATH=(getenv("T_ARGS"))', "-Dapp_main=bin_main",
         f"-I{XYM / 'include'}", str(HOST / "bin_host_main.c"), str(BIN / which / f"{which}.c"),
         str(XYM / "xymodem.c"), str(XYM / "xym_posix.c"), str(XYM / "xym_tty.c"),
         "-o", str(out)],
        capture_output=True, text=True)
    assert done.returncode == 0, done.stderr
    return out


@pytest.fixture(scope="module")
def rb_exe(tmp_path_factory):
    return _build(tmp_path_factory, "rb")


@pytest.fixture(scope="module")
def rx_exe(tmp_path_factory):
    return _build(tmp_path_factory, "rx")


class Line:
    """A pty pair standing for the board's console: `slave` is the TTY the receiver opens."""

    def __init__(self):
        self.master, self.slave = pty.openpty()
        self.tty = os.ttyname(self.slave)

    def close(self):
        for fd in (self.master, self.slave):
            try:
                os.close(fd)
            except OSError:
                pass


def start_receiver(exe: Path, line: Line, cwd: Path, argv: list[str], tmp: Path):
    args = tmp / "args"
    args.write_text(f"{cwd}\n{len(argv)}\n" + "\n".join(argv) + "\n")
    env = dict(os.environ, T_ARGS=str(args), TTY=line.tty)
    return subprocess.Popen([str(exe)], env=env, stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)


class PtyPort:
    """What the sender needs of a serial port, over a pty master, with line errors."""

    def __init__(self, line: Line, rate: float = 0.0, seed: int = 1):
        self.fd = line.master
        self.rate = rate
        self.rng = random.Random(seed)
        self.timeout = 0.1

    def _damage(self, data: bytes) -> bytes:
        if not self.rate:
            return data
        out = bytearray()
        for b in data:
            if self.rng.random() >= self.rate:
                out.append(b)
                continue
            kind = self.rng.randrange(3)
            if kind == 0:
                out.append(b ^ self.rng.randrange(1, 256))
            elif kind == 2:
                out += bytes([b, self.rng.randrange(256)])
        return bytes(out)

    def write(self, data: bytes) -> None:
        data = self._damage(data)
        view = memoryview(data)
        while view:
            n = os.write(self.fd, view)
            view = view[n:]

    def read(self, n: int = 1) -> bytes:
        ready, _, _ = select.select([self.fd], [], [], self.timeout)
        if not ready:
            return b""
        try:
            data = os.read(self.fd, n)
        except OSError:
            return b""
        return self._damage(data)

    @property
    def in_waiting(self) -> int:
        ready, _, _ = select.select([self.fd], [], [], 0)
        return 4096 if ready else 0


def _tree(root: Path) -> dict[str, bytes]:
    rng = random.Random(7)
    files = {
        "empty.bin": b"",
        "one.bin": b"\x1a",
        "small.txt": b"hello over the serial line\n",
        "sub/data.bin": bytes(rng.randrange(256) for _ in range(5000)),
        "sub/deep/pad.bin": bytes([0x1A] * 300),
        "big.bin": bytes(rng.randrange(256) for _ in range(20000)),
    }
    for rel, data in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    return files


def _logs(line: Line, stop: threading.Event):
    while not stop.is_set():
        try:
            os.write(line.slave, LOG_LINE)
        except OSError:
            return
        stop.wait(0.05)


@pytest.mark.parametrize("rate", [0.0, 1e-5, 1e-4])
def test_dbts_sender_never_leaves_a_silently_different_file(rb_exe, tmp_path, rate):
    src, dest = tmp_path / "src", tmp_path / "card"
    src.mkdir()
    dest.mkdir()
    files = _tree(src)
    line = Line()
    stop = threading.Event()
    proc = start_receiver(rb_exe, line, dest, ["rb", "-y"], tmp_path)
    logger = threading.Thread(target=_logs, args=(line, stop), daemon=True)
    logger.start()
    try:
        sender = XM.Sender(PtyPort(line, rate, seed=int(rate * 1e6) + 3), answer_s=1.5)
        result = sender.send_batch(list(files.items()), start_s=20)
    finally:
        stop.set()
        logger.join(2)
        try:
            proc.wait(timeout=40)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        line.close()

    for rel, data in files.items():
        got = dest / rel
        if got.is_file():
            assert got.read_bytes() == data, f"{rel} differs and was not reported"
        assert rel in result.sent or rel in result.failed
    assert not list(dest.rglob("*.part"))
    assert len(result.sent) >= len(files) - 1, f"only {len(result.sent)} of {len(files)} arrived"
    for rel in result.sent:
        assert (dest / rel).read_bytes() == files[rel], f"{rel} was reported sent but differs"
    if rate == 0.0:
        assert not result.failed
        assert sorted(result.sent) == sorted(files)
        assert result.resent == 0


def test_a_refused_name_is_reported_and_nothing_is_written(rb_exe, tmp_path):
    dest = tmp_path / "card"
    dest.mkdir()
    line = Line()
    proc = start_receiver(rb_exe, line, dest, ["rb", "-y"], tmp_path)
    try:
        sender = XM.Sender(PtyPort(line), answer_s=1.5)
        result = sender.send_batch([("../escape.bin", b"x"), ("ok.bin", b"y")], start_s=20)
    finally:
        proc.wait(timeout=40)
        line.close()
    assert "../escape.bin" in result.failed
    assert not (tmp_path / "escape.bin").exists()
    assert not list(dest.rglob("*"))


# ----- lrzsz -------------------------------------------------------------------

def _bridge(a: Line, b: Line, stop: threading.Event):
    def pump():
        fds = [a.master, b.master]
        while not stop.is_set():
            ready, _, _ = select.select(fds, [], [], 0.05)
            for fd in ready:
                other = b.master if fd == a.master else a.master
                try:
                    data = os.read(fd, 4096)
                    if data:
                        os.write(other, data)
                except OSError:
                    return
    t = threading.Thread(target=pump, daemon=True)
    t.start()
    return t


def _lrzsz(tool: str):
    exe = shutil.which(tool)
    if not exe:
        pytest.skip(f"lrzsz is not installed ({tool} not found); CI installs it")
    return exe


def _run_pair(receiver: subprocess.Popen, sender_cmd: list[str], cwd: Path, line_b: Line,
              line_a: Line):
    stop = threading.Event()
    bridge = _bridge(line_a, line_b, stop)
    try:
        sender = subprocess.run(sender_cmd, cwd=cwd, stdin=line_b.slave, stdout=line_b.slave,
                                stderr=subprocess.PIPE, timeout=90)
        receiver.wait(timeout=40)
    finally:
        stop.set()
        bridge.join(2)
        if receiver.poll() is None:
            receiver.kill()
            receiver.wait()
    return sender, receiver


@pytest.mark.parametrize("flags", [[], ["-k"]])
def test_lrzsz_sx_into_rx(rx_exe, tmp_path, flags):
    sx = _lrzsz("sx")
    src, dest = tmp_path / "src", tmp_path / "card"
    src.mkdir()
    dest.mkdir()
    data = bytes(random.Random(3).randrange(256) for _ in range(3000))
    (src / "f.bin").write_bytes(data)
    a, b = Line(), Line()
    rx = start_receiver(rx_exe, a, dest, ["rx", "f.bin"], tmp_path)
    try:
        sender, receiver = _run_pair(rx, [sx, *flags, "f.bin"], src, b, a)
    finally:
        a.close()
        b.close()
    assert receiver.returncode == 0, receiver.stderr.read().decode()
    assert sender.returncode == 0, sender.stderr.decode()
    assert (dest / "f.bin").read_bytes() == data
    assert not list(dest.glob("*.part"))


@pytest.mark.parametrize("flags", [["-k"], ["-k", "-f"]])
def test_lrzsz_sb_into_rb(rb_exe, tmp_path, flags):
    sb = _lrzsz("sb")
    src, dest = tmp_path / "src", tmp_path / "card"
    src.mkdir()
    dest.mkdir()
    files = _tree(src)
    names = sorted(files) if "-f" in flags else sorted(n for n in files if "/" not in n)
    a, b = Line(), Line()
    rb = start_receiver(rb_exe, a, dest, ["rb", "-y"], tmp_path)
    try:
        sender, receiver = _run_pair(rb, [sb, *flags, *names], src, b, a)
    finally:
        a.close()
        b.close()
    assert sender.returncode == 0, sender.stderr.decode()
    assert receiver.returncode == 0, receiver.stderr.read().decode()
    for rel in names:
        target = dest / (rel if "-f" in flags else Path(rel).name)
        assert target.read_bytes() == files[rel], rel
    assert not list(dest.rglob("*.part"))


def test_the_tree_helper_makes_what_the_tests_expect(tmp_path):
    files = _tree(tmp_path)
    assert len(files) == 6 and (tmp_path / "sub" / "deep" / "pad.bin").stat().st_size == 300
    assert time.monotonic() > 0
