"""Builds the ESP32-S3 test images that live in SRAM only: no ESP-IDF build, no FreeRTOS, nothing for flash.

The compiler and the register headers are ESP-IDF's; the code is ours. The outputs are `image.elf` and `image.bin`,
the format the boot ROM's loader takes (esptool documentation, "Firmware Image Format").
"""
import struct
import subprocess
from pathlib import Path

from ..constants import DUNEOS_ROOT

BOARD = "tests/board/esp32s3"
CORE = [f"lib/sched/{n}.c" for n in ("dsched", "dsched_timer", "dsched_class", "dsched_sync", "dsched_service")]
CONTRACT = [f"tests/host/sched/contract/{n}.c" for n in ("contract_core", "contract_suite")] + [
    f"{BOARD}/contract_regs_xtensa.S"]
OSAL = ["kernel/duneos_kernel/src/osal_dsched.c", "tests/host/osal_conformance_runner.c",
        "tests/host/osal_conformance_suite.c", f"{BOARD}/libc_shim.c"]
COMMON = ["arch/xtensa_lx7/sched/dsched_vectors_xtensa.S", "arch/xtensa_lx7/sched/dsched_port_xtensa.c",
          "arch/xtensa_esp32s3/sched/dsched_esp32s3.c", "arch/rp2350/sched/dsched_ticket_lock.c",
          "platform/pico_sdk/bare_fmt.c", f"{BOARD}/start.S", f"{BOARD}/image.c"]
IMAGES = {
    "bare": [f"{BOARD}/bare_main.c"],
    "bringup": [f"{BOARD}/bringup_main.c", "tests/host/sched/contract/contract_core.c"],
    "contract": [f"{BOARD}/contract_main.c", *CONTRACT],
    "clauses": [f"{BOARD}/conformance_main.c", *CORE, *OSAL],
}

INCLUDES = ["tests/board/rp2350/shim", "lib/sched/include", "lib/sched", "arch/xtensa_lx7/sched/include", "arch/xtensa_lx7/sched",
            "arch/xtensa_esp32s3/sched/include", "arch/xtensa_esp32s3/sched", "platform/pico_sdk", BOARD,
            "tests/host/sched/contract", "kernel/duneos_kernel/include/duneos/backend/dsched",
            "kernel/duneos_kernel/include", "tests/host"]
IDF_INCLUDES = ["xtensa/include", "xtensa/esp32s3/include", "soc/esp32s3/include", "soc/esp32s3/register",
                "soc/include", "esp_common/include"]
FLAGS = ["-std=gnu17", "-Os", "-g3", "-ffreestanding", "-ffunction-sections", "-fdata-sections", "-fno-common",
         "-fno-tree-loop-distribute-patterns", "-mlongcalls", "-mtext-section-literals", "-Wall", "-Wextra", "-Werror"]

CHIP_ID_ESP32S3 = 9
# What the ROM's loader leaves free (image.ld).
IRAM = (0x40378000, 0x40390000)
DRAM = (0x3FCA0000, 0x3FCD7E00)


class ImageError(Exception):
    pass


def load_segments(elf: bytes) -> tuple[int, list[tuple[int, bytes]]]:
    """The entry point and the loadable (address, bytes) of a 32-bit little-endian ELF."""
    if elf[:6] != b"\x7fELF\x01\x01":
        raise ImageError("not a 32-bit little-endian ELF")
    entry, phoff = struct.unpack_from("<II", elf, 24)
    phentsize, phnum = struct.unpack_from("<HH", elf, 42)
    out = []
    for i in range(phnum):
        kind, offset, addr, _, filesz = struct.unpack_from("<IIIII", elf, phoff + i * phentsize)
        if kind == 1 and filesz:
            out.append((addr, elf[offset:offset + filesz]))
    return entry, out


def make_image(elf: bytes) -> bytes:
    """The ELF's segments in the ROM loader's format. Refuses an address outside the SRAM the loader leaves free."""
    entry, segments = load_segments(elf)
    out = bytearray(struct.pack("<BBBBI", 0xE9, len(segments), 0, 0, entry))
    out += struct.pack("<B3sHBHH4sB", 0, b"\0" * 3, CHIP_ID_ESP32S3, 0, 0, 0xFFFF, b"\0" * 4, 0)
    checksum = 0xEF
    for addr, data in segments:
        data += b"\0" * (-len(data) % 4)
        if not any(lo <= addr and addr + len(data) <= hi for lo, hi in (IRAM, DRAM)):
            raise ImageError(f"segment 0x{addr:08x}, {len(data)} bytes: outside the SRAM an image may use")
        out += struct.pack("<II", addr, len(data)) + data
        for b in data:
            checksum ^= b
    out += b"\0" * (15 - len(out) % 16)
    out.append(checksum)
    return bytes(out)


def compile_command(cc, idf: Path, image: str, out: Path, defines=(), replace=None, extra_inc=()) -> list[str]:
    """`replace` maps a repository path to the file compiled in its place (the seeded faults)."""
    replace = replace or {}
    sources = [replace.get(s, DUNEOS_ROOT / s) for s in COMMON + IMAGES[image]]
    cmd = [cc, *FLAGS, *(f"-D{d}" for d in defines)]
    cmd += [f"-I{d}" for d in extra_inc] + [f"-I{DUNEOS_ROOT / d}" for d in INCLUDES]
    for d in IDF_INCLUDES:
        cmd += ["-isystem", idf / "components" / d]
    cmd += sources
    cmd += ["-nostdlib", "-static", "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments", "-Wl,--fatal-warnings",
            f"-Wl,-T,{DUNEOS_ROOT / BOARD / 'image.ld'}", f"-Wl,-Map={out.with_suffix('.map')}", "-lc", "-lgcc", "-o", out]
    return [str(c) for c in cmd]


def build(idf: Path, build_dir: Path, tc: dict, image: str, stream=None, **options) -> int:
    build_dir.mkdir(parents=True, exist_ok=True)
    elf = build_dir / "image.elf"
    cmd = compile_command(tc["cc"], idf, image, elf, **options)
    rc = stream(cmd, cwd=None) if stream is not None else subprocess.run(cmd).returncode
    if rc != 0:
        return rc
    data = make_image(elf.read_bytes())
    (build_dir / "image.bin").write_bytes(data)
    print(f"  image {image}: {len(data)} bytes, loaded in SRAM only")
    return 0
