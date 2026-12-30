"""25.7 — `dbt shell`: drive a running board's serial shell without a person.

`run` types one command, ends its read on a sentinel echo (never on the prompt,
which a command's own output can imitate) and reports the board's `$?`; `wait`
blocks until the prompt answers; `klog` dumps the kernel log (the board's `dmesg`); `script` runs a
checked-in multi-step board run with expectations (`tests/board/`).

Exit codes, like timeout(1): the board's status when it is 0..123, 1 for any other
status (the real value is printed), 124 for a timeout or a prompt that never
came, 125 for a dbt-side error (no port, port lost, bad input).

Every side effect goes through the injectable `board_reset.Seams`, so the flow is
tested without pyserial or a board; pyserial is only imported when a port opens.
"""
import contextlib
import os
import re
import secrets
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

from . import board_reset as BR
from . import serial_ports as SP

SHELL_RATE = BR.SHELL_RATE
EXIT_TIMEOUT = 124
EXIT_ERROR = 125
LINE_LIMIT = 255
DEFAULT_TIMEOUT_S = 30.0
DEFAULT_PROMPT_S = 60.0
DEFAULT_REBOOT_S = 120.0
EXIT_SETTLE_S = 1.5
LOCK_DIR = Path(tempfile.gettempdir())

POLL_S = 0.05
QUIET_S = 0.3
BLOCK_QUIET_S = 1.0
WAKE_RETRY_S = 3.0
GONE_WAIT_S = 10.0
NO_RECORD_SETTLE_S = 3.0
INTERRUPT_SETTLE_S = 0.3

MARK = "__DBT_"
_NONCE_BYTES = 4
SENTINEL_OVERHEAD = len(f"; echo {MARK}") + 2 * _NONCE_BYTES + len(":$?")

KLOG_MARKER = "ring kept from previous boot"   # printed by images from before /sys/fs/pstore
PSTORE_CONSOLE = "/sys/fs/pstore/console-ramoops-0"
DEFAULT_ALERTS = ("backtrace|canary|watchpoint|guru|panic|abort|corrupt|starved"
                  "|liveness|stack overflow|task watchdog")
_ALLOC_FAILED = re.compile(r"alloc failed", re.I)

_ESC = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
_PROMPT = re.compile(r"^\[[^\]\n]*\]\$ $")
_PROMPT_PREFIX = re.compile(r"^\[[^\]\n]*\]\$ ")
_CONT = re.compile(r"^> $")


class ShellError(Exception):
    code = EXIT_ERROR


class NoPrompt(ShellError):
    code = EXIT_TIMEOUT


class PortLost(ShellError):
    code = EXIT_ERROR


def _normalise(raw: bytes) -> str:
    text = _ESC.sub("", raw.decode("utf-8", errors="replace"))
    return text.replace("\r\n", "\n").replace("\r", "\n")


def _last_line(text: str) -> str:
    return text.rsplit("\n", 1)[-1]


def clean_output(text: str) -> str:
    lines = [ln for ln in text.split("\n")
             if not (_PROMPT_PREFIX.match(ln) or MARK in ln or ln in (">", "> "))]
    while lines and not lines[0].strip():
        lines.pop(0)
    while lines and not lines[-1].strip():
        lines.pop()
    return "\n".join(lines) + "\n" if lines else ""


def check_command(command: str) -> str | None:
    """Why `command` cannot be typed as one shell line, or None."""
    if "\n" in command or "\r" in command:
        return "the command contains a newline; send one line per `shell run`"
    room = LINE_LIMIT - SENTINEL_OVERHEAD
    size = len(command.encode("utf-8"))
    if size > room:
        return (f"the command is {size} bytes; the shell's line limit is "
                f"{LINE_LIMIT} bytes and dbt appends {SENTINEL_OVERHEAD} bytes "
                f"of sentinel, so at most {room} fit")
    return None


def exit_code(status: int) -> int:
    return status if 0 <= status <= 123 else 1


