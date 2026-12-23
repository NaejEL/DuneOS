"""LOADER-01 build gate: an app may only import names the kernel exports.

The loader refuses an image with an undefined symbol it cannot resolve; this
catches the same image at build time. The exported names are parsed from the
`SYM(...)` rows of symbols.c, so the list follows the table. Rows under
`#ifdef CONFIG_DUNEOS_DRV_WIFI` / `CONFIG_DUNEOS_NET` / `CONFIG_DUNEOS_DRV_USB_CDC` count only when
the board enables that driver (`board_configs`), and rows under
`#if defined(__riscv) && !defined(__riscv_atomic)` (the __atomic_* libcalls)
only on a RISC-V cpu whose -march has no A extension. Any other conditional is
read as taken, so for such a row the gate stays a superset of the board's
table; the loader's own check remains the exact one. libdune is linked into
the app, so what it defines is never an undefined symbol of the final ELF.

Weak undefined symbols are skipped, as in the loader (ELF: they resolve to 0).
An import behind a `SYM_P` permission the app's manifest lacks is refused too:
the loader's resolve_symbol returns NULL for it just as for a missing name.
"""

import re
import struct
from pathlib import Path

from . import board_facts

SYMBOLS_C = "kernel/duneos_kernel/src/symbols.c"
ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"

_SYM_ROW = re.compile(r'^\s*SYM(?:_P)?\(\s*"([^"]+)"', re.MULTILINE)
_SYM_P_PERM = re.compile(
    r'^\s*SYM_P\(\s*"([^"]+)"\s*,[^,]*,\s*(\w+)\s*\)', re.MULTILINE)
_PERM_DEF = re.compile(r"#define\s+(DUNEOS_PERM_\w+)\s+\(1u\s*<<\s*(\d+)\)")

SHT_SYMTAB = 2
SHN_UNDEF = 0
STB_WEAK = 2


class ElfFormatError(ValueError):
    pass


_GUARDED = ("CONFIG_DUNEOS_DRV_WIFI", "CONFIG_DUNEOS_NET", "CONFIG_DUNEOS_DRV_USB_CDC")
# The cpu-level guard of symbols.c's __atomic_* rows, and the token board_configs
# adds for a cpu whose RISCV_MARCH lacks the A extension.
_NO_A_GUARD = "#if defined(__riscv) && !defined(__riscv_atomic)"
RISCV_NO_ATOMIC = "RISCV_NO_ATOMIC"
_COND = re.compile(r"^\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b\s*(\w*)")


def board_configs(board: dict) -> set:
    """The guarded CONFIG_DUNEOS_DRV_* bspgen enables for a `board:` mapping, plus
    RISCV_NO_ATOMIC for a cpu whose -march lacks the A extension."""
    from .constants import RISCV_MARCH
    out = set()
    march = RISCV_MARCH.get(board.get("cpu"))
    if march is not None and "a" not in march.split("_")[0][len("rv32"):]:
        out.add(RISCV_NO_ATOMIC)
    if board_facts.has_wifi(board):
        out.add("CONFIG_DUNEOS_DRV_WIFI")
    # CONFIG_DUNEOS_NET is Kconfig's "a link is built": WiFi, or a wired port bspgen
    # builds CONFIG_DUNEOS_DRV_ETH for (an `interface: rmii` entry of `network:`).
    if board_facts.has_wifi(board) or any(
            str((net or {}).get("interface", "")).lower() == "rmii"
            for net in board.get("network") or []):
        out.add("CONFIG_DUNEOS_NET")
    usb = board.get("usb") or {}
    if (str(usb.get("mode", "")).lower() in ("otg", "device")
            and (usb.get("cdc") or {}).get("enabled")):
        out.add("CONFIG_DUNEOS_DRV_USB_CDC")
    return out


def _rows(text: str) -> dict:
    out = {name: None for name in _SYM_ROW.findall(text)}
    out.update(_SYM_P_PERM.findall(text))
    return out


def exported_names(symbols_c_text: str, configs=None) -> set:
    return set(exported_perms(symbols_c_text, configs))


def permission_bits(abi_h_text: str) -> dict:
    return {n: 1 << int(b) for n, b in _PERM_DEF.findall(abi_h_text)}


