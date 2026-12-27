"""The C library is compiled for the core that runs it.

Every Xtensa chip of Espressif shares one toolchain, whose linker accepts an object of another
chip without a word: an ESP32 with the ESP32-S3's library stops on an illegal instruction at its
first printf. The library's own members are read, not the linked image, where the data between two
functions disassembles as anything.
"""

import re
import subprocess
import tempfile
from pathlib import Path

# SALT and SALTU (op0 0, op1 2, op2 6 and 7) came with the LX7, which the compiler calls 27xxxx.
# An older core's objdump prints another name for them, so the word is what is compared.
SALT_SINCE = 270000
_MARCH = re.compile(r"^#define __XTENSA_MARCH_EARLIEST (\d+)$", re.M)
_MEMBER = re.compile(r"^(\S+):\s+file format ")
_WORD = re.compile(r"^\s*[0-9a-f]+:\t([0-9a-f]{6})\s")
# Espressif's loop and vector instructions: their registers are kept per task, on first use, never in an interrupt.
_ESP = re.compile(r"^\s*[0-9a-f]+:\t[0-9a-f ]+\t(esp\.\S+)", re.M)
_ARCH = re.compile(r'Tag_(?:RISCV_arch|CPU_arch|CPU_name): "?([^"\n]+)"?')


def macros(cc) -> str:
    """What the compiler defines by itself: it describes the core, whatever the compiler's name."""
    return subprocess.run([str(cc), "-dM", "-E", "-x", "c", "-"], input="", capture_output=True,
                          text=True, check=True).stdout


def lacks_salt(macros_text: str) -> bool:
    m = _MARCH.search(macros_text)
    return bool(m) and int(m[1]) < SALT_SINCE


def salt_members(disassembly: str) -> dict:
    """{member: how many SALT and SALTU} of `objdump -d` on an archive."""
    found: dict = {}
    member = "?"
    for line in disassembly.splitlines():
        if m := _MEMBER.match(line):
            member = m[1]
        elif (m := _WORD.match(line)) and int(m[1], 16) & 0xEF000F == 0x620000:
            found[member] = found.get(member, 0) + 1
    return found


def arch_tags(readelf_text: str) -> set:
    return {t.strip() for t in _ARCH.findall(readelf_text)}


def foreign(tc: dict, archive: Path, flags: list) -> str:
    """Why `archive` is not for the core `tc` and `flags` compile for, or ""."""
    def run(*cmd):
        return subprocess.run([*map(str, cmd)], capture_output=True, text=True, check=True).stdout

    text = macros(tc["cc"])
    objdump = re.sub(r"nm(?=(\.exe)?$)", "objdump", str(tc["nm"]))
    if "__XTENSA__" in text:
        if not lacks_salt(text):
            return ""
        found = salt_members(run(objdump, "-d", archive))
        if not found:
            return ""
        return (f"{sum(found.values())} SALT/SALTU instructions, which this core does not have, in "
                + ", ".join(sorted(found)[:6]) + (" ..." if len(found) > 6 else ""))
    want = set()
    with tempfile.TemporaryDirectory() as tmp:
        # One march gives two tags: the compiler and the assembler differ on the version of an extension named without one.
        for name, source in (("core.c", "int core;\n"), ("core.S", ".text\n")):
            src, obj = Path(tmp, name), Path(tmp, "core.o")
            src.write_text(source)
            run(tc["cc"], *flags, "-c", src, "-o", obj)
            want |= arch_tags(run(tc["readelf"], "-A", obj))
    if "__riscv" in text:
        if used := sorted(set(_ESP.findall(run(objdump, "-d", archive)))):
            return f"{', '.join(used[:6])}: an interrupt could not use this library"
    other = arch_tags(run(tc["readelf"], "-A", archive)) - want
    return f"compiled for {', '.join(sorted(other))}, not {', '.join(sorted(want))}" if other else ""


def refusal(plugin, arch: str, cpu: str, build_dir: Path) -> str:
    """After a build: why the kernel must not be flashed, or "". Only ESP-IDF's builds keep a copy
    of the library; the others link the cached one, checked when it was built."""
    from .applibc import machine_flags
    archive = Path(build_dir) / "duneos_libc" / "libc.a"
    if not archive.is_file():
        return ""
    lines = (Path(build_dir) / "toolchain" / "cflags").read_text().split()
    why = foreign(plugin.find_compiler(arch, cpu), archive, machine_flags(lines))
    return f"the C library of this kernel is another core's: {why}" if why else ""
