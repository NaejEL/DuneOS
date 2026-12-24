"""Where `dbt` writes the SD card: a directory, or the board itself over MTP (DEPLOY-01).

One interface for "the SD root" with two implementations, and a pure resolution
(`resolve_target`) over injected records, in the manner of `serial_ports.resolve_port`.
A file is replaced by deleting the object and sending the new one (the responder
has no rename and no SetObjectPropValue), and skipped when the deploy manifest
kept on the card says it has not changed.
"""
import hashlib
import json
import re
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable

from .constants import DUNEOS_ROOT
from .manifest import data_owner

MANIFEST_NAME = ".dbt-deploy.json"
DEVICE_ID_VID = 0x303A
DEVICE_ID_PID = 0x4DAE
ROOT_HANDLE = 0
MTP_NAME_MAX = 63
PROGRAM = re.compile(r"(?:bin|apps)/[^/]+\.dap", re.IGNORECASE)


class DeployError(Exception):
    """The push cannot go on: the card or the device is gone."""


class DeviceGone(DeployError):
    pass


class DeviceBusy(DeployError):
    pass


class LibmtpMissing(DeployError):
    pass


class SendError(Exception):
    """One file failed; the push goes on with the rest."""


def unsafe_manifest_name(rel: str) -> bool:
    """A name read back from the card that dbt must never act on: empty, absolute, with a `..`
    component, a backslash or a control character. Applies to every target."""
    return (not rel or rel.startswith("/") or ".." in rel.split("/") or "\\" in rel
            or any(ord(c) < 0x20 for c in rel))


@dataclass(frozen=True)
class MtpDevice:
    bus: int
    devnum: int
    vid: int
    pid: int
    serial: str | None = None

    @property
    def is_duneos(self) -> bool:
        return (self.vid, self.pid) == (DEVICE_ID_VID, DEVICE_ID_PID)

    @property
    def label(self) -> str:
        return f"{self.bus}:{self.devnum} (serial {self.serial or 'unknown'})"


@dataclass(frozen=True)
class MtpEntry:
    handle: int
    name: str
    size: int
    is_folder: bool


# ---------------------------------------------------------------------------
# Targets
# ---------------------------------------------------------------------------

def _digest(src: Path) -> tuple[int, str]:
    h = hashlib.sha256()
    size = 0
    with open(src, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 16), b""):
            h.update(chunk)
            size += len(chunk)
    return size, h.hexdigest()