@contextlib.contextmanager
def device_lock(key: str):
    """One `dbt shell` per board: two readers on one tty steal alternating bytes."""
    try:
        import fcntl
    except ImportError:
        yield
        return
    name = re.sub(r"[^A-Za-z0-9_.-]", "_", key)
    handle = open(LOCK_DIR / f"dbt-shell-{name}.lock", "a")
    try:
        fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        handle.close()
        raise ShellError(f"ERROR: another dbt shell session already holds {key}; "
                         f"two readers on one port corrupt each other's output.")
    try:
        yield
    finally:
        handle.close()


def make_seams() -> BR.Seams:
    return BR.Seams()


@dataclass
class RunResult:
    output: str
    status: int | None
    outcome: str  # "ok", "timeout" or "block"


class Session:
    """One open shell on one board, found again by `locate` after a re-enumeration."""

    def __init__(self, locate, seams: BR.Seams, prompt_budget: float = DEFAULT_PROMPT_S,
                 en_reset: bool = False):
        self.locate = locate
        self.seams = seams
        self.prompt_budget = prompt_budget
        self.en_reset = en_reset
        self._reset_done = False
        self.ser = None
        self.device = None
        self.record = None
        self._stack = contextlib.ExitStack()
        self._locked = False
        self._last_rx = 0.0

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self._close_port()
        self._stack.close()

    def _close_port(self):
        if self.ser is not None:
            with contextlib.suppress(Exception):
                self.ser.close()
            self.ser = None

    def open(self, budget: float = 0.0) -> None:
        """Open the board's port, looking it up again until `budget` runs out."""
        deadline = self.seams.monotonic() + budget
        while True:
            res = self.locate()
            if res.refusal:
                raise ShellError(res.refusal)
            problem = "no serial port found; pass --port or --usb"
            if res.cls == SP.CLASS_ROM:
                raise ShellError(f"ERROR: {res.device} is in ROM download mode, "
                                 f"not running a shell.")
            if res.device:
                if not self._locked:
                    key = SP.usb_port_path(res.record.location) if res.record and \
                        res.record.location else None
                    self._stack.enter_context(device_lock(key or res.device))
                    self._locked = True
                try:
                    self.ser = self.seams.serial_factory(res.device, SHELL_RATE)
                except OSError as exc:
                    problem = f"could not open {res.device} ({exc})"
                else:
                    self.device, self.record = res.device, res.record
                    if self.en_reset and not self._reset_done \
                            and BR.needs_en_reset(res.record):
                        BR.en_reset(self.ser, self.seams.sleep)
                        self._reset_done = True
                    self._last_rx = self.seams.monotonic()
                    return
            if self.seams.monotonic() >= deadline:
                raise PortLost(f"ERROR: {problem}")
            self.seams.sleep(BR.POLL_S)

    def _write(self, data: bytes) -> None:
        try:
            self.ser.write(data)
        except OSError as exc:
            raise PortLost(f"ERROR: lost the port {self.device} ({exc})")

    def _reset_input(self) -> None:
        reset = getattr(self.ser, "reset_input_buffer", None)
        if reset:
            reset()

    def _pump(self) -> bytes:
        try:
            chunk = self.ser.read(4096)
        except OSError as exc:
            raise PortLost(f"ERROR: lost the port {self.device} ({exc})")
        if chunk:
            self._last_rx = self.seams.monotonic()
        else:
            self.seams.sleep(POLL_S)
        return chunk

    def _quiet(self, seconds: float) -> bool:
        return self.seams.monotonic() - self._last_rx >= seconds

    def wait_prompt(self, budget: float | None = None) -> None:
        budget = self.prompt_budget if budget is None else budget
        now = self.seams.monotonic
        deadline = now() + budget
        self._reset_input()
        self._write(b"\r\n")
        sent = now()
        raw = b""
        while True:
            raw += self._pump()
            last = _last_line(_normalise(raw))
            if _PROMPT.match(last) and self._quiet(QUIET_S):
                return
            if _CONT.match(last) and self._quiet(QUIET_S):
                self._write(b"\x03")
                raw = b""
            if now() >= deadline:
                raise NoPrompt(
                    f"ERROR: no shell prompt answered on {self.device} within "
                    f"{budget:g} s (no usb_shell on this board, the board is "
                    f"stuck, or another program holds the port).")
            if now() - sent >= WAKE_RETRY_S and self._quiet(WAKE_RETRY_S):
                self._write(b"\r\n")
                sent = now()

    def run(self, command: str, timeout: float = DEFAULT_TIMEOUT_S,
            interrupt_after: float | None = None,
            send: tuple[float, bytes] | None = None) -> RunResult:
        problem = check_command(command)
        if problem:
            raise ShellError(f"ERROR: {problem}")
        self.wait_prompt()
        now = self.seams.monotonic
        nonces = [secrets.token_hex(_NONCE_BYTES)]
        self._reset_input()
        self._write(f"{command}; echo {MARK}{nonces[0]}:$?".encode() + b"\r\n")
        start = now()
        raw = b""
        interrupted = resent = sent = False
        while True:
            raw += self._pump()
            text = _normalise(raw)
            # No `^`: a background job may have printed a partial line just before the
            # mark, and a job's text may follow the status on the same line.
            found = re.search(
                MARK + "(?:" + "|".join(nonces) + r"):(-?\d+)(?=\D)", text)
            if found:
                return RunResult(clean_output(text[:found.start()]),
                                 int(found.group(1)), "ok")
            elapsed = now() - start
            last = _last_line(text)
            if send is not None and not sent and elapsed >= send[0]:
                self._write(send[1])
                sent = True
            if interrupt_after is not None and not interrupted \
                    and elapsed >= interrupt_after:
                self._write(b"\x03")
                interrupted = True
            if interrupted and not resent and _PROMPT.match(last) \
                    and self._quiet(QUIET_S):
                nonces.append(secrets.token_hex(_NONCE_BYTES))
                self._write(f"echo {MARK}{nonces[-1]}:$?".encode() + b"\r\n")
                resent = True
            if not interrupted and _CONT.match(last) and self._quiet(BLOCK_QUIET_S):
                self._write(b"\x03")
                return RunResult(clean_output(text), None, "block")
            if elapsed >= timeout:
                self._write(b"\x03")
                self.seams.sleep(INTERRUPT_SETTLE_S)
                return RunResult(clean_output(text), None, "timeout")

    def leave(self, command: str, budget: float) -> None:
        """Type a line that ends the shell (`exit`), then wait for the prompt of the shell the
        supervisor starts in its place. Nothing is chained to the line: the shell is gone
        before it could print a mark."""
        deadline = self.seams.monotonic() + budget
        self.wait_prompt()
        self._reset_input()
        self._write(command.encode() + b"\r\n")
        self.seams.sleep(EXIT_SETTLE_S)
        self.wait_prompt(max(deadline - self.seams.monotonic(), 1.0))

    def reboot(self, budget: float = DEFAULT_REBOOT_S) -> None:
        """Type `reboot`, follow the board through its re-enumeration, wait for
        the prompt of the new boot."""
        now = self.seams.monotonic
        deadline = now() + budget
        self.wait_prompt()
        self._write(b"reboot\r\n")
        record = self.record
        self._close_port()
        if record is not None:
            BR._gone_then_back(record, min(GONE_WAIT_S, budget), self.seams, budget)
        else:
            self.seams.sleep(NO_RECORD_SETTLE_S)
        self.open(max(deadline - now(), 0.0))
        self.wait_prompt(max(deadline - now(), 1.0))


