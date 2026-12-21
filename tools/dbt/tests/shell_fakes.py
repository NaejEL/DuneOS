"""An in-memory board shell for the `dbt shell` tests: no pyserial, no tty, a fake clock.

The fake echoes typed lines the way shell_core redraws them (`\\r\\x1b[K` + prompt +
line), prints a handler's output, then the sentinel dbt chained to the line and
the prompt again. Output is timestamped against the fake clock, so boot noise
and silences are expressed in seconds.
"""
import errno
import re
from types import SimpleNamespace

PROMPT = "[/]$ "
_CHAIN = re.compile(r"^(?P<cmd>.*?)(?:; )?echo (?P<mark>__DBT_[0-9a-f]+:)\$\?$")


class Clock:
    def __init__(self):
        self.now = 0.0

    def sleep(self, seconds):
        self.now += max(seconds, 0.001)

    def monotonic(self):
        return self.now


class Reply:
    def __init__(self, output="", status=0, hang=False, block=False, silent=False):
        self.output, self.status = output, status
        self.hang, self.block, self.silent = hang, block, silent


class FakeBoard:
    """`handler(command) -> Reply` answers each chained command line."""

    def __init__(self, clock, handler=None, noise_until=0.0, prompt_at=None,
                 interrupt_status=130):
        self.clock = clock
        self.handler = handler or (lambda cmd: Reply())
        self.interrupt_status = interrupt_status
        self.last_status = 0
        self.writes = []
        self.opened = []
        self._out = []
        self._line = b""
        self._busy = False
        self._noise_until = noise_until
        self._dead = prompt_at is False
        if noise_until:
            t = 0.0
            while t < noise_until:
                self._emit(f"boot noise {t:g}\r\n", at=t)
                t += 1.0
        if prompt_at is None:
            prompt_at = noise_until
        if prompt_at is not False:
            self._emit(f"\r\x1b[K{PROMPT}", at=prompt_at)

    def _emit(self, text, at=None):
        self._out.append((self.clock.now if at is None else at, text.encode()))

    def serial(self, device, rate):
        self.opened.append((device, rate))
        return FakeSerial(self)

    def feed(self, data: bytes):
        self.writes.append(data)
        if self._dead or self.clock.now < self._noise_until:
            return
        for byte in data:
            if byte == 3:
                self._interrupt()
            elif byte in (10, 13):
                if self._line:
                    self._submit(self._line.decode())
                    self._line = b""
                elif not self._busy:
                    self._emit(f"\r\n\r\x1b[K{PROMPT}")
            else:
                self._line += bytes([byte])

    def _interrupt(self):
        self._busy = False
        self.last_status = self.interrupt_status
        self._line = b""
        self._emit(f"^C\r\n\r\x1b[K{PROMPT}")

    def _submit(self, line):
        if self._busy:
            return
        self._emit(f"\r\x1b[K{PROMPT}{line}\r\n")
        chain = _CHAIN.match(line)
        command = chain.group("cmd") if chain else line
        if chain and not command:
            self._emit(f"{chain.group('mark')}{self.last_status}\r\n\r\x1b[K{PROMPT}")
            return
        reply = self.handler(command)
        if reply.block:
            self._emit("> ")
            self._busy = True
            return
        if reply.hang:
            self._busy = True
            return
        if reply.output:
            self._emit(reply.output.replace("\n", "\r\n"))
        self.last_status = reply.status
        if chain and not reply.silent:
            self._emit(f"{chain.group('mark')}{reply.status}\r\n")
        self._emit(f"\r\x1b[K{PROMPT}")

    def read(self, size=4096):
        ready = [b for t, b in self._out if t <= self.clock.now]
        self._out = [(t, b) for t, b in self._out if t > self.clock.now]
        return b"".join(ready)[:size] if ready else b""


class FakeSerial:
    def __init__(self, board):
        self.board = board
        self.closed = False

    def write(self, data):
        self.board.feed(bytes(data))

    def read(self, size=4096):
        return self.board.read(size)

    def reset_input_buffer(self):
        self.board._out = [(t, b) for t, b in self.board._out if t > self.board.clock.now]

    def close(self):
        self.closed = True


class Bench:
    """Patches the seams `dbt shell` and `dbt reboot` reach: the port listing, the
    serial factory, the clock, the port file and the lock directory."""

    def __init__(self, monkeypatch, tmp_path, boards, records, clock):
        from dbt import board_reset as BR, serial_ports as SP, shell
        self.clock = clock
        self.boards = boards
        self.records = records
        self.opens = []
        monkeypatch.setattr(SP, "_PORT_FILE", tmp_path / ".duneos_port")
        monkeypatch.delenv("DUNEOS_PORT", raising=False)
        monkeypatch.setattr(SP, "_by_id_map", lambda: {})
        monkeypatch.setattr(SP, "list_records", self.list_records)
        monkeypatch.setattr(BR, "_open_serial", self.open_serial)
        monkeypatch.setattr(BR, "time", SimpleNamespace(
            sleep=clock.sleep, monotonic=clock.monotonic))
        monkeypatch.setattr(shell, "LOCK_DIR", tmp_path)

    def list_records(self, by_id=None):
        return self.records() if callable(self.records) else list(self.records)

    def open_serial(self, device, rate):
        self.opens.append((device, rate))
        board = self.boards.get(device) if isinstance(self.boards, dict) else self.boards
        if board is None:
            raise OSError(errno.ENOENT, "No such file or directory", device)
        return board.serial(device, rate)
