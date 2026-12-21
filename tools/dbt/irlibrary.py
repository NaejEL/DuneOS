"""
`dbt ir library fetch` — put a Flipper infrared library on the SD card.

Two sets, both fetched onto the user's own card and never shipped by DuneOS:

* Flipper-IRDB (CC0-1.0), a pinned commit, laid out under <sd>/infrared/irdb/
  with the upstream tree kept.
* Flipper's universal-remote assets tv/ac/audio/projector.ir (GPL-3.0), only
  with --with-flipper-universal, into <sd>/infrared/assets/.

Nothing here is reachable from `dbt release`, `dbt system build` or a sysbin
image: those never import this module (tests/test_ir_library.py checks it).
The download goes through `fetch_bytes`, the one seam a test replaces.
"""
from __future__ import annotations

import hashlib
import io
import sys
import tarfile
import tempfile
from pathlib import Path, PurePosixPath

import yaml

PIN_FILE = Path(__file__).resolve().parent / "ir_library.yaml"
IRDB_DIR = "infrared/irdb"
ASSETS_DIR = "infrared/assets"
UNIVERSAL_NAMES = ("tv.ir", "ac.ir", "audio.ir", "projector.ir")
IRDB_LICENCE_FILES = ("LICENSE", "LICENSE.md", "README.md")

GPL_NOTICE = (
    "Flipper's universal remote files (tv.ir, ac.ir, audio.ir, projector.ir) are\n"
    "GPL-3.0 licensed (flipperdevices/flipperzero-firmware). DuneOS does not ship\n"
    "them: they are fetched here for your own SD card only, and the licence travels\n"
    "with them. Do not add them to a release image."
)


class LibraryError(Exception):
    pass


def _http_get(url: str) -> bytes:
    import urllib.request
    req = urllib.request.Request(url, headers={"User-Agent": "dbt-ir-library"})
    with urllib.request.urlopen(req, timeout=120) as resp:  # noqa: S310 - https only
        return resp.read()


fetch_bytes = _http_get


def set_fetcher(fn) -> None:
    global fetch_bytes
    fetch_bytes = fn


def load_pins(path: Path = PIN_FILE) -> dict:
    return yaml.safe_load(path.read_text(encoding="utf-8"))


def sha256_of(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def irdb_url(pins: dict, ref: str) -> str:
    return f"https://github.com/{pins['irdb']['repo']}/archive/{ref}.tar.gz"


def universal_url(pins: dict, name: str) -> str:
    u = pins["flipper_universal"]
    return f"https://raw.githubusercontent.com/{u['repo']}/{u['tag']}/{u['path']}/{name}"


def irdb_members(archive: bytes):
    """(relative path, reader) for every file worth keeping, the archive's
    top-level folder stripped. A member that would leave its folder is a hard
    error, never skipped silently."""
    with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as tf:
        for m in tf:
            if not m.isfile():
                continue
            parts = PurePosixPath(m.name).parts[1:]
            if not parts:
                continue
            if m.name.startswith("/") or ".." in PurePosixPath(m.name).parts:
                raise LibraryError(f"unsafe path in the archive: {m.name}")
            rel = "/".join(parts)
            if rel.lower().endswith(".ir") or rel in IRDB_LICENCE_FILES:
                yield rel, tf.extractfile(m)


def fetch_irdb(pins: dict, ref: str | None) -> tuple[bytes, str]:
    """The archive bytes and the ref used; the pinned digest is checked when
    the pinned commit is the one asked for."""
    pin = pins["irdb"]
    use = ref or pin["ref"]
    data = fetch_bytes(irdb_url(pins, use))
    if use == pin["ref"]:
        got = sha256_of(data)
        if got != pin["sha256"]:
            raise LibraryError(
                f"Flipper-IRDB archive digest mismatch for {use}: expected "
                f"{pin['sha256']}, got {got}. Nothing was written.")
    else:
        print(f"  NOTE: --ref {use} is not the pinned commit {pin['ref'][:12]}; "
              "its archive digest is not checked.")
    return data, use


def fetch_universal(pins: dict) -> dict[str, bytes]:
    files = pins["flipper_universal"]["files"]
    out = {}
    for name in UNIVERSAL_NAMES:
        data = fetch_bytes(universal_url(pins, name))
        got = sha256_of(data)
        if got != files[name]:
            raise LibraryError(f"{name}: digest mismatch, expected {files[name]}, "
                               f"got {got}. Nothing was written.")
        out[name] = data
    return out


def write_irdb(target, archive: bytes) -> int:
    count = 0
    with tempfile.TemporaryDirectory(prefix="dbt-irdb-") as tmp:
        scratch = Path(tmp) / "file"
        for rel, fh in irdb_members(archive):
            scratch.write_bytes(fh.read())
            target.put_file(f"{IRDB_DIR}/{rel}", scratch)
            count += 1
    return count


def write_universal(target, files: dict[str, bytes]) -> None:
    with tempfile.TemporaryDirectory(prefix="dbt-irassets-") as tmp:
        scratch = Path(tmp) / "file"
        for name, data in files.items():
            scratch.write_bytes(data)
            target.put_file(f"{ASSETS_DIR}/{name}", scratch)


def cmd_ir_library_fetch(args) -> None:
    from .sdtarget import DeployError, finish_target, open_target
    pins = load_pins()
    try:
        archive, ref = fetch_irdb(pins, args.ref)
        assets = None
        if args.with_flipper_universal:
            print(GPL_NOTICE)
            assets = fetch_universal(pins)
    except LibraryError as exc:
        sys.exit(f"ERROR: {exc}")
    except OSError as exc:
        sys.exit(f"ERROR: download failed: {exc}")

    try:
        target = open_target(args, auto=True)
        n = write_irdb(target, archive)
        print(f"  Flipper-IRDB {ref[:12]} (CC0-1.0): {n} files under {IRDB_DIR}/")
        if assets is not None:
            write_universal(target, assets)
            print(f"  Flipper universal assets (GPL-3.0): {len(assets)} files under "
                  f"{ASSETS_DIR}/")
        failed = finish_target(target)
    except (DeployError, LibraryError) as exc:
        sys.exit(f"ERROR: {exc}")
    if failed:
        sys.exit(1)
