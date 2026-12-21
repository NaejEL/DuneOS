"""Which board sits on the port a flash is about to write to.

`dbt flash kernel` and `dbt system flash` resolve a port from `--port`, `.duneos_port` or what is
attached. After the ports renumber, or a second board is plugged in, that port can be another board
than the profile's, and the image is then written over it. This module compares the two and returns
the refusal text; the decision is pure (`check`), the probes are injected.

The board on a port is told by, in order: a running DuneOS board's `/board.info` (`board:` line),
read over its shell before any reset; the chip the ROM reports, compared with the board's IDF
target. The chip alone cannot tell two boards of one chip apart, so an unidentified port among
several attached boards is refused rather than guessed.
"""
import re
import sys

from . import serial_ports as SP

BOARD_INFO_RE = re.compile(r"^board:\s*(\S+)\s*$", re.M)


def parse_board_info(text: str) -> str | None:
    m = BOARD_INFO_RE.search(text or "")
    return m.group(1) if m else None


def normalise_chip(name: str | None) -> str | None:
    """`ESP32-S3 (revision v0.2)` and its short form are one chip."""
    if not name:
        return None
    m = re.match(r"\s*(esp32(?:[-_ ]?(?:s2|s3|c2|c3|c5|c6|h2|p4))?)", name, re.I)
    return re.sub(r"[-_ ]", "", m.group(1)).lower() if m else None


def attached_boards(records) -> list:
    """The devices that can be a DuneOS board: Espressif USB devices and USB-UART bridges."""
    return [r for r in records if r.cls != SP.CLASS_OTHER or r.vid in SP.BRIDGE_VIDS]


def _names(records) -> str:
    return "\n".join(SP._describe(r) for r in records)


def check(wanted_board: str, wanted_target: str | None, res: SP.Resolution, records,
          explicit: bool, identify, chip_probe) -> str | None:
    """The refusal text, or None when the flash may go ahead.

    `explicit` is a `--port` or `--usb` from the command line: it still flashes, after a chip check.
    Otherwise the port is identified by `identify(record) -> board name | None`; one that answers
    nothing is told by its chip against the board's IDF target, and an unknown one among several
    attached boards is refused."""
    if not res.device:
        return None
    records = list(records)
    record = res.record or SP._find(records, res.device, "posix", lambda p: p)

    if explicit:
        chip = normalise_chip(chip_probe(res.device, res))
        if chip and wanted_target and chip != normalise_chip(wanted_target):
            return (f"ERROR: {res.device} holds a {chip} chip and board '{wanted_board}' is "
                    f"{normalise_chip(wanted_target)}; refusing to write over another board.")
        return None

    found = identify(record) if record is not None else None
    if found is not None:
        if found == wanted_board:
            return None
        return (f"ERROR: the resolved port {res.device} is board '{found}', but this flash is "
                f"for board '{wanted_board}'.\n  Refusing to write over the wrong board. Pass "
                f"--port <device> or --usb <path> for the '{wanted_board}' board, or fix "
                f".duneos_port.")

    chip = normalise_chip(chip_probe(res.device, res))
    if chip and wanted_target and chip != normalise_chip(wanted_target):
        return (f"ERROR: {res.device} holds a {chip} chip and board '{wanted_board}' is "
                f"{normalise_chip(wanted_target)}; refusing to write over another board.")

    others = attached_boards(records)
    if len(others) > 1:
        return (f"ERROR: cannot tell which board {res.device} is, and {len(others)} boards are "
                f"attached:\n{_names(others)}\n  Refusing to guess which one to flash for board "
                f"'{wanted_board}'. Pass --port <device> or --usb <path>.")
    return None


def read_board_info(res: SP.Resolution, run_shell) -> str | None:
    """The `board:` of a running DuneOS board over its shell, no reset. `run_shell(res)` returns
    the text of `cat /board.info`; any failure is an unknown board."""
    if res.cls not in (SP.CLASS_CDC, SP.CLASS_JTAG, SP.CLASS_OTHER):
        return None
    try:
        return parse_board_info(run_shell(res))
    except Exception:
        return None


def shell_board_info(res: SP.Resolution) -> str:
    """`cat /board.info` through dbt's own shell session, without the EN pulse."""
    from . import board_reset as BR
    from . import shell

    seams = BR.Seams()
    session = shell.Session(lambda: res, seams, 4.0, en_reset=False)
    with session:
        session.open()
        return session.run("cat /board.info", 5.0).output


def wanted_target(board: str) -> str | None:
    from .constants import DUNEOS_ROOT
    path = DUNEOS_ROOT / "boards" / board / "idf_target.txt"
    return path.read_text(encoding="utf-8").strip() if path.is_file() else None


def guard(board: str, res: SP.Resolution, explicit: bool) -> None:
    """Exit with the refusal when `res` is not the port of `board`."""
    from .board_reset import probe_chip
    problem = check(board, wanted_target(board), res, SP.list_records(), explicit,
                    lambda rec: read_board_info(res, shell_board_info), probe_chip)
    if problem:
        sys.exit(problem)