def klog_part(text: str, this_boot: bool) -> str:
    """The klog dump, or only the lines after the last previous-boot marker."""
    if not this_boot:
        return text
    lines = text.splitlines()
    for i in range(len(lines) - 1, -1, -1):
        if KLOG_MARKER in lines[i]:
            lines = lines[i + 1:]
            break
    return "\n".join(lines) + "\n" if lines else ""


def klog_before(text: str) -> str:
    """The lines an older image printed ahead of its last previous-boot marker: that one boot."""
    lines = text.splitlines()
    marks = [-1] + [i for i, ln in enumerate(lines) if KLOG_MARKER in ln]
    lines = lines[marks[-2] + 1:marks[-1]] if len(marks) > 1 else []
    return "\n".join(lines) + "\n" if lines else ""


def klog_missing(step: dict, dump: str) -> str | None:
    """The first `expect` pattern a klog step does not find in its scope, else None."""
    scope = klog_part(dump, True) if step["this_boot"] else dump
    return next((rx.pattern for rx in step["expect"] if not rx.search(scope)), None)


def _die(message: str, code: int = EXIT_ERROR):
    print(message, file=sys.stderr)
    sys.exit(code)


def make_locator(args, seams: BR.Seams):
    usb = getattr(args, "usb", None)
    port = getattr(args, "port", None)

    def locate():
        records = seams.list_records()
        if usb:
            return SP.resolve_usb(records, usb)
        return SP.resolve_port(records, port, SP.read_port_file(),
                               os.environ.get("DUNEOS_PORT"), refuse_unlisted=False)
    return locate


