"""Regenerates sysbin_flashimg.lfsimg: the files of sysbin_manifest.txt packed by
tools/dbt/flashimg.py's own _pack(), the call `dbt system flash` makes.

    PYTHONPATH=tools python3 tests/host/fixtures/make_sysbin_fixture.py

tools/dbt/tests/test_lfs_fixture.py runs the same packing and fails when the
committed image differs, so a change to flashimg's geometry or to littlefs-python
cannot pass unnoticed.
"""
import struct
import sys
import tempfile
from pathlib import Path

from dbt import flashimg

HERE = Path(__file__).resolve().parent
CAPACITY_BLOCKS = 64
BLOCK = 4096
MAGIC = b"LFSI"


def pattern(size: int, seed: int) -> bytes:
    return bytes((i * 31 + seed) & 0xFF for i in range(size))


def entries(manifest: Path):
    for line in manifest.read_text().splitlines():
        if line and not line.startswith("#"):
            yield line.split()


def pack_image() -> bytes:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for kind, path, *rest in entries(HERE / "sysbin_manifest.txt"):
            target = root / path.lstrip("/")
            if kind == "dir":
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(pattern(int(rest[0]), int(rest[1])))
        lfs = flashimg._pack(root, CAPACITY_BLOCKS * BLOCK)
        return bytes(lfs.context.buffer)


def sparse(image: bytes) -> bytes:
    blocks = len(image) // BLOCK
    out = bytearray(MAGIC + struct.pack("<II", BLOCK, blocks))
    for i in range(blocks):
        chunk = image[i * BLOCK:(i + 1) * BLOCK]
        if chunk != b"\xff" * BLOCK:
            out += struct.pack("<I", i) + chunk
    return bytes(out)


if __name__ == "__main__":
    (HERE / "sysbin_flashimg.lfsimg").write_bytes(sparse(pack_image()))
    sys.stdout.write("wrote sysbin_flashimg.lfsimg\n")
