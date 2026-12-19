"""The sysbin image is a function of the staged tree, not of the order the files were made in.

`_pack` used to walk the staging directory in filesystem order, so the same tree could
give two different images (LittleFS allocates blocks in the order it is written).
"""

import os
from pathlib import Path

from dbt import flashimg

CAPACITY = 1024 * 1024
FILES = {
    "init.yaml": b"services: []\n",
    "bin/ls.dap": b"L" * 700,
    "bin/free.dap": b"F" * 1300,
    "bin/cat.dap": b"C" * 90,
    "share/icons/dune/32/application.dr": b"I" * 2100,
    "share/icons/dune/16/application.dr": b"i" * 600,
    "board.info": b"board: x\n",
}


def stage(root: Path, order: list[str]) -> Path:
    for rel in order:
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(FILES[rel])
    return root


def image(root: Path) -> bytes:
    return bytes(flashimg._pack(root, CAPACITY).context.buffer)


def test_two_creation_orders_give_the_same_image_bytes(tmp_path):
    names = list(FILES)
    a = stage(tmp_path / "a", names)
    b = stage(tmp_path / "b", list(reversed(names)))
    assert image(a) == image(b)


def test_the_walk_is_sorted_even_when_the_filesystem_is_not(tmp_path, monkeypatch):
    names = list(FILES)
    root = stage(tmp_path / "t", names)
    real_walk = os.walk

    def reversed_walk(top):
        for r, dirs, files in real_walk(top):
            dirs.sort(reverse=True)
            yield r, dirs, list(reversed(files))

    monkeypatch.setattr(flashimg.os, "walk", reversed_walk)
    scrambled = image(root)
    monkeypatch.setattr(flashimg.os, "walk", real_walk)
    assert scrambled == image(root)
