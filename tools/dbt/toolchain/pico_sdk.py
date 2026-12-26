"""pico-sdk toolchain plugin for dbt (SCHED-02, ADR 065).

  sdk=pico-sdk, arch=arm_cortex_m   (RP2350, Cortex-M33 cores; its RISC-V cores with `--arch riscv`)

Neutral tools only: the xPack Arm and RISC-V compilers and the pico-sdk register headers, fetched and
pinned by `_neutral_fetch.py` into one per-user folder. Nothing of Espressif is used and
the PATH is never searched: a compiler found only there is reported and refused.

Search order for the folder holding the tools: `DUNEOS_PICO_SDK_ROOT`, then the marker
file `.duneos_pico_sdk`, then dbt's own folder.
"""

SDK      = "pico-sdk"
SDK_SLUG = "pico_sdk"
ARCH     = ["arm_cortex_m"]
TOOLCHAIN_MARKER = ".duneos_pico_sdk"
ROOT_ENV = "DUNEOS_PICO_SDK_ROOT"
USES_SDKCONFIG = False   # no Kconfig on this chip: dbt skips the sdkconfig guard
SUPPORTS_RAM_LOAD = True
SUPPORTS_CONFORMANCE = True
SUPPORTS_RISCV = True
FLASHES_BY_DRIVE = True  # the boot ROM's USB drive takes the images, no serial port does

DRIVE_WAIT_S = 30.0
TOUCH_RATE_DOWNLOAD = 1200   # duneos/usb_touch.h

import os
import platform
import shutil
import sys
import time
from pathlib import Path

from ..constants import CFLAGS_COMMON, CFLAGS_SECTION_GC, DUNEOS_ROOT, LDFLAGS
from . import _neutral_fetch as nf

ARM_TOOL = "arm-none-eabi-gcc"
ARM_PREFIX = "arm-none-eabi-"
RISCV_TOOL = "riscv-none-elf-gcc"
RISCV_PREFIX = "riscv-none-elf-"
SDK_TOOL = "pico-sdk"
QEMU_TOOL = "qemu-arm"
STARTUP_TOOLS = (ARM_TOOL, SDK_TOOL, QEMU_TOOL)

CORTEX_M33_FLAGS = ["-mcpu=cortex-m33", "-mthumb", "-mfloat-abi=hard", "-mfpu=fpv5-sp-d16"]
APP_GC_SCRIPT = Path(__file__).with_name("app_gc_arm.ld")


def version() -> str:
    return nf.load_pins()[SDK_TOOL]["version"]


def _candidate_roots() -> list[Path]:
    roots = []
    if os.environ.get(ROOT_ENV):
        roots.append(Path(os.environ[ROOT_ENV]))
    marker = DUNEOS_ROOT / TOOLCHAIN_MARKER
    if marker.exists() and marker.read_text().strip():
        roots.append(Path(marker.read_text().strip().splitlines()[0]))
    roots.append(nf.tools_dir())
    return roots


def find_toolchain_root() -> Path | None:
    """The first folder of the search order that holds the pinned pico-sdk."""
    pins = nf.load_pins()
    for root in _candidate_roots():
        if nf.is_present(SDK_TOOL, root, pins):
            return root
    return None


def sdk_dir() -> Path | None:
    root = find_toolchain_root()
    return nf.unpacked_path(SDK_TOOL, root) if root else None


def write_toolchain_path_marker(root: Path) -> None:
    (DUNEOS_ROOT / TOOLCHAIN_MARKER).write_text(f"{root}\n")


def explain_missing() -> str:
    return (f"The pinned pico-sdk {version()} and the Arm compiler are not in "
            f"{', '.join(str(r) for r in _candidate_roots())}.\n"
            f"Fetch them with: {nf.FETCH_COMMAND}")


def tool_dir(name: str) -> Path | None:
    """The unpacked folder of a pinned tool, from the first root that has it."""
    pins = nf.load_pins()
    for root in _candidate_roots():
        if nf.is_present(name, root, pins):
            return nf.unpacked_path(name, root, pins)
    return None


