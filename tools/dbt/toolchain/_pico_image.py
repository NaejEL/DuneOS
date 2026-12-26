"""Builds the bare image of the RP2350 with the pinned neutral compiler (SCHED-02).

No CMake: the compiler is driven here, so the build has no tool but the ones `pins.yaml` names.
Outputs, all in the build directory:
  bare.elf         the SRAM image (vector table at 0x20000000, everything linked there)
  bare_ram.uf2     the same bytes as a RAM-only UF2: loaded into SRAM by the boot ROM, no flash write
  bare_flash.uf2   a flash image: a small stage in flash that copies the SRAM image out and enters it
  bare.map         the link map, checked against the pico-sdk file list and the banned names
"""
import re
import subprocess
import sys
from pathlib import Path

from .. import uf2
from ..constants import DUNEOS_ROOT

PLATFORM = DUNEOS_ROOT / "platform" / "pico_sdk"
SDK_SOURCES_FILE = PLATFORM / "sdk_sources.txt"
IMAGES = PLATFORM / "images"
IMAGE_NAMES = ("bringup", "contract", "clauses")

# What the pico-sdk's own code may never pull in: locks that depend on the chip's SIO spinlocks
# (erratum E2), the runtime, and anything that allocates or schedules.
BANNED_SDK_NAMES = ("spin_lock", "mutex", "critical_section", "alarm", "multicore", "stdio",
                    "runtime", "crt0", "sync")

TINYUSB_SOURCES = (
    "src/tusb.c", "src/common/tusb_fifo.c", "src/device/usbd.c", "src/device/usbd_control.c",
    "src/class/cdc/cdc_device.c", "src/portable/raspberrypi/rp2040/dcd_rp2040.c",
    "src/portable/raspberrypi/rp2040/rp2040_usb.c",
)

CORE_FLAGS = {
    "arm": ["-mcpu=cortex-m33", "-mthumb", "-mfloat-abi=hard", "-mfpu=fpv5-sp-d16"],
    # The full string of the datasheet (3.8.9). No small data: the image has no global pointer.
    "riscv": ["-march=rv32ima_zicsr_zifencei_zba_zbb_zbs_zbkb_zca_zcb_zcmp", "-mabi=ilp32",
              "-msmall-data-limit=0"],
}
ARCH_DIR = {"arm": "arm_cortex_m", "riscv": "riscv_hazard3"}
COMMON_FLAGS = [
    "-std=gnu17", "-Os", "-g3", "-ffreestanding", "-ffunction-sections", "-fdata-sections",
    "-fno-tree-loop-distribute-patterns", "-fno-common", "-DPICO_BUILD=1", "-DPICO_NO_HARDWARE=0",
]
OWN_WARNINGS = ["-Wall", "-Wextra", "-Werror"]


class ImageError(Exception):
    pass


def sdk_sources() -> list[str]:
    return _list(SDK_SOURCES_FILE)


def _list(path: Path) -> list[str]:
    out = []
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            out.append(line)
    return out


def conformance_config(name: str = "clauses", arch: str = "arm") -> dict[str, list[str]] | None:
    """B's additions to the image `name`: `src <path>`, `inc <dir>`, `def NAME=VALUE` lines; `src.arm` or
    `src.riscv` is for that architecture only."""
    CONFORMANCE_FILE = IMAGES / f"{name}.txt"
    if name not in IMAGE_NAMES or not CONFORMANCE_FILE.exists():
        return None
    cfg = {"src": [], "inc": [], "def": []}
    for line in _list(CONFORMANCE_FILE):
        word, _, rest = line.partition(" ")
        kind, _, only = word.partition(".")
        if kind not in cfg or not rest.strip() or only not in ("", *ARCH_DIR):
            raise ImageError(f"{CONFORMANCE_FILE.name}: cannot read the line {line!r}")
        if only in ("", arch):
            cfg[kind].append(rest.strip())
    return cfg


def sdk_include_dirs(sdk: Path) -> list[Path]:
    dirs = []
    for group in ("common", "rp2_common", "rp2350", "boards"):
        dirs += sorted((sdk / "src" / group).glob("*/include"))
    dirs.append(sdk / "src" / "boards" / "include")
    return [d for d in dirs if d.is_dir()]


