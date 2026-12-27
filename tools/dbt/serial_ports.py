"""Which serial port a flash command uses, and the esptool reset flags it needs.

One resolution per dbt command, shared by `flash kernel`, `system flash` and the
staleness read. The decision itself (`resolve_port`) is pure: it takes the port
records and the configured values, so it is tested without hardware.

A native-USB board enumerates differently depending on its state, and the ACM
number shifts on every re-enumeration, so a saved port goes stale:

  303a:4dae  duneos-cdc        the running DuneOS firmware; cannot be flashed,
                               `board_reset` sends it to download mode first
  303a:0009  rom-download      ROM USB-OTG after `reboot download`: esptool's
                               DTR/RTS reset is refused (Errno 71), so it must
                               not reset before and leaves through the watchdog
  303a:1001  usb-serial-jtag   console of a USB-Serial-JTAG board; the default
                               reset works there, but the reset after the write
                               must be a watchdog reset (a hard reset leaves the
                               chip in its ROM loader)
"""
import glob
import os
from dataclasses import dataclass, field

from .constants import DUNEOS_ROOT

ESPRESSIF_VID = 0x303A
RP2350_CDC = (0x2E8A, 0x0009)    # DuneOS on an RP2350, by the USB identity of the pico-sdk's serial example
CLASS_ROM = "rom-download"
CLASS_JTAG = "usb-serial-jtag"
CLASS_CDC = "duneos-cdc"
CLASS_OTHER = "other"

_PID_CLASS = {0x0009: CLASS_ROM, 0x1001: CLASS_JTAG, 0x4DAE: CLASS_CDC}
_BY_ID_GLOB = "/dev/serial/by-id/*"

_PORT_FILE = DUNEOS_ROOT / ".duneos_port"


@dataclass(frozen=True)
class PortRecord:
    device: str
    vid: int | None = None
    pid: int | None = None
    serial: str | None = None
    by_id: str | None = None
    location: str | None = None
    devnum: int | None = None

    @property
    def cls(self) -> str:
        if self.vid == ESPRESSIF_VID:
            return _PID_CLASS.get(self.pid, CLASS_OTHER)
        if (self.vid, self.pid) == RP2350_CDC:
            return CLASS_CDC
        return CLASS_OTHER

    @property
    def shown(self) -> str:
        return self.by_id or self.device


@dataclass(frozen=True)
class Resolution:
    device: str | None = None
    cls: str = CLASS_OTHER
    refusal: str | None = None
    notes: tuple[str, ...] = field(default=())
    record: PortRecord | None = None

    def reset_args(self, after: str = "watchdog-reset") -> list[str]:
        """esptool global options for the resolved port.

        ROM download: no reset before, `after` to leave. USB-Serial-JTAG: the default reset
        before, and a watchdog reset after, because esptool's hard reset leaves an ESP32-S3
        in its ROM loader with USB protocol errors, recoverable only by a manual reset.
        Any other port: none, the default hard reset works through a UART bridge."""
        if self.cls == CLASS_ROM:
            return ["--before", "no-reset", "--after", after]
        if self.cls == CLASS_JTAG:
            return ["--after", after]
        return []


def _same(a: str, b: str, os_name: str, realpath) -> bool:
    if os_name == "nt":
        return a.upper() == b.upper()
    return a == b or realpath(a) == realpath(b)


def _find(records, port: str, os_name: str, realpath) -> PortRecord | None:
    for r in records:
        for name in (r.device, r.by_id):
            if name and _same(name, port, os_name, realpath):
                return r
    return None


def _describe(r: PortRecord) -> str:
    ident = f"{r.vid:04x}:{r.pid:04x}" if r.vid is not None and r.pid is not None else "----:----"
    extra = f"  by-id {r.by_id}" if r.by_id else ""
    usb = usb_port_path(r.location)
    where = f"  usb {usb}" if usb else ""
    return f"    {r.device}  {ident}  {r.cls}{where}{extra}"


def _usb_hint(found: list[PortRecord]) -> str:
    paths = [p for p in (usb_port_path(r.location) for r in found) if p]
    if not paths:
        return ""
    return ", or --usb <path> (" + ", ".join(f"--usb {p}" for p in paths) + ")"


def _ambiguous(kind: str, found: list[PortRecord]) -> str:
    return (f"ERROR: {len(found)} {kind} devices are attached; refusing to guess "
            f"which board to flash:\n"
            + "\n".join(_describe(r) for r in found)
            + "\n  Pass --port <device> (or the /dev/serial/by-id path)"
            + _usb_hint(found) + ".")