def _refuse_path_only(prefix: str, tool: str) -> None:
    found = shutil.which(prefix + "gcc")
    on_path = (f"\n{prefix}gcc was found on the PATH at {found}; it is not used: "
               "the pinned compiler is the only one this chip is built with." if found else "")
    sys.exit(f"ERROR: the pinned {tool} {nf.load_pins()[tool]['version']} is not fetched.{on_path}\n"
             f"Fetch it with: {nf.FETCH_COMMAND}")


def build_env() -> dict:
    env = dict(os.environ)
    sdk = sdk_dir()
    if sdk:
        env["PICO_SDK_PATH"] = str(sdk)
    return env


def setup_wizard(console=None) -> bool:
    """The toolchain step of `dbt setup`: fetch the pinned tools, True when all are there."""
    try:
        for name in STARTUP_TOOLS:
            nf.fetch(name)
    except nf.FetchError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return False
    root = find_toolchain_root()
    if root and not (DUNEOS_ROOT / TOOLCHAIN_MARKER).exists():
        write_toolchain_path_marker(root)
    return root is not None


def setup_cmake() -> Path:
    return DUNEOS_ROOT / "platform" / SDK_SLUG / "setup.cmake"


def find_compiler(arch: str, cpu: str) -> dict[str, Path]:
    """{cc, ld, objcopy, readelf, nm, ar, size, objdump} of the pinned xPack compiler:
    Arm for `arm_cortex_m`, RISC-V for `riscv32`."""
    if arch == "riscv32":
        tool, prefix = RISCV_TOOL, RISCV_PREFIX
    elif arch in ARCH:
        tool, prefix = ARM_TOOL, ARM_PREFIX
    else:
        sys.exit(f"ERROR: the pico-sdk plugin builds for {ARCH + ['riscv32']}, not {arch!r}")
    folder = tool_dir(tool)
    if folder is None:
        _refuse_path_only(prefix, tool)
    exe = ".exe" if platform.system() == "Windows" else ""
    names = {"cc": "gcc", "ld": "ld", "objcopy": "objcopy", "readelf": "readelf",
             "nm": "nm", "ar": "ar", "size": "size", "objdump": "objdump"}
    return {key: folder / "bin" / f"{prefix}{name}{exe}" for key, name in names.items()}


def cflags(board_cfg: dict, tc: dict | None = None) -> list[str]:
    """The compile flags of an app. With `tc`, the app libc's headers come first."""
    flags = CORTEX_M33_FLAGS + CFLAGS_COMMON + CFLAGS_SECTION_GC
    if tc:
        from .. import applibc
        flags = applibc.include_flags(tc, flags) + flags
    return flags


def ldflags(board_cfg: dict) -> list[str]:
    """The link flags of an app: ET_REL, collected from app_main and merged by app_gc_arm.ld."""
    return LDFLAGS + ["-Wl,--gc-sections", "-Wl,--require-defined=app_main", f"-Wl,-T,{APP_GC_SCRIPT}"]


def linker_script(board_dir: Path) -> Path | None:
    return None


def _not_yet(what: str) -> int:
    print(f"ERROR: {what} is not available for the pico-sdk plugin yet.", file=sys.stderr)
    return 1


def build_kernel(board_dir: Path, build_dir: Path, port: str | None,
                 sdkconfig: Path | None = None, stream=None, conformance=False, arch: str = "arm",
                 ram: bool = False) -> int:
    """The DuneOS kernel, which runs from flash; with `ram` or `conformance`, the bare images, which run from SRAM."""
    from . import _pico_image
    sdk = sdk_dir()
    if sdk is None:
        print(f"ERROR: {explain_missing()}", file=sys.stderr)
        return 1
    if arch == "riscv" and tool_dir(RISCV_TOOL) is None:
        try:
            nf.fetch(RISCV_TOOL)
        except nf.FetchError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 1
    tc = find_compiler("riscv32" if arch == "riscv" else "arm_cortex_m", "rp2350")
    build_dir.mkdir(parents=True, exist_ok=True)
    if not (ram or conformance):
        from . import _kernel_image, _pico_kernel
        try:
            _pico_kernel.build(board_dir, build_dir, tc, sdk)
            return 0
        except _kernel_image.ImageError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 1
    try:
        return _pico_image.build(board_dir, build_dir, tc, sdk, conformance=conformance, stream=stream,
                                 arch=arch)
    except _pico_image.ImageError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


