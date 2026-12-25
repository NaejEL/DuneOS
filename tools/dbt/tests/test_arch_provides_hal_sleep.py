"""PWR-03: every architecture that builds the kernel defines what the neutral code calls from hal_sleep.h.

`pm.c` and the boot core call `duneos_hal_sleep_*`; the kernel component is linked whole-archive,
so an architecture whose `arch.cmake` lists no definition of one of them compiles and then fails
to link (the RISC-V kernels did, on the Guition board). A host test cannot see it: only the link
does.

Reads the git index (or, for the red demonstration, any commit through `rev`), never the
working tree.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

HEADER = "kernel/duneos_kernel/include/duneos/hal_sleep.h"
NEUTRAL_ROOTS = ("kernel/", "platform/", "lib/")
BASE_HAL_MARKER = "hal_time.c"
CALL = re.compile(r"\b(duneos_hal_sleep_\w+)\s*\(")
SRC = re.compile(r'"\$\{(CMAKE_CURRENT_LIST_DIR|_DUNEOS_PORTABLE_HAL)\}/([^"]+\.c)"')
PORTABLE_HAL_DIR = "arch/xtensa_esp32s3/hal"
ARCH_CMAKE = re.compile(r"arch/[^/]+/arch\.cmake")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def _show(rev: str, path: str) -> str:
    return _git("show", f"{rev}:{path}")


def _paths(rev: str) -> list[str]:
    if rev == "":
        return _git("ls-files").splitlines()
    return _git("ls-tree", "-r", "--name-only", rev).splitlines()


def called_functions(rev: str = "") -> set[str]:
    """The hal_sleep.h functions the neutral code calls."""
    declared = set(CALL.findall(_strip_c(_show(rev, HEADER))))
    called = set()
    for path in _paths(rev):
        if path.startswith(NEUTRAL_ROOTS) and path.endswith(".c"):
            called |= declared & set(CALL.findall(_strip_c(_show(rev, path))))
    return called


def arch_sources(cmake_path: str, text: str) -> list[str]:
    base = str(Path(cmake_path).parent)
    return [(PORTABLE_HAL_DIR if var == "_DUNEOS_PORTABLE_HAL" else base) + "/" + rel
            for var, rel in SRC.findall(text)]


def missing(rev: str = "") -> list[str]:
    """`<arch.cmake>: <function>` for each function no listed source of a kernel arch defines."""
    wanted = called_functions(rev)
    tracked = set(_paths(rev))
    bad = []
    for path in sorted(tracked):
        if not ARCH_CMAKE.fullmatch(path):
            continue
        sources = arch_sources(path, _show(rev, path))
        if not any(s.endswith("/" + BASE_HAL_MARKER) for s in sources):
            continue  # an overlay (xtensa_esp32): the base arch supplies the kernel HAL
        bodies = "\n".join(_strip_c(_show(rev, s)) for s in sources if s in tracked)
        for fn in sorted(wanted):
            if not re.search(rf"^[\w \*]*\b{fn}\s*\([^;{{]*\)\s*\{{", bodies, re.M):
                bad.append(f"{path}: {fn}")
    return bad


def test_the_scan_is_not_vacuous():
    assert {"duneos_hal_sleep_wake", "duneos_hal_sleep_enter"} <= called_functions()
    archs = [p for p in _paths("") if ARCH_CMAKE.fullmatch(p)]
    assert len(archs) >= 3
    assert any(arch_sources(p, _show("", p)) for p in archs)


def test_the_check_sees_a_missing_definition():
    path = "arch/riscv32/arch.cmake"
    text = _show("", path)
    assert "arch/riscv32/hal/hal_sleep.c" in arch_sources(path, text)
    stripped = text.replace('"${CMAKE_CURRENT_LIST_DIR}/hal/hal_sleep.c"', "")
    assert "arch/riscv32/hal/hal_sleep.c" not in " ".join(arch_sources(path, stripped))


def test_every_kernel_arch_defines_the_sleep_hal():
    assert missing() == []