class Target:
    """The SD root. Subclasses supply the four primitives below."""

    def __init__(self, force: bool = False):
        self.force = force
        self.sent: list[str] = []
        self.skipped: list[str] = []
        self.failed: list[tuple[str, str]] = []
        self._entries: dict | None = None

    def describe(self) -> str:
        raise NotImplementedError

    def display(self, rel: str) -> str:
        return f"{self.describe()}/{rel}"

    def _card_size(self, rel: str) -> int | None:
        raise NotImplementedError

    def _write(self, rel: str, src: Path) -> None:
        raise NotImplementedError

    def _read_root(self, name: str) -> bytes | None:
        raise NotImplementedError

    def ensure_dir(self, rel: str) -> None:
        raise NotImplementedError

    def get_file(self, rel: str) -> bytes:
        """The bytes of `rel` on the card. Raises DeployError when it is missing."""
        raise NotImplementedError

    def _delete(self, rel: str) -> None:
        """Remove the file `rel` from the card; a file already gone is not an error."""
        raise NotImplementedError

    def _load_entries(self) -> dict:
        if self._entries is None:
            entries: dict = {}
            try:
                raw = self._read_root(MANIFEST_NAME)
                data = json.loads(raw.decode("utf-8")) if raw else {}
                files = data.get("files", {}) if isinstance(data, dict) else {}
                for rel, e in files.items():
                    if (isinstance(e, dict) and isinstance(e.get("size"), int)
                            and isinstance(e.get("sha256"), str)):
                        kept = {"size": e["size"], "sha256": e["sha256"]}
                        if isinstance(e.get("app"), str):
                            kept["app"] = e["app"]
                        entries[rel] = kept
            except (ValueError, UnicodeDecodeError, AttributeError):
                entries = {}
                self.manifest_unreadable = True
            except BaseException:
                # The read itself failed: what is on the card is unknown, so it is never replaced.
                self._entries = {}
                self.manifest_unreadable = True
                raise
            self._entries = entries
        return self._entries

    def put_file(self, rel: str, src: Path) -> str:
        """'sent', 'skipped' or 'failed'. Raises DeployError when the push cannot go on."""
        entries = self._load_entries()
        size, digest = _digest(src)
        want = {"size": size, "sha256": digest}
        card = self._card_size(rel)
        owner = data_owner(rel)
        if owner:
            want["app"] = owner
        recorded = entries.get(rel)
        same = (recorded is not None and recorded["size"] == size
                and recorded["sha256"] == digest)
        if not self.force and same and card == size:
            if owner:
                recorded["app"] = owner
            self.skipped.append(rel)
            return "skipped"
        try:
            self._write(rel, src)
        except SendError as exc:
            entries.pop(rel, None)
            self.failed.append((rel, str(exc)))
            print(f"  ERROR: {rel}: {exc}", file=sys.stderr)
            return "failed"
        entries[rel] = want
        self.sent.append(rel)
        return "sent"

    def sweep_app(self, app: str, keep) -> list[str]:
        """Remove from the card the files the deploy manifest recorded for `app` that
        are not in `keep`, and drop them from the manifest. Never touches a file it did
        not record, nor another app's. Returns the paths removed."""
        stale = [r for r, e in self._load_entries().items()
                 if e.get("app") == app and r not in keep]
        return self._sweep(stale, f"no longer shipped by {app}")

    def sweep_programs(self, keep) -> list[str]:
        """The same for programs: the recorded `bin/*.dap` and `apps/*.dap` that are not in
        `keep`. The card is FAT, so names compare without case. Returns the paths removed."""
        kept = {rel.casefold() for rel in keep}
        stale = [r for r in self._load_entries()
                 if PROGRAM.fullmatch(r) and r.casefold() not in kept]
        return self._sweep(stale, "no longer shipped by the profile")

    def _sweep(self, stale, why: str) -> list[str]:
        entries = self._load_entries()
        gone = []
        for rel in sorted(stale):
            if unsafe_manifest_name(rel):
                del entries[rel]
                print(f"  dropped from the manifest: {rel!r} (a name dbt never acts on)")
                continue
            try:
                self._delete(rel)
            except SendError as exc:
                self.failed.append((rel, str(exc)))
                print(f"  ERROR: {rel}: {exc}", file=sys.stderr)
                continue
            del entries[rel]
            gone.append(rel)
            print(f"  removed  {self.display(rel)}  ({why})")
        return gone

    def put_bytes(self, rel: str, data: bytes) -> str:
        """Always rewritten, never recorded in the manifest or the sent count."""
        with tempfile.TemporaryDirectory(prefix="dbt-put-") as tmp:
            src = Path(tmp) / "payload"
            src.write_bytes(data)
            try:
                self._write(rel, src)
            except SendError as exc:
                self.failed.append((rel, str(exc)))
                print(f"  ERROR: {rel}: {exc}", file=sys.stderr)
                return "failed"
        return "written"

    def release(self) -> None:
        """Let go of the device without touching the card (a read-only use)."""

    def manifest_body(self) -> bytes:
        entries = self._load_entries()
        return json.dumps({"version": 1, "files": dict(sorted(entries.items()))},
                          indent=1).encode("utf-8")

    manifest_unreadable = False   # the card's manifest could not be parsed: it is never replaced

    def refuse_to_replace_manifest(self) -> bool:
        if not self.manifest_unreadable:
            return False
        self.failed.append((MANIFEST_NAME, "the manifest on the card could not be read; left untouched "
                            "(fix or remove it, then deploy again)"))
        return True

    def close(self) -> None:
        """Record the deploy manifest on the card."""
        if self.refuse_to_replace_manifest():
            return
        self.put_bytes(MANIFEST_NAME, self.manifest_body())

    def summary(self) -> str:
        line = f"{len(self.sent)} sent, {len(self.skipped)} skipped, {len(self.failed)} failed"
        for rel, why in self.failed:
            line += f"\n    failed: {rel}: {why}"
        return line