def _session(args, seams) -> Session:
    return Session(make_locator(args, seams), seams,
                   getattr(args, "prompt_timeout", DEFAULT_PROMPT_S),
                   en_reset=not getattr(args, "no_reset", True))


def cmd_run(args) -> None:
    problem = check_command(args.command)
    if problem:
        _die(f"ERROR: {problem}")
    seams = make_seams()
    try:
        with _session(args, seams) as session:
            session.open()
            result = session.run(args.command, args.timeout, args.interrupt_after)
    except ShellError as exc:
        _die(str(exc), exc.code)
    sys.stdout.write(result.output)
    sys.stdout.flush()
    if result.outcome == "timeout":
        _die(f"ERROR: `{args.command}` timed out after {args.timeout:g} s; "
             f"sent Ctrl-C.", EXIT_TIMEOUT)
    if result.outcome == "block":
        _die(f"ERROR: `{args.command}` opened an unterminated block (the shell "
             f"is waiting for more lines); sent Ctrl-C.")
    print(f"[exit {result.status}]", file=sys.stderr)
    sys.exit(exit_code(result.status))


def cmd_wait(args) -> None:
    seams = make_seams()
    try:
        with _session(args, seams) as session:
            session.open(args.timeout)
            session.wait_prompt(args.timeout)
            print(f"Shell prompt answered on {session.device}")
    except ShellError as exc:
        _die(str(exc), exc.code)


def _fetch_klog(session: Session, timeout: float) -> tuple[str, str]:
    """(command the board answered to, its output). `-x` keeps the level of each line; an
    older image refuses it, and one older still has `klog`."""
    for command in ("dmesg -x", "dmesg", "klog"):
        result = session.run(command, timeout)
        if result.outcome != "ok":
            raise ShellError(f"ERROR: `{command}` did not finish "
                             + ("(timed out)" if result.outcome == "timeout"
                                else "(unterminated block)"))
        if result.status == 0:
            return command, result.output
    raise ShellError("ERROR: the board has neither `dmesg` nor `klog`")


def _fetch_previous(session: Session, timeout: float) -> tuple[str, str]:
    """The same for the log of the boot before this one. When the board has none any more, the
    error says what it answered: this boot's lines take the place of that log one by one, and on a
    CardPuter the last of it is gone some 6 s and three commands after the reboot."""
    command = f"cat {PSTORE_CONSOLE}"
    result = session.run(command, timeout)
    if result.outcome == "ok" and result.status == 0:
        return command, result.output
    older, dump = _fetch_klog(session, timeout)
    text = klog_before(dump)
    if text:
        return older, text
    how = f"status {result.status}" if result.outcome == "ok" else result.outcome
    raise ShellError(f"ERROR: no log of the boot before: `{command}` ended with {how}: "
                     f"{result.output.strip()[-200:] or 'no text'}")


def cmd_klog(args) -> None:
    seams = make_seams()
    try:
        with _session(args, seams) as session:
            session.open()
            if args.previous:
                text = _fetch_previous(session, args.timeout)[1]
            else:
                text = klog_part(_fetch_klog(session, args.timeout)[1], args.this_boot)
    except ShellError as exc:
        _die(str(exc), exc.code)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
        return
    sys.stdout.write(text)


def wait_after_reboot(record: SP.PortRecord, seams: BR.Seams,
                      budget: float = DEFAULT_PROMPT_S) -> str:
    """Block until the shell on the re-enumerated `record` answers; its device."""
    def locate():
        return SP.Resolution(device=record.device, cls=record.cls, record=record)
    with Session(locate, seams, budget) as session:
        session.open(budget)
        session.wait_prompt(budget)
        return session.device


