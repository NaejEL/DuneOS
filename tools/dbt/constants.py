import os
import tempfile
from pathlib import Path

DUNEOS_ROOT       = Path(__file__).resolve().parent.parent.parent
SDK_DIR           = DUNEOS_ROOT / "sdk"
SDK_INCLUDE       = DUNEOS_ROOT / "kernel" / "duneos_kernel" / "include"
LIBDUNE_DIR       = DUNEOS_ROOT / "libdune"
# The standard header names an app includes (<sys/socket.h>, <netdb.h>, ...). On
# an app's include path and the POSIX probe's, never on the kernel's: ESP-IDF's
# lwIP ships headers of the same names there.
APP_STD_INCLUDE   = SDK_DIR / "net" / "include" / "posix"

BOARD_FILE        = DUNEOS_ROOT / ".duneos_board"


def write_board_file(board: str, path: "Path | None" = None) -> None:
    """Set the active board, atomically.

    CMakeLists.txt reads .duneos_board on every configure and falls back to a
    hardcoded default when the file is ABSENT, then aborts with FATAL_ERROR if
    that default differs from the board the build dir was configured for. A
    plain truncate-and-write (or a delete-and-recreate) opens a window where a
    concurrent configure sees no file and takes the fallback — which surfaces
    as "Board changed: 'X' → 'esp32s3-devkitc'" and reads exactly like a bench
    defect. os.replace() is atomic on POSIX and Windows, so a reader gets
    either the old content or the new one.
    """
    target = Path(path) if path is not None else BOARD_FILE
    fd, tmp = tempfile.mkstemp(dir=str(target.parent), prefix=".duneos_board.")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(board + "\n")
        os.replace(tmp, target)
    except BaseException:
        Path(tmp).unlink(missing_ok=True)
        raise

# `dbt build` exit code when the app does not apply to the active board: not
# zero (nothing was built), not 1 (nothing is broken).
EXIT_SKIPPED = 2

MANIFEST_YAML_FILE = "duneos.yaml"
MANIFEST_JSON_FILE = "manifest.json"   # deprecated — read-only compat
APP_BUILD_DIR      = "build"
APP_ELF_NAME       = "app.elf"
MANIFEST_SECTION   = ".duneos_manifest"

# The app libc (OSAL-03) is built without TLS and finds errno through this
# function: the one libdune defines and the kernel answers per task.
APP_ERRNO_FUNCTION = "__errno"
# Sections and relocation-type prefixes that mean "thread-local storage": an app
# has no TLS block, so any of them is a build error (OSAL-03 AC9).
TLS_SECTIONS = (".tbss", ".tdata")
TLS_RELOC_PREFIXES = ("R_XTENSA_TLS", "R_RISCV_TPREL", "R_RISCV_TLS")

XTENSA_CPUS = {"esp32", "esp32s2", "esp32s3"}
RISCV_CPUS  = {"esp32c2", "esp32c3", "esp32c5", "esp32c6", "esp32h2", "esp32p4"}

CFLAGS_COMMON = [
    "-fno-builtin",
    "-fno-common",
    "-ffreestanding",
    "-nostdlib",
    "-Os",
    "-std=c17",
    # -std=c17 sets __STRICT_ANSI__, which prevents PicoLibc from exposing POSIX
    # functions (clock_gettime, etc.) by default.  Explicitly request POSIX.1-2008.
    "-D_POSIX_C_SOURCE=200809L",
    "-Wall",
    "-Wextra",
    "-Werror=implicit-function-declaration",
]

# One section per function and per object. The Xtensa app link garbage-collects the
# unreferenced ones (`ld -r` does gc-sections once a root is given: the
# `--require-defined=app_main` and the KEEPs of the app linker script) and the same
# script folds the survivors back into one .text/.rodata/.data/.bss, which undoes
# the section-count explosion that inflates the loader's per-load transient buffers
# (shdrs/shstrtab/symtab/strtab). Xtensa only: the RISC-V link has no gc script yet,
# so there these flags would only multiply the sections. See ADR 022.
CFLAGS_SECTION_GC = ["-ffunction-sections", "-fdata-sections"]