class DirTarget(Target):
    def __init__(self, root: Path, force: bool = False):
        super().__init__(force)
        self.root = root

    def describe(self) -> str:
        return str(self.root)

    def _card_size(self, rel: str) -> int | None:
        try:
            p = self.root / rel
            return p.stat().st_size if p.is_file() else None
        except OSError:
            return None

    def _write(self, rel: str, src: Path) -> None:
        import shutil
        try:
            if not self.root.is_dir():
                raise FileNotFoundError(2, "destination is gone")
            dest = self.root / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dest)
        except OSError as exc:
            raise DeployError(f"cannot write {rel} to {self.root}: "
                              f"{exc.strerror or exc}") from exc

    def _read_root(self, name: str) -> bytes | None:
        try:
            return (self.root / name).read_bytes()
        except OSError:
            return None

    def get_file(self, rel: str) -> bytes:
        try:
            return (self.root / rel).read_bytes()
        except OSError as exc:
            raise DeployError(f"cannot read {rel} from {self.root}: "
                              f"{exc.strerror or exc}") from exc

    def _delete(self, rel: str) -> None:
        path = self.root / rel
        try:
            path.unlink(missing_ok=True)
        except OSError as exc:
            raise SendError(f"cannot remove: {exc.strerror or exc}") from exc
        for parent in path.parents:
            if parent == self.root:
                break
            try:
                parent.rmdir()
            except OSError:
                break

    def ensure_dir(self, rel: str) -> None:
        try:
            (self.root / rel).mkdir(parents=True, exist_ok=True)
        except OSError as exc:
            raise DeployError(f"cannot create {rel} on {self.root}: "
                              f"{exc.strerror or exc}") from exc