# ---------------------------------------------------------------------------
# Scripts
# ---------------------------------------------------------------------------

class ScriptError(Exception):
    pass


_COMMON = {"kind"}
_KINDS = {
    "wait_prompt": {"timeout"},
    "run": {"command", "timeout", "interrupt_after", "send", "status", "expect",
            "expect_not", "capture"},
    "reboot": {"timeout"},
    "klog": {"this_boot", "previous", "save", "alerts", "alerts_pattern", "expect", "timeout"},
    "exit_shell": {"command", "timeout"},
    "sleep": {"seconds"},
    "loss": {"from", "to", "max"},
    "repeat": {"count", "steps"},
}
_TOP = {"description", "needs", "steps"}
NEEDS_DIRS = ("/bin", "/sd/bin", "/sd/apps")


def _num(step, field, where, default=None, minimum=0.0):
    if field not in step:
        return default
    value = step[field]
    if isinstance(value, bool) or not isinstance(value, (int, float)) or value <= minimum:
        raise ScriptError(f"{where}: '{field}' must be a number > {minimum:g}")
    return float(value)


def _send(step, where):
    """(seconds, bytes): what a `run` step types once that many seconds into the command, as a
    person typing ahead or a PC that keeps sending. `send: {after, text, repeat}`."""
    value = step.get("send")
    if value is None:
        return None
    if not isinstance(value, dict) or set(value) - {"after", "text", "repeat"} \
            or not isinstance(value.get("text"), str) or not value["text"]:
        raise ScriptError(f"{where}: 'send' is a mapping of 'after', 'text' and 'repeat'")
    repeat = value.get("repeat", 1)
    if isinstance(repeat, bool) or not isinstance(repeat, int) or repeat < 1:
        raise ScriptError(f"{where}: 'send' 'repeat' must be an integer >= 1")
    after = _num(value, "after", where + " (send)", 0.0, minimum=-1.0)
    return after, (value["text"] * repeat).encode("latin-1", "replace")


def _captures(step, where):
    """{name: regex with one group}: a number a `run` step reads from its output."""
    value = step.get("capture", {})
    if not isinstance(value, dict):
        raise ScriptError(f"{where}: 'capture' must map names to regexes")
    out = {}
    for name, pattern in value.items():
        try:
            rx = re.compile(pattern)
        except (re.error, TypeError) as exc:
            raise ScriptError(f"{where}: 'capture' {name!r} is not a regex ({exc})")
        if rx.groups != 1:
            raise ScriptError(f"{where}: 'capture' {name!r} needs exactly one group")
        out[name] = rx
    return out


def _regexes(step, field, where):
    value = step.get(field, [])
    if not isinstance(value, list) or not all(isinstance(v, str) for v in value):
        raise ScriptError(f"{where}: '{field}' must be a list of regexes")
    out = []
    for v in value:
        try:
            out.append(re.compile(v))
        except re.error as exc:
            raise ScriptError(f"{where}: '{field}' has an invalid regex {v!r} ({exc})")
    return out