_CDC_MESSAGE = (
    "ERROR: the board is running DuneOS ({dev}) and another board is already in\n"
    "  ROM download mode; refusing to guess which one to flash. Unplug one, or run\n"
    "  `reboot download` at the DuneOS board's shell and pass --port <device>.")


_MIXED_MESSAGE = (
    "ERROR: two boards are attached and the target is ambiguous; refusing to guess:\n"
    "    {cdc}  running DuneOS (duneos-cdc)\n"
    "    {jtag}  USB-Serial-JTAG\n"
    "  Pass --port <device> for the board to flash{hint}, or run `reboot download` at\n"
    "  the DuneOS board's shell to flash that one.")


def _gone_message(port: str, found: list[PortRecord]) -> str:
    return (f"ERROR: port {port} is not attached; a native-USB board takes a new tty name "
            f"each time it re-enumerates (after a kernel flash, for one). Espressif ports "
            f"attached now:\n"
            + "\n".join(_describe(r) for r in found)
            + "\n  Pass --port <device> (or the /dev/serial/by-id path) for the board you meant.")


def _detect(records, os_name: str, why: str) -> Resolution:
    rom = [r for r in records if r.cls == CLASS_ROM]
    if len(rom) > 1:
        return Resolution(refusal=_ambiguous("ROM download (303a:0009)", rom))
    if rom:
        return _pick(rom[0], os_name, why)
    jtag = [r for r in records if r.cls == CLASS_JTAG]
    cdc = [r for r in records if r.cls == CLASS_CDC]
    if len(cdc) > 1:
        return Resolution(refusal=_ambiguous("DuneOS CDC (303a:4dae)", cdc))
    if jtag and cdc:
        return Resolution(refusal=_MIXED_MESSAGE.format(
            cdc=cdc[0].shown, jtag=jtag[0].shown,
            hint=_usb_hint(cdc + jtag)))
    if len(jtag) > 1:
        return Resolution(refusal=_ambiguous("USB-Serial-JTAG (303a:1001)", jtag))
    if jtag:
        return _pick(jtag[0], os_name, why)
    if cdc:
        return _recoverable(cdc[0], os_name, why)
    return Resolution()


def _recoverable(r: PortRecord, os_name: str, why: str) -> Resolution:
    res = _pick(r, os_name, why)
    return Resolution(device=res.device, cls=CLASS_CDC, notes=res.notes, record=r)


def _pick(r: PortRecord, os_name: str, why: str) -> Resolution:
    device = r.by_id if r.by_id and os_name != "nt" else r.device
    notes = [f"Port {device} ({r.cls}) — {why}."]
    if r.by_id:
        notes.append(f"Tip: put {r.by_id} in .duneos_port; it survives "
                     f"re-enumeration. The file is not changed for you.")
    return Resolution(device=device, cls=r.cls, notes=tuple(notes))


def _named_cdc(r: PortRecord, records) -> Resolution:
    if any(x.cls == CLASS_ROM for x in records):
        return Resolution(refusal=_CDC_MESSAGE.format(dev=r.shown))
    return Resolution(device=r.device, cls=CLASS_CDC, record=r)


def resolve_port(records, cli_port: str | None, file_port: str | None,
                 env_port: str | None, os_name: str | None = None,
                 realpath=os.path.realpath,
                 refuse_unlisted: bool = True) -> Resolution:
    """Pick the device to flash through, its class and its esptool reset flags.

    An explicit `cli_port` that is listed is used as given (its flags follow its
    own VID:PID); one that is not listed while Espressif ports are attached is
    refused, and the refusal names the ports to use. A listed running DuneOS CDC comes back with
    `cls == CLASS_CDC`: the caller must take it to download mode (`board_reset`)
    before flashing, and it is refused while a ROM device is also attached. A
    port from `.duneos_port` or `DUNEOS_PORT` that is listed is used as is; only
    one that is absent from the listing lets the attached Espressif devices
    decide. With nothing Espressif attached the configured port is used
    unchanged, which keeps plain UART bridges working.
    """
    os_name = os_name or os.name
    records = list(records)

    if cli_port:
        r = _find(records, cli_port, os_name, realpath)
        if r and r.cls == CLASS_CDC:
            return _named_cdc(r, records)
        if r is None:
            espressif = [x for x in records if x.cls != CLASS_OTHER]
            if espressif and refuse_unlisted:
                return Resolution(refusal=_gone_message(cli_port, espressif))
        return Resolution(device=cli_port, cls=r.cls if r else CLASS_OTHER)
    configured = file_port or env_port
    rec = _find(records, configured, os_name, realpath) if configured else None
    if rec:
        # A listed configured port is never swapped for another attached board.
        if rec.cls == CLASS_CDC:
            return _named_cdc(rec, records)
        if rec.cls in (CLASS_ROM, CLASS_JTAG):
            return Resolution(device=rec.device if os_name == "nt" else configured,
                              cls=rec.cls)
        return Resolution(device=configured)

    espressif = [r for r in records if r.cls != CLASS_OTHER]
    if not espressif:
        return Resolution(device=configured) if configured else Resolution()

    if configured is None:
        why = "auto-detected"
    else:
        why = f"configured port {configured} is not attached; auto-detected"
    return _detect(espressif, os_name, why)