class MtpTarget(Target):
    def __init__(self, backend, device: MtpDevice, force: bool = False):
        super().__init__(force)
        self.backend = backend
        self.device = device
        self._dirs: dict[str, int] = {"": ROOT_HANDLE}
        self._kids: dict[int, dict[str, MtpEntry]] = {}

    def describe(self) -> str:
        return f"MTP device {self.device.label}"

    def display(self, rel: str) -> str:
        return f"{self.describe()}:/{rel}"

    def _children(self, handle: int) -> dict[str, MtpEntry]:
        if handle not in self._kids:
            self._kids[handle] = {e.name: e for e in self.backend.list_folder(handle)}
        return self._kids[handle]

    def _guard(self, rel: str, fn):
        try:
            return fn()
        except DeviceGone as exc:
            raise DeployError(f"device gone while writing {rel}: {exc}") from exc

    def _dir_handle(self, rel_dir: str) -> int:
        if rel_dir in self._dirs:
            return self._dirs[rel_dir]
        parent_rel, _, name = rel_dir.rpartition("/")
        parent = self._dir_handle(parent_rel)
        found = self._children(parent).get(name)
        if found is not None:
            if not found.is_folder:
                raise DeployError(f"{rel_dir} exists on the card and is not a folder")
            handle = found.handle
        else:
            if len(name.encode("utf-8")) > MTP_NAME_MAX:
                raise SendError(f"folder name '{name}' is over {MTP_NAME_MAX} bytes")
            handle = self.backend.create_folder(parent, name)
            self._children(parent)[name] = MtpEntry(handle, name, 0, True)
        self._dirs[rel_dir] = handle
        return handle

    def ensure_dir(self, rel: str) -> None:
        if rel:
            try:
                self._guard(rel, lambda: self._dir_handle(rel.strip("/")))
            except SendError as exc:
                raise DeployError(str(exc)) from exc

    def _lookup(self, rel: str) -> tuple[int | None, str, MtpEntry | None]:
        parent_rel, _, name = rel.rpartition("/")
        if parent_rel and parent_rel not in self._dirs:
            # Do not create folders just to ask whether a file exists there.
            segs = parent_rel.split("/")
            handle = ROOT_HANDLE
            for i, seg in enumerate(segs):
                key = "/".join(segs[:i + 1])
                if key in self._dirs:
                    handle = self._dirs[key]
                    continue
                found = self._children(handle).get(seg)
                if found is None or not found.is_folder:
                    return None, name, None
                handle = found.handle
                self._dirs[key] = handle
            return handle, name, self._children(handle).get(name)
        parent = self._dirs.get(parent_rel, ROOT_HANDLE)
        return parent, name, self._children(parent).get(name)

    def _card_size(self, rel: str) -> int | None:
        _, _, entry = self._guard(rel, lambda: self._lookup(rel))
        return entry.size if entry is not None and not entry.is_folder else None

    def _write(self, rel: str, src: Path) -> None:
        name = rel.rpartition("/")[2]
        if len(name.encode("utf-8")) > MTP_NAME_MAX:
            raise SendError(f"name is over {MTP_NAME_MAX} UTF-8 bytes (responder limit)")

        def go():
            parent = self._dir_handle(rel.rpartition("/")[0])
            kids = self._children(parent)
            old = kids.get(name)
            if old is not None and not old.is_folder:
                self.backend.delete(old.handle)
                del kids[name]
            handle = self.backend.send_file(parent, name, src)
            kids[name] = MtpEntry(handle, name, src.stat().st_size, False)

        self._guard(rel, go)

    def _delete(self, rel: str) -> None:
        def go():
            parent, name, entry = self._lookup(rel)
            if entry is None or entry.is_folder:
                return
            self.backend.delete(entry.handle)
            self._children(parent).pop(name, None)

        self._guard(rel, go)

    def _read_root(self, name: str) -> bytes | None:
        try:
            entry = self._children(ROOT_HANDLE).get(name)
            return self.backend.read_file(entry.handle) if entry else None
        except SendError:
            return None
        except DeviceGone as exc:
            raise DeployError(f"device gone while reading {name}: {exc}") from exc

    def get_file(self, rel: str) -> bytes:
        self._kids.clear()
        _, _, entry = self._guard(rel, lambda: self._lookup(rel))
        if entry is None or entry.is_folder:
            raise DeployError(f"{rel} not found on {self.describe()}")
        try:
            return self._guard(rel, lambda: self.backend.read_file(entry.handle))
        except SendError as exc:
            raise DeployError(f"cannot read {rel} from {self.describe()}: {exc}") from exc

    def release(self) -> None:
        self.backend.close()

    def close(self) -> None:
        super().close()
        self.backend.close()


# ---------------------------------------------------------------------------
# Resolution (pure)
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class UsbBlock:
    """A block device whose USB ancestor reported idVendor/idProduct."""
    dev: str
    vid: int
    pid: int


@dataclass(frozen=True)
class Mount:
    device: str
    mountpoint: str


@dataclass
class Inputs:
    mtp_devices: list = field(default_factory=list)
    mtp_error: str | None = None
    msc_volumes: list = field(default_factory=list)
    marker_volumes: list = field(default_factory=list)
    sd_hint: str | None = None
    serial_board: bool = False   # UART console, no USB file transfer: only the serial shell reaches the card


@dataclass(frozen=True)
class Choice:
    kind: str | None = None
    path: str | None = None
    device: MtpDevice | None = None
    refusal: str | None = None
    notes: tuple = ()


_BUS_DEV = re.compile(r"^(\d+):(\d+)$")