def exported_perms(symbols_c_text: str, configs=None) -> dict:
    """Exported name -> the DUNEOS_PERM_* token it requires (None when open)."""
    if configs is None:
        return _rows(symbols_c_text)
    names = {}
    stack = []  # one entry per open #if: True/False when known, None otherwise
    for line in symbols_c_text.splitlines():
        m = _COND.match(line)
        if m:
            kw, arg = m.groups()
            if kw in ("ifdef", "ifndef"):
                if arg in _GUARDED:
                    stack.append((arg in configs) == (kw == "ifdef"))
                else:
                    stack.append(None)
            elif kw == "if":
                stack.append((RISCV_NO_ATOMIC in configs)
                             if line.strip() == _NO_A_GUARD else None)
            elif kw == "elif":
                if stack:
                    stack[-1] = None
            elif kw == "else":
                if stack and stack[-1] is not None:
                    stack[-1] = not stack[-1]
            elif stack:
                stack.pop()
            continue
        if any(entry is False for entry in stack):
            continue
        names.update(_rows(line))
    return names


def missing_for_absent_driver(elf: bytes, symbols_c_text: str, configs: set) -> list:
    """The imports the board's table lacks that the full table exports: names that
    exist, behind a driver this board does not enable. [] when nothing is missing or
    any missing name is exported nowhere (a true gap, which stays an error)."""
    missing = missing_exports(elf, exported_names(symbols_c_text, configs))
    if not missing:
        return []
    everywhere = exported_names(symbols_c_text, set(_GUARDED))
    return missing if all(n in everywhere for n in missing) else []


def _symbols(elf: bytes):
    """(name, binding, defined) for each named symbol of a 32-bit LE ELF."""
    if len(elf) < 52 or elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 1:
        raise ElfFormatError("not a 32-bit little-endian ELF")
    shoff, = struct.unpack_from("<I", elf, 32)
    shentsize, shnum = struct.unpack_from("<HH", elf, 46)
    if shoff == 0 or shentsize < 40 or shoff + shnum * shentsize > len(elf):
        raise ElfFormatError("bad section header table")

    def shdr(i):
        f = struct.unpack_from("<IIIIIIIIII", elf, shoff + i * shentsize)
        return {"type": f[1], "offset": f[4], "size": f[5], "link": f[6]}

    for i in range(shnum):
        sh = shdr(i)
        if sh["type"] != SHT_SYMTAB:
            continue
        if sh["link"] >= shnum:
            raise ElfFormatError("symtab sh_link out of range")
        strsh = shdr(sh["link"])
        strtab = elf[strsh["offset"]:strsh["offset"] + strsh["size"]]
        if sh["offset"] + sh["size"] > len(elf):
            raise ElfFormatError("symtab past end of file")
        for off in range(sh["offset"], sh["offset"] + sh["size"] - 15, 16):
            st_name, _val, _size, st_info, _other, st_shndx = \
                struct.unpack_from("<IIIBBH", elf, off)
            if st_name == 0:
                continue
            end = strtab.find(b"\0", st_name)
            if st_name >= len(strtab) or end < 0:
                raise ElfFormatError("st_name past the string table")
            yield (strtab[st_name:end].decode("ascii", "replace"),
                   st_info >> 4, st_shndx != SHN_UNDEF)


def undefined_symbols(elf: bytes) -> list:
    """Names of the non-weak undefined symbols of a 32-bit little-endian ELF."""
    return [n for n, bind, defined in _symbols(elf)
            if not defined and bind != STB_WEAK]


def defined_symbols(elf: bytes) -> set:
    return {n for n, _bind, defined in _symbols(elf) if defined}


def missing_exports(elf: bytes, exported: set) -> list:
    return sorted({n for n in undefined_symbols(elf) if n not in exported})


def check_elf(elf_path: Path, symbols_c: Path, configs=None) -> list:
    return missing_exports(Path(elf_path).read_bytes(),
                           exported_names(Path(symbols_c).read_text(), configs))


def denied_imports(elf: bytes, exported: dict, bits: dict,
                   permissions: int) -> list:
    """(name, token) of each import whose required permission the app lacks."""
    out = set()
    for name in undefined_symbols(elf):
        token = exported.get(name)
        if token is None:
            continue
        need = bits.get(token)
        if need is None:
            raise ElfFormatError(f"unknown permission {token} on '{name}'")
        if not permissions & need:
            out.add((name, token))
    return sorted(out)


def check_elf_permissions(elf_path: Path, symbols_c: Path, abi_h: Path,
                          permissions: int, configs=None) -> list:
    return denied_imports(
        Path(elf_path).read_bytes(),
        exported_perms(Path(symbols_c).read_text(), configs),
        permission_bits(Path(abi_h).read_text()), permissions)
