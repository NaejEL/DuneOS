"""Fetch and locate the neutral tools pinned in pins.yaml (SCHED-02).

The tools live in one per-user folder shared by every worktree:
`$DUNEOS_TOOLS_DIR`, else `$XDG_CACHE_HOME/duneos/tools`, else `~/.cache/duneos/tools`.
A download is unpacked only once its size and sha256 match the pin; a mismatch leaves
nothing but the error. The PATH is never searched.

    python3 tools/dbt/toolchain/_neutral_fetch.py fetch arm-none-eabi-gcc pico-sdk qemu-arm
"""

import hashlib
import os
import platform
import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path

PINS_FILE = Path(__file__).with_name("pins.yaml")
USER_AGENT = "dbt-tool-fetch"
FETCH_COMMAND = "python3 tools/dbt.py setup"


class FetchError(Exception):
    pass


def load_pins(path: Path = PINS_FILE) -> dict:
    import yaml
    with open(path, encoding="utf-8") as f:
        return yaml.safe_load(f)["tools"]


def host_id() -> str:
    system = {"darwin": "macos"}.get(platform.system().lower(), platform.system().lower())
    machine = platform.machine().lower()
    arch = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64"}.get(machine, machine)
    return f"{system}-{arch}"


def pin_for(name: str, pins: dict | None = None, host: str | None = None) -> dict:
    pins = pins if pins is not None else load_pins()
    if name not in pins:
        raise FetchError(f"no pin for {name!r} in {PINS_FILE.name}")
    row = pins[name]
    hosts = row["hosts"]
    host = host or host_id()
    entry = hosts.get(host) or hosts.get("any")
    if entry is None:
        raise FetchError(
            f"{name} {row['version']} has no pinned archive for this host ({host}); "
            f"add its row to {PINS_FILE.name} with the checksum the publisher gives")
    return {"name": name, "version": row["version"], "unpacked": row["unpacked"], **entry}


def tools_dir() -> Path:
    if os.environ.get("DUNEOS_TOOLS_DIR"):
        return Path(os.environ["DUNEOS_TOOLS_DIR"])
    base = os.environ.get("XDG_CACHE_HOME")
    return (Path(base) if base else Path.home() / ".cache") / "duneos" / "tools"


def unpacked_path(name: str, root: Path | None = None, pins: dict | None = None) -> Path:
    pins = pins if pins is not None else load_pins()
    return (root or tools_dir()) / pins[name]["unpacked"]


def is_present(name: str, root: Path | None = None, pins: dict | None = None) -> bool:
    return unpacked_path(name, root, pins).is_dir()


def _download(url: str, dest: Path, size: int, sha256: str) -> None:
    """Stream `url` to `dest`, hashing as it goes; the file stays only when both checks hold."""
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    digest = hashlib.sha256()
    got = 0
    try:
        with urllib.request.urlopen(request) as response, open(dest, "wb") as out:
            while True:
                chunk = response.read(1 << 20)
                if not chunk:
                    break
                got += len(chunk)
                if got > size:
                    raise FetchError(f"{url}: more than the pinned {size} bytes")
                digest.update(chunk)
                out.write(chunk)
        if got != size:
            raise FetchError(f"{url}: {got} bytes received, {size} pinned")
        if digest.hexdigest() != sha256:
            raise FetchError(f"{url}: sha256 {digest.hexdigest()} does not match the pinned {sha256}")
    except BaseException:
        dest.unlink(missing_ok=True)
        raise


def _unpack(archive: Path, into: Path, expect_top: str) -> None:
    with tarfile.open(archive) as tar:
        names = tar.getnames()
        tops = {n.split("/", 1)[0] for n in names if n and n != "."}
        if tops != {expect_top}:
            raise FetchError(f"{archive.name} unpacks to {sorted(tops)}, expected only {expect_top}")
        if hasattr(tarfile, "data_filter"):
            tar.extractall(into, filter="data")
        else:
            tar.extractall(into)


def fetch(name: str, root: Path | None = None, pins: dict | None = None,
          host: str | None = None, log=print) -> Path:
    """Make `name` present under `root`; returns its unpacked folder."""
    pins = pins if pins is not None else load_pins()
    pin = pin_for(name, pins, host)
    root = root or tools_dir()
    final = root / pin["unpacked"]
    if final.is_dir():
        return final
    root.mkdir(parents=True, exist_ok=True)
    work = root / f".fetch-{name}"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir()
    archive = work / "archive"
    try:
        log(f"  fetching {name} {pin['version']} ({pin['size'] // 1000000} MB) …")
        _download(pin["url"], archive, pin["size"], pin["sha256"])
        stage = work / "stage"
        stage.mkdir()
        _unpack(archive, stage, pin["unpacked"])
        (stage / pin["unpacked"]).rename(final)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return final


def main(argv: list[str]) -> int:
    if len(argv) < 2 or argv[0] != "fetch":
        print(__doc__)
        return 2
    try:
        for name in argv[1:]:
            print(f"  {fetch(name)}")
    except FetchError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