def _parse_steps(raw, prefix: str, declared: set | None = None) -> list[dict]:
    if declared is None:
        declared = set()
    if not isinstance(raw, list) or not raw:
        raise ScriptError(f"{prefix or 'script'}: 'steps' must be a non-empty list")
    steps = []
    for i, step in enumerate(raw, 1):
        where = f"step {prefix}{i}"
        if not isinstance(step, dict):
            raise ScriptError(f"{where}: must be a mapping")
        kind = step.get("kind")
        if kind not in _KINDS:
            raise ScriptError(f"{where}: unknown or missing 'kind' {kind!r} "
                              f"(one of {', '.join(sorted(_KINDS))})")
        for key in step:
            if key not in _KINDS[kind] | _COMMON:
                raise ScriptError(f"{where} ({kind}): unknown key '{key}'")
        out = {"kind": kind, "where": where}
        if kind == "wait_prompt":
            out["timeout"] = _num(step, "timeout", where, DEFAULT_PROMPT_S)
        elif kind == "run":
            cmd = step.get("command")
            if not isinstance(cmd, str) or not cmd.strip():
                raise ScriptError(f"{where} (run): 'command' is required")
            problem = check_command(cmd)
            if problem:
                raise ScriptError(f"{where} (run): 'command': {problem}")
            status = step.get("status", 0)
            if not (status in ("nonzero", "any")
                    or (isinstance(status, int) and not isinstance(status, bool))):
                raise ScriptError(f"{where} (run): 'status' must be an integer, "
                                  f"'nonzero' or 'any'")
            out.update(command=cmd, status=status,
                       timeout=_num(step, "timeout", where, DEFAULT_TIMEOUT_S),
                       interrupt_after=_num(step, "interrupt_after", where),
                       send=_send(step, where),
                       expect=_regexes(step, "expect", where + " (run)"),
                       expect_not=_regexes(step, "expect_not", where + " (run)"),
                       capture=_captures(step, where + " (run)"))
            declared.update(out["capture"])
        elif kind == "reboot":
            out["timeout"] = _num(step, "timeout", where, DEFAULT_REBOOT_S)
        elif kind == "klog":
            alerts = step.get("alerts", "any")
            if alerts not in ("none", "any"):
                raise ScriptError(f"{where} (klog): 'alerts' must be 'none' or 'any'")
            this_boot = step.get("this_boot", False)
            if not isinstance(this_boot, bool):
                raise ScriptError(f"{where} (klog): 'this_boot' must be true or false")
            previous = step.get("previous", False)
            if not isinstance(previous, bool) or (previous and this_boot):
                raise ScriptError(f"{where} (klog): 'previous' must be true or false, "
                                  "and not beside 'this_boot'")
            save = step.get("save")
            if save is not None and (not isinstance(save, str) or not save
                                     or "/" in save or "\\" in save):
                raise ScriptError(f"{where} (klog): 'save' must be a bare file name")
            pattern = step.get("alerts_pattern", DEFAULT_ALERTS)
            try:
                compiled = re.compile(pattern, re.I)
            except (re.error, TypeError) as exc:
                raise ScriptError(f"{where} (klog): 'alerts_pattern' is invalid ({exc})")
            out.update(alerts=alerts, this_boot=this_boot, previous=previous, save=save,
                       pattern=compiled,
                       expect=_regexes(step, "expect", where + " (klog)"),
                       timeout=_num(step, "timeout", where, DEFAULT_TIMEOUT_S))
        elif kind == "loss":
            names = [step.get("from"), step.get("to")]
            if not all(isinstance(n, str) and n for n in names):
                raise ScriptError(f"{where} (loss): 'from' and 'to' name captures")
            for n in names:
                if n not in declared:
                    raise ScriptError(f"{where} (loss): '{n}' is not captured by an "
                                      f"earlier step")
            limit = step.get("max")
            if isinstance(limit, bool) or not isinstance(limit, int) or limit < 0:
                raise ScriptError(f"{where} (loss): 'max' must be an integer >= 0")
            out.update(src=names[0], dst=names[1], limit=limit)
        elif kind == "exit_shell":
            cmd = step.get("command", "exit")
            if not isinstance(cmd, str) or not re.search(r"(^|[;&|\s])exit(\s+\d+)?\s*$", cmd):
                raise ScriptError(f"{where} (exit_shell): 'command' must end with `exit`")
            problem = check_command(cmd)
            if problem:
                raise ScriptError(f"{where} (exit_shell): 'command': {problem}")
            out.update(command=cmd, timeout=_num(step, "timeout", where, DEFAULT_PROMPT_S))
        elif kind == "sleep":
            seconds = _num(step, "seconds", where, None)
            if seconds is None:
                raise ScriptError(f"{where} (sleep): 'seconds' is required")
            out["seconds"] = seconds
        else:
            count = step.get("count")
            if isinstance(count, bool) or not isinstance(count, int) or count < 1:
                raise ScriptError(f"{where} (repeat): 'count' must be an integer >= 1")
            out.update(count=count, steps=_parse_steps(step.get("steps"), f"{prefix}{i}.", declared))
        steps.append(out)
    return steps