REENUM_POLL_S = 0.1


def _comports() -> list:
    try:
        from serial.tools.list_ports import comports
        return list(comports())
    except Exception:
        return []


def _by_id_map() -> dict[str, str]:
    """{realpath of the device: its /dev/serial/by-id alias}."""
    out: dict[str, str] = {}
    for alias in sorted(glob.glob(_BY_ID_GLOB)):
        out.setdefault(os.path.realpath(alias), alias)
    return out


def usb_port_path(location: str | None) -> str | None:
    """The physical USB port of a pyserial `location` ("1-2.3:1.0" -> "1-2.3"):
    what survives a re-enumeration, unlike the tty name and the device number."""
    return location.split(":")[0] if location else None


def _devnum(location: str | None) -> int | None:
    path = usb_port_path(location)
    if not path or os.name == "nt":
        return None
    try:
        with open(f"/sys/bus/usb/devices/{path}/devnum") as fh:
            return int(fh.read().strip())
    except (OSError, ValueError):
        return None


def list_records(by_id=None) -> list[PortRecord]:
    """The attached ports, with their by-id aliases on a POSIX host."""
    if by_id is None:
        by_id = {} if os.name == "nt" else _by_id_map()
    out = []
    for p in _comports():
        if not p.device:
            continue
        out.append(PortRecord(
            device=p.device, vid=p.vid, pid=p.pid,
            serial=getattr(p, "serial_number", None),
            by_id=by_id.get(os.path.realpath(p.device)),
            location=getattr(p, "location", None),
            devnum=_devnum(getattr(p, "location", None))))
    return out


def read_port_file() -> str | None:
    if _PORT_FILE.exists():
        return _PORT_FILE.read_text().strip() or None
    return None


def resolve_usb(records, usb_path: str, rom: bool = False) -> Resolution:
    """The running DuneOS board (CDC or USB-Serial-JTAG console) on the USB port
    `usb_path` ("3-2"): the physical port is the one stable selector between two
    attached boards. With `rom`, for a command that flashes, a board in ROM
    download mode as well: it answers no shell, but it is what a flash needs."""
    records = list(records)
    wanted = (CLASS_CDC, CLASS_JTAG, CLASS_ROM) if rom else (CLASS_CDC, CLASS_JTAG)
    here = [r for r in records
            if usb_port_path(r.location) == usb_path
            and r.cls in wanted]
    if len(here) == 1:
        r = here[0]
        if r.cls == CLASS_CDC:
            return Resolution(device=r.device, cls=CLASS_CDC, record=r)
        return Resolution(device=r.device, cls=r.cls, record=r)
    attached = [r for r in records if r.cls != CLASS_OTHER]
    listing = "\n".join(_describe(r) for r in attached) or "    (none)"
    return Resolution(refusal=(
        f"ERROR: no {'' if rom else 'running '}DuneOS board is on USB port {usb_path}; "
        f"Espressif devices attached:\n{listing}"))


def resolve(cli_port: str | None = None, usb_path: str | None = None) -> Resolution:
    """`resolve_port` over the attached ports, `.duneos_port` and DUNEOS_PORT;
    `usb_path` selects a board by its USB port instead, in its ROM too: the callers
    flash or reboot."""
    if usb_path:
        return resolve_usb(list_records(), usb_path, rom=True)
    return resolve_port(list_records(), cli_port, read_port_file(),
                        os.environ.get("DUNEOS_PORT"))