def msc_mountpoints(blocks, mounts) -> list[str]:
    """Mount points of DuneOS MSC volumes: a mount whose device is a DuneOS
    block device or one of its partitions."""
    ours = [b.dev for b in blocks if (b.vid, b.pid) == (DEVICE_ID_VID, DEVICE_ID_PID)]
    out = []
    for m in mounts:
        for dev in ours:
            if m.device == dev or (m.device.startswith(dev)
                                   and m.device[len(dev):].lstrip("p").isdigit()):
                if m.mountpoint not in out:
                    out.append(m.mountpoint)
                break
    return out


def _pick_mtp(devices, selector: str) -> tuple[MtpDevice | None, str | None]:
    ours = [d for d in devices if d.is_duneos]
    if selector:
        m = _BUS_DEV.match(selector)
        if m:
            hits = [d for d in ours if (d.bus, d.devnum) == (int(m[1]), int(m[2]))]
        else:
            hits = [d for d in ours if d.serial == selector]
        if len(hits) == 1:
            return hits[0], None
        if not hits:
            return None, (f"no DuneOS MTP device matches '{selector}'"
                          + _listing(ours))
        return None, (f"'{selector}' is ambiguous: {len(hits)} DuneOS devices carry it "
                      "(every board has the same serial); name one as bus:devnum"
                      + _listing(hits))
    if len(ours) == 1:
        return ours[0], None
    if not ours:
        return None, "no DuneOS MTP device (303a:4dae) is connected"
    return None, ("several DuneOS MTP devices are connected; name one with "
                  "--mtp <bus:devnum>" + _listing(ours))


def _listing(devices) -> str:
    return "".join(f"\n    {d.label}" for d in devices)


def _directory_choice(inputs: Inputs, notes, is_dir) -> Choice | None:
    for kind, vols in (("DuneOS MSC volume", inputs.msc_volumes),
                       ("volume holding " + MANIFEST_NAME, inputs.marker_volumes)):
        if len(vols) == 1:
            return Choice("dir", path=vols[0], notes=tuple(notes))
        if len(vols) > 1:
            return Choice(refusal=f"several mounted {kind}s; name one with --to <path>"
                          + "".join(f"\n    {v}" for v in vols))
    if inputs.sd_hint and is_dir(inputs.sd_hint):
        return Choice("dir", path=inputs.sd_hint, notes=tuple(notes))
    return None


def resolve_target(to: str | None, mtp: str | None, inputs: Inputs,
                   is_dir: Callable[[str], bool] = lambda p: Path(p).is_dir(),
                   serial: str | None = None) -> Choice:
    """Which SD root a command writes. `to` (a positional path or --to) always wins and
    nothing is probed; `mtp` is None (not asked), "" (--mtp) or a selector; `serial` is None
    (not asked), "" (--serial) or a port. A board with no USB file transfer is never sent to
    an MTP device: after a mounted card and `.duneos_sd`, it is the serial shell."""
    if to:
        return Choice("dir", path=to)
    if serial is not None:
        return Choice("serial", path=serial or None)
    notes: list[str] = []
    if inputs.serial_board:
        if mtp is not None:
            return Choice(refusal="this board has no MTP: its card is reached through the "
                          "serial shell (--serial), or by a path to a mounted card")
        return _directory_choice(inputs, notes, is_dir) or Choice("serial")
    if mtp is not None:
        if inputs.mtp_error:
            return Choice(refusal=inputs.mtp_error)
        dev, why = _pick_mtp(inputs.mtp_devices, mtp)
        return Choice("mtp", device=dev) if dev else Choice(refusal=why)

    if inputs.mtp_error:
        notes.append(f"MTP skipped: {inputs.mtp_error}")
    else:
        dev, why = _pick_mtp(inputs.mtp_devices, "")
        if dev:
            return Choice("mtp", device=dev, notes=tuple(notes))
        if any(d.is_duneos for d in inputs.mtp_devices):
            return Choice(refusal=why)

    found = _directory_choice(inputs, notes, is_dir)
    if found:
        return found
    looked = ["a DuneOS MTP device (303a:4dae)", "a mounted DuneOS MSC volume",
              f"a mounted volume holding {MANIFEST_NAME}",
              ".duneos_sd" + (f" (names {inputs.sd_hint}, which is not a directory)"
                              if inputs.sd_hint else " (absent or empty)")]
    return Choice(refusal="no SD card target found. Looked for:\n  - "
                  + "\n  - ".join(looked)
                  + "\nPass the path (or --to <path>), or --mtp.", notes=tuple(notes))


