"""Which board an app's `build/app.elf` was built for.

App build directories are shared across boards, so the ELF on disk says nothing
about the board it targets. `build_single` writes `build/app.board` after the
last build step passed; it names the board and the digest of the ELF it
describes. A record whose digest is not the ELF's is no record: a later build
that failed after relinking, or a hand-copied ELF, never inherits an older
build's board.
"""
import hashlib
import json
from pathlib import Path

from .constants import APP_BUILD_DIR, APP_ELF_NAME

RECORD_NAME = "app.board"


def _digest(elf: Path) -> str:
    return hashlib.sha256(elf.read_bytes()).hexdigest()


def write(build_dir: Path, board: str) -> None:
    elf = Path(build_dir) / APP_ELF_NAME
    (Path(build_dir) / RECORD_NAME).write_text(
        json.dumps({"board": board, "sha256": _digest(elf)}) + "\n",
        encoding="utf-8")


def read(app_dir: Path) -> str | None:
    """The board `app_dir`'s current app.elf was built for; None with no ELF, no
    record, a malformed record or a record of another ELF."""
    build = Path(app_dir) / APP_BUILD_DIR
    elf, record = build / APP_ELF_NAME, build / RECORD_NAME
    if not elf.is_file() or not record.is_file():
        return None
    try:
        data = json.loads(record.read_text(encoding="utf-8"))
        board, digest = data["board"], data["sha256"]
    except (OSError, ValueError, KeyError, TypeError):
        return None
    if not isinstance(board, str) or digest != _digest(elf):
        return None
    return board


def mismatches(apps, board: str) -> list[tuple[str, str | None]]:
    """[(app name, board its ELF was built for or None)] for every (name, dir)
    in `apps` that has an app.elf not recorded as built for `board`."""
    out = []
    for name, app_dir in apps:
        if not (Path(app_dir) / APP_BUILD_DIR / APP_ELF_NAME).is_file():
            continue
        built = read(app_dir)
        if built != board:
            out.append((name, built))
    return out


def refusal(found: list[tuple[str, str | None]], board: str, rebuild: str) -> str:
    lines = [f"ERROR: {len(found)} app(s) were not built for board '{board}':"]
    for name, built in found:
        lines.append(f"    {name}: built for "
                     + (f"'{built}'" if built else "an unknown board (no record)"))
    lines.append(f"  Rebuild them for '{board}': {rebuild}")
    return "\n".join(lines)