# Code size, measured on the CardPuter's launcher, settings and files over the
# SDK sources (SDK-SLIM-01, ADR 022 addendum): `-mno-target-align` stops the assembler
# padding branch targets (about 130 B per app, only a fetch-speed hint),
# `-fno-jump-tables` turns every switch into compares (no table in .rodata and none of
# its relocations), `-fno-tree-sra` keeps small structs in memory instead of splitting
# them into scalars (smaller under -Os). Together 1.1% of the three apps' bytes.
# FIT-01 added five that stop the optimiser trading size for speed under -Os: no
# common-subexpression pass across jumps, no hoisting of loop invariants, no tail merging,
# no dominator-tree rewrite, no loop-invariant motion on trees. Measured on usb_shell,
# telnetd, iconcache, settings, launcher, ntpd and bala: 4849 B over the 61 CardPuter apps
# (ADR 022 addendum); `wpa_supplicant` grows by 24 to 32 B.
CFLAGS_XTENSA_SIZE = ["-mno-target-align", "-fno-jump-tables", "-fno-tree-sra",
                      "-fno-cse-follow-jumps", "-fno-move-loop-invariants",
                      "-fno-tree-tail-merge", "-fno-tree-dominator-opts",
                      "-fno-tree-loop-im"]

# Xtensa: long calls required when code may run from PSRAM
CFLAGS_XTENSA = ["-mlongcalls"] + CFLAGS_XTENSA_SIZE + CFLAGS_SECTION_GC

# RISC-V: -mno-relax keeps ET_REL output predictable. The float ABI is not here: it follows
# the cpu's ISA string (riscv_float_abi).
# -msmall-data-limit=0: GCC's default puts small globals in .sdata/.sbss, which the
# loader does not place (lib/elf classifies them SEC_IGNORE), so every such symbol
# relocated to address 0 and jtag_shell faulted on its first __duneos_api_ptr load.
CFLAGS_RISCV = ["-mno-relax", "-msmall-data-limit=0"]

# GCC knows no `-mcpu=esp32c3`; each chip is named by its ISA string. The float ABI follows
# the F and D letters of that string (riscv_float_abi), the way ESP-IDF picks the kernel's.
RISCV_MARCH = {
    "esp32c2": "rv32imc_zicsr_zifencei",
    "esp32c3": "rv32imc_zicsr_zifencei",
    "esp32c5": "rv32imac_zicsr_zifencei",
    "esp32c6": "rv32imac_zicsr_zifencei",
    "esp32h2": "rv32imac_zicsr_zifencei",
    "esp32p4": "rv32imafc_zicsr_zifencei",
}

# e_flags & EF_RISCV_FLOAT_ABI_MASK of an object built for each -mabi.
RISCV_FLOAT_ABI_EFLAGS = {"ilp32": 0x0, "ilp32f": 0x2}


def riscv_float_abi(cpu: str) -> str:
    """`-mabi` for a RISC-V cpu: ilp32f where the base ISA has F and no D, else ilp32.

    The kernel and every app share one float ABI, checked at build and at load.
    """
    march = RISCV_MARCH[cpu]
    base = march.split("_", 1)[0].removeprefix("rv32")
    if "d" in base:
        raise ValueError(
            f"{cpu}: -march={march} has the D extension; no float ABI is defined for it")
    return "ilp32f" if "f" in base else "ilp32"


# FreeRTOS RISC-V `RvFPUSaveArea`: 32 registers and fcsr, carved from the bottom of the stack
# of every task that touches the FPU (riscv/rvruntime-frames.h in ESP-IDF 6.0.1 and 6.1.1).
RISCV_FPU_SAVE_BYTES = 132


def fpu_save_bytes(cpu: str) -> int:
    """Stack a task needs for its FPU context: 0 unless the cpu is RISC-V with F."""
    return RISCV_FPU_SAVE_BYTES if cpu in RISCV_MARCH and riscv_float_abi(cpu) != "ilp32" else 0


LDFLAGS = [
    "-r",          # ET_REL output
    "-nostdlib",
]