# ---------------------------------------------------------------------------
# Real inputs
# ---------------------------------------------------------------------------

_provider = None


def set_provider(provider) -> None:
    """Inject the MTP provider (tests); None restores the libmtp one."""
    global _provider
    _provider = provider


def get_provider():
    global _provider
    if _provider is None:
        from .mtp_libmtp import LibmtpProvider
        _provider = LibmtpProvider()
    return _provider


def read_mounts(text: str) -> list[Mount]:
    out = []
    for line in text.splitlines():
        cols = line.split()
        if len(cols) >= 2:
            out.append(Mount(cols[0], cols[1].replace("\\040", " ")))
    return out


def collect_usb_blocks(block_root: Path = Path("/sys/class/block")) -> list[UsbBlock]:
    out = []
    try:
        entries = sorted(block_root.iterdir())
    except OSError:
        return out
    for e in entries:
        try:
            real = e.resolve()
        except OSError:
            continue
        for anc in (real, *real.parents):
            vid, pid = anc / "idVendor", anc / "idProduct"
            if vid.is_file() and pid.is_file():
                try:
                    out.append(UsbBlock(f"/dev/{e.name}", int(vid.read_text(), 16),
                                        int(pid.read_text(), 16)))
                except (OSError, ValueError):
                    pass
                break
    return out


def _candidate_mountpoints() -> list[str]:
    if sys.platform == "win32":
        import string
        return [f"{c}:\\" for c in string.ascii_uppercase if Path(f"{c}:\\").exists()]
    if sys.platform == "darwin":
        vol = Path("/Volumes")
        return [str(p) for p in sorted(vol.iterdir())] if vol.is_dir() else []
    try:
        mounts = read_mounts(Path("/proc/mounts").read_text())
    except OSError:
        return []
    return [m.mountpoint for m in mounts if m.device.startswith("/dev/")]


def _has_marker(mountpoint: str) -> bool:
    # A root-only mount (an EFI partition with dmask=0077) raises EACCES here.
    try:
        return (Path(mountpoint) / MANIFEST_NAME).is_file()
    except OSError:
        return False


def gather_directories() -> Inputs:
    inputs = Inputs()
    if sys.platform.startswith("linux"):
        try:
            mounts = read_mounts(Path("/proc/mounts").read_text())
            inputs.msc_volumes = msc_mountpoints(collect_usb_blocks(), mounts)
        except OSError:
            pass
    inputs.marker_volumes = [p for p in _candidate_mountpoints()
                             if _has_marker(p) and p not in inputs.msc_volumes]
    hint = DUNEOS_ROOT / ".duneos_sd"
    if hint.is_file():
        inputs.sd_hint = hint.read_text(encoding="utf-8").strip() or None
    return inputs


def gather(directories: bool, mtp: bool = True) -> Inputs:
    inputs = gather_directories() if directories else Inputs()
    if not mtp:
        return inputs
    try:
        inputs.mtp_devices = list(get_provider().detect())
    except DeployError as exc:
        inputs.mtp_error = str(exc)
    return inputs


def explicit_path(args) -> str | None:
    for name in ("to", "path", "sd_path"):
        v = getattr(args, name, None)
        if v:
            return str(v)
    return None


BUSY_HINT = ("another program (gvfs or a file manager) may hold the device. Unmount "
             "it (gio mount -u <the board's mtp:// location>, or eject it in the file "
             "manager) and retry.")


