"""The constructors of a linked kernel are run (ADR 063, addendum).

DuneOS's drivers register from constructors, and ESP-IDF makes its inter-core task from one: a
start-up code that walks the wrong bounds boots a kernel with no /dev, and no error. The C library
holds that loop on ESP-IDF, and one of its build options breaks it. So each build looks at the
image: every driver's constructor is in the array, and the function that walks the array reads the
address of its end.
"""

import re
import subprocess
from pathlib import Path

# The function that walks the array: PicoLibc's, or the start-up code of a chip without ESP-IDF.
RUNNERS = ("__libc_init_array", "Reset_Handler", "rv_start")
START, END = "__init_array_start", "__init_array_end"
DRIVER = re.compile(r"^_drv_ctor_")

_NM = re.compile(r"^([0-9a-f]{8}) \S (\S+)$", re.M)
_WORD = re.compile(r"\b(?:0x)?([0-9a-f]{8})\b")
_DUMP = re.compile(r"^ [0-9a-f]+ ((?:[0-9a-f]{8} ?)+)", re.M)


def symbols(nm_text: str) -> dict:
    """{name: [addresses]}; a static name may appear more than once."""
    out: dict = {}
    for m in _NM.finditer(nm_text):
        out.setdefault(m[2], []).append(int(m[1], 16))
    return out


def array_words(dump_text: str) -> set:
    """`objdump -s` of the array, a little-endian image's bytes, as addresses."""
    return {int.from_bytes(bytes.fromhex(w), "little")
            for m in _DUMP.finditer(dump_text) for w in m[1].split()}


def problems(syms: dict, words: set, runner: str, disassembly: str) -> list:
    start, end = syms[START][0], syms[END][0]
    drivers = {n: a for n, addrs in syms.items() if DRIVER.match(n) for a in addrs}
    if not drivers:
        return ["the image has no driver constructor (_drv_ctor_*)"]
    # The low bit of an address in the array says Thumb on an Arm chip.
    lost = sorted(n for n, a in drivers.items() if a not in words and a | 1 not in words)
    bad = [f"{n} is not between {START} and {END}" for n in lost]
    read = {int(w, 16) for w in _WORD.findall(disassembly)}
    if start == end or end not in read:
        bad.append(f"{runner} never reads {END} ({end:#x}): it runs no constructor or not all")
    return bad


def check(elf: Path, tc: dict) -> list:
    objdump = re.sub(r"nm(?=(\.exe)?$)", "objdump", str(tc["nm"]))

    def run(*cmd):
        return subprocess.run([*map(str, cmd)], capture_output=True, text=True, check=True).stdout

    syms = symbols(run(tc["nm"], elf))
    runner = next((r for r in RUNNERS if r in syms), None)
    if runner is None or START not in syms or END not in syms:
        return [f"no {' or '.join(RUNNERS)}, or no {START}/{END}, in {elf.name}"]
    words = array_words(run(objdump, "-s", f"--start-address={syms[START][0]:#x}",
                            f"--stop-address={syms[END][0]:#x}", elf))
    return problems(syms, words, runner, run(objdump, "-d", f"--disassemble={runner}", elf))


def refusal(plugin, arch: str, cpu: str, build_dir: Path) -> str:
    """After a build: why the kernel must not be flashed, or "". An image without a kernel (the
    RP2350's bare one) has no such ELF."""
    elf = Path(build_dir) / "duneos.elf"
    lost = check(elf, plugin.find_compiler(arch, cpu)) if elf.is_file() else []
    return ("this kernel would not run its constructors, so it would have no /dev:\n  "
            + "\n  ".join(lost)) if lost else ""
