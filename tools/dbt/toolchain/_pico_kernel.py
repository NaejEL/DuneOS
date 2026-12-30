"""The DuneOS kernel of an RP2350 board: _kernel_image.py's build with this chip's files, then a UF2 file."""
import subprocess
from pathlib import Path

from .. import uf2
from ..constants import DUNEOS_ROOT
from . import _kernel_image
from ._pico_image import ARCH_DIR, CORE_FLAGS, PLATFORM, TINYUSB_SOURCES, sdk_include_dirs, sdk_sources

CHIP = DUNEOS_ROOT / "arch" / "rp2350"
CORE = DUNEOS_ROOT / "arch" / ARCH_DIR["arm"]
SHARED_BARE = ("bare_clocks.c", "bare_guard.c", "bare_report.c", "bare_log.c", "bare_fmt.c")
SHARED_HAL = ("hal_gpio.c", "hal_info.c", "hal_rom.c", "hal_time.c")
THIRD_FLAGS = ["-DPICO_BUILD=1", "-DPICO_NO_HARDWARE=0"]


def platform(sdk: Path) -> _kernel_image.Platform:
    tinyusb = DUNEOS_ROOT / "third_party" / "tinyusb"
    if not (tinyusb / "src" / "tusb.c").exists():
        raise _kernel_image.ImageError("third_party/tinyusb is not checked out (git submodule update --init).")
    sources = sorted((PLATFORM / "kernel").glob("*.c")) + sorted((CHIP / "kernel").glob("*.c"))
    sources += [PLATFORM / name for name in SHARED_BARE] + [CHIP / "hal" / name for name in SHARED_HAL]
    sources += [CORE / f"arm_{n}.c" for n in ("core", "fault", "imagedef", "irq", "start", "vectors")]
    sources += [CORE / "kernel" / "arm_flash_vectors.c", DUNEOS_ROOT / "lib" / "sha256" / "sha256.c", CORE / "sched" / "dsched_rp2350_arm.c",
                CHIP / "sched" / "dsched_rp2350.c", CHIP / "sched" / "dsched_ticket_lock.c"]
    return _kernel_image.Platform(
        arch=ARCH_DIR["arm"], core_flags=CORE_FLAGS["arm"], link_script=PLATFORM / "kernel" / "rp2350_kernel.ld",
        sources=sources,
        third=[(sdk / rel, []) for rel in sdk_sources()] + [(tinyusb / rel, []) for rel in TINYUSB_SOURCES],
        includes=[PLATFORM / "kernel", PLATFORM / "include", PLATFORM, CHIP / "kernel", CHIP / "hal", CORE,
                  CHIP / "sched", CHIP / "sched" / "include", tinyusb / "src",
                  DUNEOS_ROOT / "lib" / "sha256" / "include"],
        system_includes=sdk_include_dirs(sdk),
        # The two pieces of arch/rp2350/hal/heap_rp2350.h.
        defines=[*THIRD_FLAGS, "-DDUNEOS_IMAGE_IN_FLASH=1", "-DDHEAP_REGIONS_MAX=2u"])


def build(board_dir: Path, build_dir: Path, tc: dict, sdk: Path) -> Path:
    if not (board_dir / "gpio_policy.h").exists():
        raise _kernel_image.ImageError(f"{board_dir / 'gpio_policy.h'} is missing: it names the pins no image may "
                                       "drive (hand-written, one per board).")
    chip = platform(sdk)
    elf = _kernel_image.build(chip, board_dir, build_dir, tc, chip.core_flags)
    image = build_dir / "duneos.bin"
    done = subprocess.run([str(tc["objcopy"]), "-O", "binary", str(elf), str(image)], capture_output=True, text=True)
    if done.returncode != 0:
        raise _kernel_image.ImageError(done.stderr)
    out = build_dir / "duneos.uf2"
    out.write_bytes(uf2.make_uf2(uf2.FLASH_BASE, image.read_bytes()))
    print(f"  image: {image.stat().st_size} bytes in flash ({board_dir.name}); {out.name}")
    return out