def check_link_map(map_text: str, sdk: Path | None, allowed: list[str]) -> list[str]:
    """Problems of a link map: an object of the pico-sdk that is not on the list, or one named
    after a lock, a runtime or an allocator. Only the pico-sdk's own files are judged."""
    problems = []
    seen = set()
    for obj in re.findall(r"^\s*(?:\.\S+\s+)?(?:0x[0-9a-f]+\s+0x[0-9a-f]+\s+)?(\S+\.o)\b", map_text, re.M):
        seen.add(obj)
    for obj in sorted(seen):
        path = obj.replace("\\", "/")
        if "pico-sdk" not in path and "/pico_sdk_obj/" not in path:
            continue
        name = Path(path).name
        stem = Path(path).stem
        if not any(Path(a).stem == stem for a in allowed):
            problems.append(f"{name}: a pico-sdk object that is not on the tracked list")
        for banned in BANNED_SDK_NAMES:
            if banned in stem:
                problems.append(f"{name}: names {banned}, which this image never links")
    return problems


def _run(cmd: list, stream=None, cwd=None) -> int:
    cmd = [str(c) for c in cmd]
    if stream is not None:
        return stream(cmd, cwd=cwd)
    return subprocess.run(cmd, cwd=cwd).returncode


def _compile(cc, src: Path, obj: Path, flags: list, stream) -> int:
    obj.parent.mkdir(parents=True, exist_ok=True)
    return _run([cc, *flags, "-MMD", "-c", src, "-o", obj], stream)