def default_board() -> str | None:
    """The board a command works for when it names none: the developer's selected one."""
    from . import requires
    return requires.active_board(DUNEOS_ROOT)


def _serial_board(board: str | None) -> bool:
    if not board:
        return False
    from . import requires
    from .serialtarget import serial_capable
    cfg = requires.load_board_cfg(board, DUNEOS_ROOT)
    return bool(cfg) and serial_capable(cfg)


def open_target(args, *, auto: bool, must_exist: bool = True,
                board: str | None = None) -> Target | None:
    """The target the command line asks for, printed before anything is written.
    None when no target was named and `auto` is False (buildall). With
    `must_exist` False a missing explicit directory is created (a staging tree).
    `board` is the board the files are for (a profile's), else the active one."""
    force = bool(getattr(args, "force", False))
    to = explicit_path(args)
    mtp = getattr(args, "mtp", None)
    serial = getattr(args, "serial", None)
    if to:
        root = Path(to)
        if not root.exists():
            if must_exist:
                sys.exit(f"ERROR: SD path does not exist: {root}")
            try:
                root.mkdir(parents=True)
            except OSError as exc:
                sys.exit(f"ERROR: cannot create {root}: {exc.strerror or exc}")
        print(f"Target: directory {root}")
        return DirTarget(root, force)
    if serial is None and mtp is None and getattr(args, "baud", None):
        serial = ""
    if mtp is None and serial is None and not auto:
        return None
    if board is None:
        board = default_board()
    serial_board = _serial_board(board)
    if serial is not None or serial_board:
        inputs = gather(directories=serial is None, mtp=False) if serial is None else Inputs()
        inputs.serial_board = serial_board
        choice = resolve_target(None, mtp, inputs, serial=serial)
    else:
        choice = resolve_target(None, mtp, gather(directories=mtp is None))
    for note in choice.notes:
        print(f"  {note}")
    if choice.refusal:
        sys.exit(f"ERROR: {choice.refusal}")
    if choice.kind == "dir":
        print(f"Target: directory {choice.path}")
        return DirTarget(Path(choice.path), force)
    if choice.kind == "serial":
        from .serialtarget import open_serial
        return open_serial(args, board, force)
    try:
        backend = get_provider().open(choice.device)
    except DeviceBusy as exc:
        sys.exit(f"ERROR: {exc}: {BUSY_HINT}")
    except DeployError as exc:
        sys.exit(f"ERROR: {exc}")
    target = MtpTarget(backend, choice.device, force)
    print(f"Target: {target.describe()}")
    return target


def finish_target(target: Target) -> bool:
    """Record the manifest, print the counts; True when any file failed."""
    target.close()
    print(f"  {target.summary()}")
    return bool(target.failed)


def add_target_args(parser, positional: str, help_text: str) -> None:
    """The SD target of a writing command: a path (positional or --to) or --mtp."""
    group = parser.add_mutually_exclusive_group()
    group.add_argument(positional, nargs="?", default=None, help=help_text)
    group.add_argument("--to", metavar="PATH", default=None,
                       help="Same as the positional path")
    group.add_argument("--mtp", nargs="?", const="", default=None,
                       metavar="BUS:DEVNUM|SERIAL",
                       help="Write the board over MTP (libmtp); the selector is "
                            "needed only when several boards are connected")
    group.add_argument("--serial", nargs="?", const="", default=None, metavar="PORT",
                       help="Write the board's card over its serial shell (rb); chosen by "
                            "itself for a board with a UART console and no USB file transfer")
    parser.add_argument("--port", default=None,
                        help="Serial port of the board for a serial deploy (overrides .duneos_port)")
    parser.add_argument("--baud", type=int, default=None, metavar="N",
                        help="Rate of a serial deploy (default 460800; 115200 never changes the line)")
    parser.add_argument("--force", action="store_true",
                        help="Send every file, ignoring the deploy manifest on the card")
