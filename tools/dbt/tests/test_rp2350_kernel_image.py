"""The DuneOS kernel image of an RP2350 board: what the boot ROM needs at its start, and what must be in RAM."""
import re
import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).parent))

from dbt import uf2  # noqa: E402
from rp2350_image_fixture import BOARD, neutral_tools, tools_or_none  # noqa: E402,F401

FLASH, RAM, RAM_END = 0x10000000, 0x20000000, 0x20082000


@pytest.fixture(scope="module")
def image(neutral_tools, regenerated_root, tmp_path_factory):
    found = tools_or_none()
    if found is None:
        pytest.skip("the pinned arm compiler and pico-sdk are not fetched; the arm-image CI job runs these")
    from dbt import applibc
    from dbt.toolchain import _pico_kernel
    tc, sdk = found
    patch = pytest.MonkeyPatch()
    patch.setattr(applibc, "CACHE_DIR", tmp_path_factory.mktemp("applibc"))
    try:
        out = _pico_kernel.build(regenerated_root / "boards" / BOARD, tmp_path_factory.mktemp("kernel"), tc, sdk)
    finally:
        patch.undo()
    return tc, out.parent


def _tool(image, name, *args):
    tc, out = image
    return subprocess.run([str(tc[name]), *args, str(out / "duneos.elf")], capture_output=True, text=True,
                          check=True).stdout


def test_the_boot_rom_finds_the_stack_the_reset_handler_and_the_image_block(image):
    data = (image[1] / "duneos.bin").read_bytes()
    stack, reset = struct.unpack_from("<II", data)
    assert RAM < stack <= RAM_END and stack % 8 == 0
    assert FLASH < reset < FLASH + len(data) and reset & 1
    assert data[:4096].count(struct.pack("<5I", 0xFFFFDED3, 0x10210142, 0x1FF, 0, 0xAB123579)) == 1
    blocks = uf2.decode((image[1] / "duneos.uf2").read_bytes())
    assert blocks[0]["address"] == FLASH and blocks[-1]["address"] < FLASH + 0x200000


def test_what_runs_while_the_flash_is_unreadable_is_in_ram(image):
    listing = _tool(image, "objdump", "-d", "-j", ".data")
    bodies = dict(re.findall(r"^([0-9a-f]{8} <\w+>):\n(.*?)(?=^[0-9a-f]{8} <|\Z)", listing, re.M | re.S))
    bodies = {k.split("<")[1][:-1]: v for k, v in bodies.items()}
    bells = ("dsched_rp2350_bell_park", "dsched_rp2350_bell_irq")
    todo, seen = ["flash_op", "ask_quad", *bells], set()
    while todo:
        name = todo.pop()
        body = bodies[name]     # a KeyError: it is not in RAM
        assert not re.search(r"\s1[01][0-9a-f]{6}\b", body), f"{name} names an address in flash"
        assert "veneer" not in body, name
        seen.add(name)
        if name in bells:       # what follows the wait may read flash again
            continue
        todo += [callee for callee in re.findall(r"\bb[a-z]*(?:\.[nw])?\s+[0-9a-f]+ <(\w+)>", body) if callee not in seen]
    # The ROM's functions are called through a table in RAM; these are ours.
    assert {"reads_stop", "reads_start", "fast_read", "serial_command"} <= seen
    assert "memcpy" not in seen and "memset" not in seen


def test_the_vector_table_of_core_0_is_in_ram_and_aligned(image):
    where = {name: int(addr, 16) for addr, name in
             re.findall(r"^([0-9a-f]{8}) \w (\w+)$", _tool(image, "nm"), re.M)}
    assert where["__vectors_core0"] % 512 == 0 and RAM <= where["__vectors_core0"] < RAM_END
    assert where["__vectors_core1"] % 512 == 0
    assert where["__heap_end"] - where["__heap_start"] > 440 * 1024