def build(board_dir: Path, build_dir: Path, tc: dict, sdk: Path, conformance=False,
          stream=None, arch: str = "arm") -> int:
    board = board_dir.name
    tinyusb = DUNEOS_ROOT / "third_party" / "tinyusb"
    if not (tinyusb / "src" / "tusb.c").exists():
        print("ERROR: third_party/tinyusb is not checked out (git submodule update --init).",
              file=sys.stderr)
        return 1
    extra = None
    if conformance:
        image = conformance if isinstance(conformance, str) else "clauses"
        extra = conformance_config(image, arch)
        if extra is None:
            print(f"ERROR: --conformance={image}: no image of that name (one of {', '.join(IMAGE_NAMES)}); "
                  f"each is listed in platform/pico_sdk/images/<name>.txt.", file=sys.stderr)
            return 1
    if not (board_dir / "gpio_policy.h").exists():
        print(f"ERROR: {board_dir / 'gpio_policy.h'} is missing: it names the pins no image may drive "
              "(hand-written, one per board).", file=sys.stderr)
        return 1
    if not (board_dir / "board_config.h").exists():
        print(f"ERROR: {board_dir / 'board_config.h'} is missing: run bspgen first.", file=sys.stderr)
        return 1

    includes = [board_dir, PLATFORM / "include", PLATFORM, DUNEOS_ROOT / "arch" / "rp2350" / "hal",
                DUNEOS_ROOT / "arch" / ARCH_DIR[arch], tinyusb / "src"]
    includes += [DUNEOS_ROOT / p for p in (extra["inc"] if extra else [])]
    inc_flags = [f"-I{d}" for d in includes]
    # The SDK has a <stdatomic.h> of its own, which the RISC-V build must not take for the compiler's.
    inc_flags += [f"{'-I' if arch == 'arm' else '-idirafter'}{d}" for d in sdk_include_dirs(sdk)]
    defines = [f"-D{d}" for d in (extra["def"] if extra else [])]
    core = CORE_FLAGS[arch]
    own = core + COMMON_FLAGS + OWN_WARNINGS + defines + inc_flags
    third = core + COMMON_FLAGS + defines + inc_flags

    jobs: list[tuple[Path, Path, list]] = []
    obj_dir = build_dir / "obj"

    def add(src: Path, flags: list, group: str) -> None:
        jobs.append((src, obj_dir / group / (src.stem + ".o"), flags))

    for rel in sdk_sources():
        add(sdk / rel, third, "pico_sdk_obj")
    for rel in TINYUSB_SOURCES:
        add(tinyusb / rel, third, "tinyusb")
    for folder in ("arch/rp2350/hal", f"arch/{ARCH_DIR[arch]}", "platform/pico_sdk"):
        for src in sorted((DUNEOS_ROOT / folder).glob("*.c")):
            add(src, own, folder.replace("/", "_"))
    for name in ("rv_entry.S", "rv_vectors.S") if arch == "riscv" else ():
        add(DUNEOS_ROOT / "arch" / ARCH_DIR[arch] / name, own, f"arch_{ARCH_DIR[arch]}")
    for rel in (extra["src"] if extra else []):
        add(DUNEOS_ROOT / rel, own, "conformance")

    for src, obj, flags in jobs:
        if _compile(tc["cc"], src, obj, flags, stream) != 0:
            return 1

    elf = build_dir / "bare.elf"
    map_file = build_dir / "bare.map"
    libgcc = subprocess.run([str(tc["cc"]), *core, "-print-libgcc-file-name"],
                            capture_output=True, text=True).stdout.strip()
    objects = [obj for _, obj, _ in jobs]
    link = [tc["cc"], *core, "-nostdlib", "-static", f"-T{PLATFORM / 'rp2350_sram.ld'}",
            f"-Wl,-Map={map_file}", "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments",
            "-Wl,--print-memory-usage", *objects, libgcc, "-o", elf]
    if _run(link, stream) != 0:
        return 1

    problems = check_link_map(map_file.read_text(encoding="utf-8", errors="replace"), sdk,
                              sdk_sources())
    if problems:
        print("ERROR: the link map holds pico-sdk code this image must not have:", file=sys.stderr)
        for line in problems:
            print(f"  {line}", file=sys.stderr)
        return 1

    payload = build_dir / "bare_sram.bin"
    if _run([tc["objcopy"], "-O", "binary", elf, payload], stream) != 0:
        return 1
    sram_bytes = payload.read_bytes()
    sram_bytes += b"\0" * (-len(sram_bytes) % 4)
    payload.write_bytes(sram_bytes)

    ram_uf2 = build_dir / "bare_ram.uf2"
    if arch == "riscv":
        ram_uf2.write_bytes(uf2.make_uf2(uf2.SRAM_BASE, sram_bytes, uf2.FAMILY_RP2350_RISCV))
        print(f"  image: {len(sram_bytes)} bytes in SRAM ({board}, RISC-V); "
              f"{ram_uf2.stat().st_size // 1024} KiB ram uf2")
        return 0

    stage_obj = build_dir / "obj" / "stage1.o"
    stage_elf = build_dir / "bare_flash.elf"
    cmd = [tc["cc"], *core, "-c", DUNEOS_ROOT / "arch" / "arm_cortex_m" / "stage1.S",
           f'-DPAYLOAD_BIN="{payload}"', "-o", stage_obj]
    if _run(cmd, stream) != 0:
        return 1
    cmd = [tc["cc"], *core, "-nostdlib", "-static",
           f"-T{PLATFORM / 'rp2350_flash_stage.ld'}", "-Wl,--no-warn-rwx-segments",
           stage_obj, "-o", stage_elf]
    if _run(cmd, stream) != 0:
        return 1
    flash_bin = build_dir / "bare_flash.bin"
    if _run([tc["objcopy"], "-O", "binary", stage_elf, flash_bin], stream) != 0:
        return 1

    ram_uf2.write_bytes(uf2.make_uf2(uf2.SRAM_BASE, sram_bytes))
    (build_dir / "bare_flash.uf2").write_bytes(uf2.make_uf2(uf2.FLASH_BASE, flash_bin.read_bytes()))
    print(f"  image: {len(sram_bytes)} bytes in SRAM ({board}); "
          f"{ram_uf2.stat().st_size // 1024} KiB ram uf2, "
          f"{(build_dir / 'bare_flash.uf2').stat().st_size // 1024} KiB flash uf2")
    return 0