def _parse_needs(raw) -> list[str]:
    if raw is None:
        return []
    if not isinstance(raw, list):
        raise ScriptError("script: 'needs' must be a list of command names")
    seen: set[str] = set()
    for name in raw:
        if not isinstance(name, str) or not name:
            raise ScriptError(f"script: 'needs' holds {name!r}, which is not a command name")
        if re.search(r"[\s/]", name):
            raise ScriptError(f"script: 'needs' names {name!r}: a command name has no space or '/'")
        if name in seen:
            raise ScriptError(f"script: 'needs' names '{name}' twice")
        seen.add(name)
    return list(raw)


def parse_script(path) -> list[dict]:
    return read_script(path)[1]


def read_script(path) -> tuple[list[str], list[dict]]:
    """The commands the script needs on the board and its steps."""
    import yaml
    try:
        doc = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    except (OSError, yaml.YAMLError) as exc:
        raise ScriptError(f"cannot read {path}: {exc}")
    if not isinstance(doc, dict):
        raise ScriptError("script: the file must be a mapping with a 'steps' list")
    for key in doc:
        if key not in _TOP:
            raise ScriptError(f"script: unknown key '{key}'")
    return _parse_needs(doc.get("needs")), _parse_steps(doc.get("steps"), "")


def missing_commands(session, needs: list[str]) -> list[str]:
    """The `needs` found in none of the directories a command is run from. Built-ins
    only (`test`), so a board with no `ls` answers, and nothing is ever run."""
    missing = []
    for name in needs:
        line = " || ".join(f"test -e {d}/{name}.dap" for d in NEEDS_DIRS)
        result = session.run(line, 10.0)
        if result.outcome != "ok":
            raise ShellError(f"ERROR: the lookup of {name} did not finish ({result.outcome}); "
                             f"the board may lack it or be stuck: no step was run")
        if result.status != 0:
            missing.append(name)
    return missing


class _Stop(Exception):
    pass


