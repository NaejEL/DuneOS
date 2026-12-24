"""A third SD target: the board's own card, written over its serial shell (SERIAL-RX-01).

For a board with a UART console and no USB device controller (the M5Stack Core), whose card
can never appear on the PC. One `rb` session per flush carries every file that is not already
on the card, at 460800 baud, and `sha256sum` on the board compares each one. The card is
never listed: dbt names only the paths it is about to write, its manifest records, or the
files of the tree it deploys.
"""
import hashlib
import re
import sys
import time
from dataclasses import dataclass
from pathlib import Path

from . import board_reset as BR
from . import serial_ports as SP
from . import shell as SH
from . import xymodem as XM
from .manifest import data_owner
from . import sdtarget
from .sdtarget import DeployError, SendError, Target, _digest, unsafe_manifest_name

SD = "/sd"
FAST_BAUD = 460800
SHELL_BAUD = 115200
START_FAST_S = 8.0
START_SLOW_S = 8.0
LEAVE_SETTLE_S = 0.4
RECOVER_S = 130.0   # rb waits 99 s for a first byte, then the shell comes back
PROGRESS_EVERY_S = 0.5
MANIFEST_READ_S = 120.0
XM_NAME_MAX = 128
SUM_OPERANDS = 15   # duneos_bin_args holds 16 words: sha256sum and 15 files

_SUM_LINE = re.compile(r"^([0-9a-f]{64})  (/sd/\S.*)$")
_BOARD_LINE = re.compile(r"^board:\s*(\S+)", re.M)
_UNSAFE = re.compile(r"[^A-Za-z0-9._/+@%,=-]")
_DUPLICATE_ICON = re.compile(r"^share/icons/([^/]+)/\d+/[^/]+\.dr$")
_PACK = re.compile(r"^share/icons/([^/]+)/icons\.pack$")


# ---------------------------------------------------------------------------
# What a board is, and which port is its
# ---------------------------------------------------------------------------

def _get(cfg: dict, keys: list[str]):
    for scope in (cfg, cfg.get("board") if isinstance(cfg.get("board"), dict) else {}):
        node = scope
        for k in keys:
            node = node.get(k) if isinstance(node, dict) else None
        if node is not None:
            return node
    return None


def serial_capable(cfg: dict) -> bool:
    """A UART console and no USB file transfer: the card can only be reached through the shell."""
    return (_get(cfg, ["console"]) == "uart"
            and _get(cfg, ["usb", "mtp"]) is None and _get(cfg, ["usb", "msc"]) is None)


def pick_port(records, cli_port, file_port, env_port) -> SP.Resolution:
    """The port to use: the one named, the configured one when it is attached, else the only
    USB-UART bridge. Two bridges are refused, never guessed."""
    records = list(records)

    def find(name):
        for r in records:
            if name in (r.device, r.by_id):
                return r
        return None

    if cli_port:
        return SP.Resolution(device=cli_port, record=find(cli_port), cls=SP.CLASS_OTHER)
    configured = file_port or env_port
    rec = find(configured) if configured else None
    if rec:
        return SP.Resolution(device=configured, record=rec, cls=rec.cls)
    bridges = [r for r in records if r.vid in BR.BRIDGE_VIDS]
    if len(bridges) == 1:
        r = bridges[0]
        return SP.Resolution(device=r.by_id or r.device, record=r, cls=r.cls)
    if not bridges:
        return SP.Resolution(refusal="ERROR: no USB-UART bridge is attached; connect the "
                             "board's USB cable or pass --port <device>")
    return SP.Resolution(refusal=(
        f"ERROR: {len(bridges)} USB-UART bridges are attached; refusing to guess which "
        "board holds the card:\n" + "\n".join(SP._describe(r) for r in bridges)
        + "\n  Pass --port <device>."))


def format_progress(done: int, total: int, elapsed: float) -> str:
    pct = 100 * done // total if total else 100
    if done and elapsed > 0 and total > done:
        left = int(elapsed * (total - done) / done)
        eta = f"{left // 60}:{left % 60:02d} left"
    else:
        eta = "          "
    return f"  {done:>9}/{total} B  {pct:3d}%  {eta}"


