"""UF2 files for the RP2350 boot ROM (datasheet §5.5.2): 512-byte blocks, 256-byte payloads.

`make_uf2` is pure and tested without a board; `decode` reads one back the way the checks do.
"""
import struct

MAGIC_START0 = 0x0A324655
MAGIC_START1 = 0x9E5D5157
MAGIC_END = 0x0AB16F30
FLAG_FAMILY_ID = 0x00002000
FAMILY_RP2350_ARM_S = 0xE48BFF59
FAMILY_RP2350_RISCV = 0xE48BFF5A
PAYLOAD = 256
SECTOR = 4096
BLOCK = 512

FLASH_BASE, FLASH_END = 0x10000000, 0x12000000
SRAM_BASE, SRAM_END = 0x20000000, 0x20082000
XIP_RAM_BASE, XIP_RAM_END = 0x13FFC000, 0x14000000


class Uf2Error(Exception):
    pass


def make_uf2(address: int, data: bytes, family: int = FAMILY_RP2350_ARM_S) -> bytes:
    """One contiguous image at `address`; the last payload is padded with zeros."""
    if not data:
        raise Uf2Error("no data")
    in_flash = FLASH_BASE <= address < FLASH_END
    in_sram = SRAM_BASE <= address < SRAM_END
    if in_flash and address % PAYLOAD:
        raise Uf2Error(f"a flash image starts on a 256-byte boundary, not {address:#x}")
    end = address + len(data)
    if not ((in_flash and end <= FLASH_END) or (in_sram and end <= SRAM_END)):
        raise Uf2Error(f"{address:#x}..{end:#x} is not inside flash or main SRAM")
    blocks = (len(data) + PAYLOAD - 1) // PAYLOAD
    out = bytearray()
    for n in range(blocks):
        chunk = data[n * PAYLOAD:(n + 1) * PAYLOAD].ljust(PAYLOAD, b"\0")
        out += struct.pack("<IIIIIIII", MAGIC_START0, MAGIC_START1, FLAG_FAMILY_ID,
                           address + n * PAYLOAD, PAYLOAD, n, blocks, family)
        out += chunk.ljust(476, b"\0")
        out += struct.pack("<I", MAGIC_END)
    return bytes(out)


def make_sparse_uf2(address: int, data: bytes, family: int = FAMILY_RP2350_ARM_S) -> bytes:
    """`data` at a flash `address`, without the 4 KB sectors that hold only ones: a sector no block names keeps
    what it had, which is what an unused block of a file system may do. One transfer for the boot ROM."""
    if address % SECTOR or not FLASH_BASE <= address <= address + len(data) <= FLASH_END:
        raise Uf2Error(f"{address:#x}+{len(data):#x} is not whole sectors inside flash")
    data = data.ljust(-(-len(data) // SECTOR) * SECTOR, b"\xff")
    pages = [off + n for off in range(0, len(data), SECTOR) if data[off:off + SECTOR].strip(b"\xff")
             for n in range(0, SECTOR, PAYLOAD)]
    if not pages:
        raise Uf2Error("no data")
    out = bytearray()
    for n, off in enumerate(pages):
        out += struct.pack("<IIIIIIII", MAGIC_START0, MAGIC_START1, FLAG_FAMILY_ID, address + off, PAYLOAD, n,
                           len(pages), family)
        out += data[off:off + PAYLOAD].ljust(476, b"\0") + struct.pack("<I", MAGIC_END)
    return bytes(out)


def decode(uf2: bytes) -> list[dict]:
    if len(uf2) % BLOCK:
        raise Uf2Error(f"{len(uf2)} bytes is not a whole number of {BLOCK}-byte blocks")
    blocks = []
    for off in range(0, len(uf2), BLOCK):
        m0, m1, flags, addr, size, no, total, family = struct.unpack_from("<IIIIIIII", uf2, off)
        (end,) = struct.unpack_from("<I", uf2, off + BLOCK - 4)
        if (m0, m1, end) != (MAGIC_START0, MAGIC_START1, MAGIC_END):
            raise Uf2Error(f"block {off // BLOCK}: bad magic")
        blocks.append({"flags": flags, "address": addr, "size": size, "number": no,
                       "total": total, "family": family,
                       "data": uf2[off + 32:off + 32 + size]})
    return blocks