class _Runner:
    def __init__(self, session, say, log, save_dir, fail_fast):
        self.session = session
        self.say = say
        self.log = log
        self.save_dir = save_dir
        self.fail_fast = fail_fast
        self.passed = 0
        self.failed = 0
        self.captured: dict[str, int] = {}

    def _transcript(self, text: str) -> None:
        if self.log is not None:
            self.log.write(text)
            self.log.flush()

    def _report(self, label, title, why):
        if why is None:
            self.passed += 1
            self.say(f"PASS  [{label}] {title}")
            return
        self.failed += 1
        self.say(f"FAIL  [{label}] {title}: {why}")
        if self.fail_fast:
            raise _Stop

    def execute(self, steps, prefix="", suffix=""):
        for i, step in enumerate(steps, 1):
            label = f"{prefix}{i}{suffix}"
            handler = getattr(self, "_" + step["kind"])
            handler(step, label)

    def _wait_prompt(self, step, label):
        try:
            self.session.wait_prompt(step["timeout"])
            why = None
        except NoPrompt as exc:
            why = str(exc)
        self._report(label, "wait_prompt", why)

    def _exit_shell(self, step, label):
        cmd = step["command"]
        try:
            self.session.leave(cmd, step["timeout"])
            why = None
        except NoPrompt as exc:
            why = str(exc)
        self._transcript(f"$ {cmd}\n")
        self._report(label, f"exit_shell {cmd}", why)

    def _sleep(self, step, label):
        self.session.seams.sleep(step["seconds"])
        self._report(label, f"sleep {step['seconds']:g}", None)

    def _repeat(self, step, label):
        for n in range(1, step["count"] + 1):
            self.execute(step["steps"], f"{label}.", f" #{n}/{step['count']}")

    def _reboot(self, step, label):
        try:
            self.session.reboot(step["timeout"])
            why = None
        except NoPrompt as exc:
            why = str(exc)
        self._transcript("$ reboot\n")
        self._report(label, "reboot", why)

    def _run(self, step, label):
        cmd = step["command"]
        title = f"run {cmd}"
        for name in step["capture"]:
            self.captured.pop(name, None)
        try:
            extra = {"send": step["send"]} if step.get("send") else {}
            result = self.session.run(cmd, step["timeout"], step["interrupt_after"], **extra)
        except NoPrompt as exc:
            self._transcript(f"$ {cmd}\n{exc}\n")
            self._report(label, title, str(exc))
            return
        self._transcript(f"$ {cmd}\n{result.output}[exit {result.status}]\n")
        why = self._judge(step, result)
        if why is None:
            why = self._capture(step, result)
        self._report(label, title, why)

    def _capture(self, step, result):
        lines = result.output.splitlines()
        for name, rx in step["capture"].items():
            hit = next((m for m in map(rx.search, lines) if m), None)
            if hit is None or hit.group(1) is None or not hit.group(1).isdigit():
                return f"no number for capture {name!r} ({rx.pattern!r})"
            self.captured[name] = int(hit.group(1))
        return None

    def _loss(self, step, label):
        src, dst = step["src"], step["dst"]
        title = f"loss {src} -> {dst} <= {step['limit']}"
        if src not in self.captured or dst not in self.captured:
            self._report(label, title, "a capture was never read")
            return
        lost = self.captured[src] - self.captured[dst]
        why = None if lost <= step["limit"] else f"lost {lost} B"
        self._report(label, f"{title} (lost {lost})", why)

    @staticmethod
    def _judge(step, result: RunResult):
        if result.outcome == "timeout":
            return f"timed out after {step['timeout']:g} s"
        if result.outcome == "block":
            return "opened an unterminated block"
        want = step["status"]
        got = result.status
        if want == "nonzero" and got == 0:
            return "expected a non-zero status, got 0"
        if isinstance(want, int) and got != want:
            return f"expected status {want}, got {got}"
        lines = result.output.splitlines()
        for rx in step["expect"]:
            if not any(rx.search(ln) for ln in lines):
                return f"no output line matches {rx.pattern!r}"
        for rx in step["expect_not"]:
            hit = next((ln for ln in lines if rx.search(ln)), None)
            if hit is not None:
                return f"output line {hit!r} matches forbidden {rx.pattern!r}"
        return None

    def _klog(self, step, label):
        title = "klog" + (" (previous boot)" if step["previous"] else
                          " (this boot)" if step["this_boot"] else "")
        try:
            fetch = _fetch_previous if step["previous"] else _fetch_klog
            command, dump = fetch(self.session, step["timeout"])
        except NoPrompt as exc:
            self._report(label, title, str(exc))
            return
        except ShellError as exc:
            if isinstance(exc, PortLost):
                raise
            self._report(label, title, str(exc))
            return
        text = klog_part(dump, step["this_boot"])
        self._transcript(f"$ {command}\n{text}")
        if step["save"]:
            (self.save_dir / step["save"]).write_text(text, encoding="utf-8")
        mine = klog_part(dump, True)
        why = None
        if step["alerts"] == "none":
            hit = next((ln for ln in mine.splitlines()
                        if step["pattern"].search(ln)), None)
            if hit is not None:
                why = f"alert in the klog: {hit.strip()!r}"
        if why is None:
            missing = klog_missing(step, dump)
            if missing is not None:
                why = f"expected line not in the klog: {missing!r}"
        self._report(label, f"{title}, {len(_ALLOC_FAILED.findall(mine))} "
                            f"'alloc failed'", why)


def cmd_script(args) -> None:
    try:
        needs, steps = read_script(args.file)
    except ScriptError as exc:
        _die(f"ERROR: {args.file}: {exc}")
    if args.check:
        print(f"{args.file}: valid")
        return
    seams = make_seams()
    log = open(args.log, "w", encoding="utf-8") if args.log else None
    save_dir = Path(args.log).resolve().parent if args.log else Path.cwd()
    try:
        with _session(args, seams) as session:
            session.open()
            absent = missing_commands(session, needs) if needs else []
            if absent:
                _die(f"ERROR: {args.file} needs {', '.join(absent)}, which this board "
                     f"does not have in {', '.join(NEEDS_DIRS)}; no step was run")
            runner = _Runner(session, print, log, save_dir, args.fail_fast)
            with contextlib.suppress(_Stop):
                runner.execute(steps)
    except ShellError as exc:
        _die(str(exc), exc.code)
    finally:
        if log is not None:
            log.close()
    print(f"{runner.passed} passed, {runner.failed} failed")
    sys.exit(1 if runner.failed else 0)