# ---------------------------------------------------------------------------
# The link: a shell session that can also run the sender
# ---------------------------------------------------------------------------

class SessionLink:
    """The board through `dbt shell`'s session, so the port lock and the prompt rules are the
    same; `send_batch` takes the line over for one `rb`."""

    def __init__(self, locate, seams: BR.Seams, say=print):
        self.seams = seams
        self.say = say
        self.session = SH.Session(locate, seams, SH.DEFAULT_PROMPT_S, en_reset=True)

    def open(self) -> None:
        try:
            self.session.open(10.0)
            self.session.wait_prompt()
        except SH.ShellError as exc:
            raise DeployError(str(exc).removeprefix("ERROR: ")) from exc

    def port_name(self) -> str:
        return self.session.device or "port chosen at the first transfer"

    def run(self, command: str, timeout: float = 30.0):
        try:
            res = self.session.run(command, timeout)
        except SH.ShellError as exc:
            raise DeployError(str(exc).removeprefix("ERROR: ")) from exc
        if res.outcome != "ok":
            raise DeployError(f"`{command[:40]}` did not finish on the board ({res.outcome})")
        return res.output, res.status

    def send_batch(self, command: str, files, baud: int, progress=None, fallback: str | None = None):
        try:
            return self._send_batch(command, files, baud, progress, fallback)
        except OSError as exc:   # pyserial's SerialException is one
            raise DeployError(f"the serial port was lost during the transfer: {exc}") from exc

    def _send_batch(self, command: str, files, baud: int, progress=None, fallback: str | None = None):
        """Type `command` (which moves the board to `baud` and back) and send `files`. When
        nothing answers at `baud` the board is brought back to 115200 and `fallback` (the same
        transfer with no rate change) is typed instead."""
        ses, seams = self.session, self.seams
        self._call(ses.wait_prompt)
        ses._write(command.encode() + b"\r\n")
        seams.sleep(0.25)
        ses.ser.baudrate = baud
        ses._reset_input()
        sender = XM.Sender(ses.ser, progress, now=seams.monotonic, sleep=seams.sleep)
        started = sender.wait_start(START_FAST_S)
        if not started and baud != SHELL_BAUD:
            self.say(f"  nothing answered at {baud} baud; trying {SHELL_BAUD}")
            ses.ser.write(bytes([XM.CAN]) * 5)
            seams.sleep(LEAVE_SETTLE_S)
            ses.ser.baudrate = SHELL_BAUD
            ses._reset_input()
            sender = XM.Sender(ses.ser, progress, now=seams.monotonic, sleep=seams.sleep)
            started = sender.wait_start(START_SLOW_S)
            if not started:
                ses.ser.write(bytes([XM.CAN]) * 5)
                self._call(ses.wait_prompt, RECOVER_S)
                if fallback:
                    ses._write(fallback.encode() + b"\r\n")
                    seams.sleep(0.25)
                    ses._reset_input()
                    sender = XM.Sender(ses.ser, progress, now=seams.monotonic, sleep=seams.sleep)
                    started = sender.wait_start(START_SLOW_S)
        if not started:
            ses.ser.write(bytes([XM.CAN]) * 5)
            result = XM.BatchResult()
            for name, _ in files:
                result.failed[name] = "the board's rb did not ask for a file"
            self._leave()
            return result
        result = sender.send_batch(files)
        self._leave()
        return result

    def _call(self, fn, *args):
        try:
            return fn(*args)
        except SH.ShellError as exc:
            raise DeployError(str(exc).removeprefix("ERROR: ")) from exc

    def _leave(self) -> None:
        self.seams.sleep(LEAVE_SETTLE_S)
        self.session.ser.baudrate = SHELL_BAUD
        self.session._reset_input()
        self._call(self.session.wait_prompt, RECOVER_S)

    def close(self) -> None:
        self.session.__exit__(None, None, None)


# ---------------------------------------------------------------------------
# The target
# ---------------------------------------------------------------------------

@dataclass
class _Item:
    rel: str
    data: bytes
    digest: str
    want: dict | None      # the manifest record, None for a file dbt does not record
    ask_card: bool         # the manifest does not vouch for it: look at the card first