def find_boot_drive() -> Path | None:
    """The mounted USB drive the boot ROM presents (volume label RP2350)."""
    user = os.environ.get("USER", "")
    for base in (Path("/run/media") / user, Path("/media") / user, Path("/media"), Path("/mnt"),
                 Path("/Volumes")):
        drive = base / "RP2350"
        if (drive / "INFO_UF2.TXT").exists():
            return drive
    return None


def boot_drive(wait_s: float = DRIVE_WAIT_S) -> Path | None:
    """The boot ROM's drive: mounted already, or after asking a running DuneOS for it by the 1200-baud touch.
    A desktop that does not mount drives by itself needs the person to do it within the wait."""
    drive = find_boot_drive()
    if drive is not None:
        return drive
    from .. import board_reset, serial_ports
    boards = [r for r in serial_ports.list_records() if (r.vid, r.pid) == serial_ports.RP2350_CDC]
    if len(boards) != 1:
        if boards:
            print(f"ERROR: {len(boards)} RP2350 boards run DuneOS; unplug all but one.", file=sys.stderr)
        return None
    print(f"  asking the board on {boards[0].device} for its boot drive")
    seams = board_reset.Seams()
    board_reset.touch(boards[0].device, TOUCH_RATE_DOWNLOAD, seams)
    end = time.monotonic() + wait_s
    while time.monotonic() < end:
        drive = find_boot_drive()
        if drive is not None:
            return drive
        time.sleep(0.5)
    return None


def _copy_to_drive(image: Path) -> int:
    if not image.exists():
        print(f"ERROR: {image} is missing: build first.", file=sys.stderr)
        return 1
    drive = boot_drive()
    if drive is None:
        print("ERROR: no drive named RP2350 is mounted. Hold BOOT, press and release RESET, "
              "then release BOOT (docs/dev/rp2350-recovery.md).", file=sys.stderr)
        return 1
    with open(image, "rb") as src, open(drive / image.name, "wb") as dst:
        shutil.copyfileobj(src, dst)
        dst.flush()
        try:
            os.fsync(dst.fileno())
        except OSError:
            pass    # the ROM leaves as soon as it has the last block
    print(f"  copied {image.name} to {drive}")
    return 0


def flash_kernel(build_dir: Path, port: str, baud: int, reset: list[str],
                 sdkconfig: Path | None = None, stream=None, ram: bool = False) -> int:
    rc = _copy_to_drive(build_dir / ("bare_ram.uf2" if ram else "duneos.uf2"))
    if rc == 0 and ram:
        print("  (RAM only: nothing was written to flash)")
    return rc


def monitor(port: str, build_dir: Path | None = None, sdkconfig: Path | None = None) -> None:
    _not_yet("the monitor")


def run_qemu(build_dir: Path, flash_image: Path | None, timeout_s: float, consume,
             sdkconfig: Path | None = None, gdb_port: int | None = None,
             before_kill=None, psram_mb: int = 0) -> tuple:
    return ("unsupported: QEMU has no RP2350; tests/qemu/m33/run_kernel.py boots the same kernel on its "
            "Cortex-M33 machines", 1)


def flash_partition(image: Path, offset: int, partition: str, port: str,
                    baud: int, reset: list[str]) -> int:
    """Through the boot drive: `port`, `baud` and `reset` are not used."""
    from .. import uf2
    out = image.with_suffix(".uf2")
    out.write_bytes(uf2.make_sparse_uf2(uf2.FLASH_BASE + offset, image.read_bytes()))
    return _copy_to_drive(out)


def read_kernel_version(port: str, baud: int, app_offset: int, reset: list[str]) -> str | None:
    return None


def image_kernel_version(image: Path) -> str | None:
    return None