class SerialTarget(Target):
    def __init__(self, link, force: bool = False, baud: int = FAST_BAUD,
                 expected_board: str | None = None, say=print, monotonic=time.monotonic):
        super().__init__(force)
        self.link = link
        self.baud = baud
        self.expected_board = expected_board
        self.say = say
        self.monotonic = monotonic
        self._ready_done = False
        self._queue: dict[str, _Item] = {}
        self._packs: set[str] = set()
        self.omitted: list[str] = []
        self.blocks = 0
        self.resent = 0
        self.bytes_sent = 0
        self.seconds = 0.0
        self._last_progress = 0.0
        self._batch_start = 0.0
        self._reasons: dict[str, str] = {}
        self._manifest_raw: bytes | None = None
        self._culprits: set[str] = set()

    # ----- identity ------------------------------------------------------------

    def describe(self) -> str:
        return f"serial shell ({self.link.port_name()}, rb at {self.baud} baud)"

    def display(self, rel: str) -> str:
        return f"{SD}/{rel} on the board"

    # ----- the board -------------------------------------------------------------

    def _ready(self) -> None:
        if self._ready_done:
            return
        self.link.open()
        out, status = self.link.run("cat /board.info")
        found = _BOARD_LINE.search(out) if status == 0 else None
        if not found:
            raise DeployError("the shell on this port does not answer `cat /board.info`; "
                              "it is not a DuneOS shell")
        if self.expected_board and found[1] != self.expected_board:
            raise DeployError(f"the board on this port is {found[1]}, but this deploy is for "
                              f"{self.expected_board}; nothing was written")
        out, status = self.link.run("cat /proc/mounts")
        if status != 0 or not any(len(c := ln.split()) >= 2 and c[1] == SD
                                  for ln in out.splitlines()):
            raise DeployError("no SD card is mounted on the board (nothing on /sd); "
                              "insert a card and reset the board")
        self._ready_done = True

    def _load_entries(self) -> dict:
        first = self._entries is None
        entries = super()._load_entries()
        if first:
            for rel in [r for r in entries if unsafe_manifest_name(r) or _UNSAFE.search(r)]:
                del entries[rel]
                self.say(f"  dropped from the manifest: {rel!r} (a name the shell would misread)")
        return entries

    def _sums(self, rels) -> dict[str, str]:
        """The sha256 of each of `rels` on the card; a missing file is absent from the answer."""
        have: dict[str, str] = {}
        rels = list(rels)
        while rels:
            cmd = "sha256sum"
            taken = 0
            for rel in rels:
                trial = f"{cmd} {SD}/{rel}"
                if taken and (taken >= SUM_OPERANDS or SH.check_command(trial) is not None):
                    break
                cmd = trial
                taken += 1
            out, _ = self.link.run(cmd)
            for line in out.splitlines():
                m = _SUM_LINE.match(line.strip())
                if m:
                    have[m[2][len(SD) + 1:]] = m[1]
            rels = rels[taken:]
        return have

    def _read_root(self, name: str) -> bytes | None:
        self._ready()
        out, status = self.link.run(f"cat {SD}/{name}", MANIFEST_READ_S)
        if status != 0 and "No such file" not in out:
            raise DeployError(f"cannot read {SD}/{name} on the board ({out.strip()[:80] or 'cat failed'}); "
                              "nothing was written, so the manifest is not replaced")
        raw = out.encode("utf-8") if status == 0 and out else None
        self._manifest_raw = raw
        return raw

    def get_file(self, rel: str) -> bytes:
        raise DeployError("reading a file back is not available over the serial shell "
                          "(screenshots need a board with USB file transfer)")

    def ensure_dir(self, rel: str) -> None:
        """rb creates the folders of every name it receives."""

    def _card_size(self, rel: str):
        return None

    def _write(self, rel: str, src: Path) -> None:
        raise NotImplementedError("a serial deploy sends its files in one batch (flush)")

    def _delete(self, rel: str) -> None:
        if unsafe_manifest_name(rel) or _UNSAFE.search(rel) or self._bad_name(rel):
            raise SendError("refusing to remove a name the shell would misread: "
                            "the manifest on the card names it")
        self._ready()
        out, status = self.link.run(f"rm {SD}/{rel}")
        if status not in (0, None) and "No such file" not in out:
            raise SendError(f"cannot remove: {out.strip() or 'rm failed'}")

    # ----- queueing --------------------------------------------------------------

    @staticmethod
    def _bad_name(rel: str) -> str | None:
        if len(rel.encode("utf-8")) > XM_NAME_MAX:
            return f"name is over {XM_NAME_MAX} bytes (rb's limit)"
        if _UNSAFE.search(rel):
            return "name holds a character the shell would read as syntax"
        return None

    def _queue_item(self, rel: str, data: bytes, want: dict | None, ask_card: bool) -> None:
        digest = hashlib.sha256(data).hexdigest()
        self._queue[rel] = _Item(rel, data, digest, want, ask_card)

    def put_file(self, rel: str, src: Path) -> str:
        m = _PACK.match(rel)
        if m:
            self._packs.add(m[1])
        why = self._bad_name(rel)
        if why:
            self.failed.append((rel, why))
            print(f"  ERROR: {rel}: {why}", file=sys.stderr)
            return "failed"
        entries = self._load_entries()
        size, digest = _digest(src)
        want = {"size": size, "sha256": digest}
        owner = data_owner(rel)
        if owner:
            want["app"] = owner
        rec = entries.get(rel)
        if not self.force and rec and rec["size"] == size and rec["sha256"] == digest:
            if owner:
                rec["app"] = owner
            self.skipped.append(rel)
            return "skipped"
        self._queue_item(rel, src.read_bytes(), want, ask_card=not self.force)
        return "sent"

    def put_bytes(self, rel: str, data: bytes) -> str:
        why = self._bad_name(rel)
        if why:
            self.failed.append((rel, why))
            return "failed"
        self._queue_item(rel, data, None, ask_card=False)
        return "written"

    # ----- the transfer ------------------------------------------------------------

    def _progress(self, done: int, total: int) -> None:
        now = self.monotonic()
        if now - self._last_progress < PROGRESS_EVERY_S and done < total:
            return
        self._last_progress = now
        print("\r" + format_progress(done, total, now - self._batch_start), end="", flush=True)

    def _drop_duplicates(self, items):
        """Q1: the packs hold every image, so a theme with a pack does not get its files one by one."""
        kept = []
        for it in items:
            m = _DUPLICATE_ICON.match(it.rel)
            if m and m[1] in self._packs:
                self.omitted.append(it.rel)
            else:
                kept.append(it)
        return kept

    def flush(self) -> None:
        if not self._queue:
            return
        self._ready()
        entries = self._load_entries()
        items = self._drop_duplicates(list(self._queue.values()))
        self._queue = {}

        asking = [i for i in items if i.ask_card]
        on_card = self._sums(i.rel for i in asking) if asking else {}
        todo = []
        for it in items:
            if it.ask_card and on_card.get(it.rel) == it.digest:
                self.skipped.append(it.rel)
                entries[it.rel] = it.want
            else:
                todo.append(it)

        for attempt in (1, 2):
            if not todo:
                break
            todo = self._deliver(todo, attempt == 2)
        for it in todo:
            why = self._reasons.get(it.rel, "checksum differs after a second send")
            entries.pop(it.rel, None)
            self.failed.append((it.rel, why))
            print(f"  ERROR: {it.rel}: {why}", file=sys.stderr)

    def _clear_part(self, it) -> bool:
        """Before a file that stopped a batch is sent again: remove its `<name>.part` only when it
        is provably what an earlier rb of this run left, the same bytes as the start of the file
        being sent. Any other file by that name is the owner's: it stays and the file is reported."""
        part = f"{it.rel}.part"
        out, status = self.link.run(f"wc -c {SD}/{part}")
        m = re.match(r"\s*(\d+)\b", out) if status == 0 else None
        if not m:
            return True                       # nothing there
        size = int(m[1])
        if size <= len(it.data) and self._sums([part]).get(part) == hashlib.sha256(it.data[:size]).hexdigest():
            self.link.run(f"rm -f {SD}/{part}")
            return True
        self._reasons[it.rel] = (f"{SD}/{part} is in the way and is not what this deploy left "
                                 "(remove it if it is a leftover); it was not touched")
        return False

    def _deliver(self, todo, last: bool):
        """Send `todo` in one rb session and check each file rb reported received. A received file
        that does not match is removed from the card; a file rb never received is not touched
        (the card still holds whatever it held). Both are returned, the file that stopped the
        batch last, so it cannot block the others again."""
        entries = self._load_entries()
        self._batch_start = self.monotonic()
        refused = [it for it in todo if it.rel in self._culprits and not self._clear_part(it)]
        todo = [it for it in todo if it not in refused]
        if not todo:
            return refused
        files = [(i.rel, i.data) for i in todo]
        cmd = (f"cd {SD} && stty {self.baud} && rb -y; stty {SHELL_BAUD}"
               if self.baud != SHELL_BAUD else f"cd {SD} && rb -y")
        total = sum(len(d) for _, d in files)
        self.say(f"  sending {len(files)} file(s), {total} B, with rb")
        result = self.link.send_batch(cmd, files, self.baud, self._progress,
                                      fallback=f"cd {SD} && rb -y")
        print()
        self.blocks += result.blocks
        self.resent += result.resent
        self.seconds += result.seconds
        self.link.run("cd /")
        self._reasons.update(result.failed)
        self._culprits = {n for n, why in result.failed.items() if not why.startswith("not sent")}

        got = set(result.sent)
        received = [i for i in todo if i.rel in got]
        sums = self._sums(i.rel for i in received) if received else {}
        bad = []
        for it in todo:
            if it.rel in got and sums.get(it.rel) == it.digest:
                self.bytes_sent += len(it.data)
                if it.want is not None:
                    self.sent.append(it.rel)
                    entries[it.rel] = it.want
            else:
                bad.append(it)
                if it.rel in got and it.rel in sums:
                    self._delete(it.rel)
        bad.sort(key=lambda i: i.rel in self._culprits)
        bad += refused
        if bad and not last:
            self.say(f"  {len(bad)} file(s) did not arrive or did not match; sending them once more")
        return bad

    def close(self) -> None:
        """The files first, each checked on the board, then the manifest, last and in its own small
        session: it lists only files confirmed on the card, so a deploy cut at any step leaves a
        manifest that never vouches for a file that is not there."""
        try:
            self._load_entries()
        except (DeployError, SendError, OSError):
            pass
        refuse = self.refuse_to_replace_manifest()
        self.flush()
        if not refuse:
            body = self.manifest_body()
            if body != self._manifest_raw:
                self.put_bytes(sdtarget.MANIFEST_NAME, body)
                self.flush()
        self.link.close()

    def release(self) -> None:
        self.link.close()

    def summary(self) -> str:
        line = super().summary()
        if self.sent:
            rate = f"{self.bytes_sent / max(self.seconds, 0.001) / 1024:.1f} KiB/s"
            pct = 100.0 * self.resent / self.blocks if self.blocks else 0.0
            line += (f"\n    {self.bytes_sent} B in {self.seconds:.0f} s ({rate}); "
                     f"{self.resent} of {self.blocks} blocks resent ({pct:.2f} %)")
        if self.omitted:
            line += (f"\n    {len(self.omitted)} single icon image(s) not sent: "
                     "the icons.pack files hold them")
        return line



def open_serial(args, board: str | None, force: bool, seams: BR.Seams | None = None) -> SerialTarget:
    """The serial target the command line asks for. The shell session starts at the first use,
    so nothing is opened (and the board is not reset) before dbt has something to send."""
    import os
    seams = seams or SH.make_seams()
    cli_port = getattr(args, "port", None)
    usb = getattr(args, "usb", None)
    given = getattr(args, "serial", None)
    if not cli_port and given:
        cli_port = given

    def locate():
        records = seams.list_records()
        if usb:
            return SP.resolve_usb(records, usb)
        return pick_port(records, cli_port, SP.read_port_file(), os.environ.get("DUNEOS_PORT"))

    baud = getattr(args, "baud", None) or FAST_BAUD
    link = SessionLink(locate, seams)
    target = SerialTarget(link, force=force, baud=baud, expected_board=board)
    print(f"Target: {target.describe()}")
    return target
