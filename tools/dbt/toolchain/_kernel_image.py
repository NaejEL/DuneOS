"""Builds the DuneOS kernel with a neutral compiler, without a CMake project or ESP-IDF.

The files come from the kernel's own lists: `cmake -P kernel/dsched_kernel.cmake` reads the same sources.cmake as
the ESP-IDF build. A platform adds its files and link script (`Platform`). PicoLibc is the app libc's build
(applibc.py): no TLS, errno per task through `__errno()`.
"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path

from .. import applibc
from ..constants import DUNEOS_ROOT

KERNEL_CMAKE = DUNEOS_ROOT / "kernel" / "dsched_kernel.cmake"
CONFIG_H = "kernel_config.h"
FLAGS = ["-std=gnu17", "-Os", "-g3", "-ffunction-sections", "-fdata-sections", "-fno-common",
         "-D_GNU_SOURCE", "-DDUNEOS_KERNEL=1", "-DLFS_NO_DEBUG", "-DLFS_NO_WARN", "-DLFS_NO_ERROR", "-DCJSON_NESTING_LIMIT=16",
         "-DCFG_TUSB_MCU=OPT_MCU_RP2040"]
WARNINGS = ["-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-sign-compare", "-Wno-missing-field-initializers",
            "-Wno-unused-function"]
OWN_WARNINGS = WARNINGS + ["-Werror"]

ARCH_DEFINES = {"arm_cortex_m": ["-DCONFIG_DUNEOS_ARCH_ARM=1", "-DCONFIG_DUNEOS_FAULT_EXIT=1"]}


class ImageError(Exception):
    pass


@dataclass
class Platform:
    """What a chip adds to the neutral kernel."""
    arch: str                                   # DUNEOS_ARCH, a directory of arch/
    core_flags: list
    link_script: Path
    sources: list = field(default_factory=list)       # compiled with the kernel's flags and warnings
    third: list = field(default_factory=list)         # (source, extra flags): somebody else's code
    includes: list = field(default_factory=list)      # before the kernel's
    system_includes: list = field(default_factory=list)   # after everything else
    defines: list = field(default_factory=list)


def config_lines(board_dir: Path) -> list[str]:
    path = board_dir / "sdkconfig.board"
    if not path.exists():
        raise ImageError(f"{path} is missing: run bspgen first.")
    return [l for l in path.read_text(encoding="utf-8").splitlines() if l.startswith("CONFIG_") and "=" in l]


def write_config_header(lines: list[str], out: Path) -> None:
    out.parent.mkdir(exist_ok=True)
    text = "#pragma once\n"
    for line in lines:
        name, value = line.split("=", 1)
        text += f"#define {name} {1 if value == 'y' else value}\n"
    text += f'#include "{CONFIG_H}"\n'
    if not out.exists() or out.read_text() != text:
        out.write_text(text)


def kernel_files(arch: str, config: Path, build_dir: Path) -> tuple[list[Path], list[Path]]:
    """(sources, include directories) of the neutral kernel for this configuration."""
    out = build_dir / "kernel_files.txt"
    done = subprocess.run([applibc.find_tool("cmake"), f"-DDUNEOS_ROOT={DUNEOS_ROOT}", f"-DDUNEOS_ARCH={arch}",
                           f"-DCONFIG_FILE={config}", f"-DOUT={out}", "-P", str(KERNEL_CMAKE)],
                          capture_output=True, text=True)
    if done.returncode != 0:
        raise ImageError(f"{KERNEL_CMAKE.name} failed:\n{done.stderr}")
    rows = [line.split(" ", 1) for line in out.read_text(encoding="utf-8").splitlines()]
    return [Path(p) for k, p in rows if k == "src"], [Path(p) for k, p in rows if k == "inc"]


def _is_third_party(src: Path) -> bool:
    return (DUNEOS_ROOT / "third_party") in src.parents


def _fresh(obj: Path, stamp: str) -> bool:
    """The object is newer than everything it was made from, with the same command."""
    dep, cmd = obj.with_suffix(".d"), obj.with_suffix(".cmd")
    if not (obj.exists() and dep.exists() and cmd.exists()) or cmd.read_text() != stamp:
        return False
    made = obj.stat().st_mtime
    names = dep.read_text().split(":", 1)[1].replace("\\\n", " ").split()
    try:
        return all(os.stat(n).st_mtime <= made for n in names)
    except FileNotFoundError:
        return False


def _compile(job) -> tuple[int, str]:
    cc, src, obj, flags = job
    cmd = [str(c) for c in (cc, *flags, "-MMD", "-c", src, "-o", obj)]
    stamp = "\0".join(cmd)
    if _fresh(obj, stamp):
        return 0, ""
    obj.parent.mkdir(parents=True, exist_ok=True)
    done = subprocess.run(cmd, capture_output=True, text=True)
    if done.returncode == 0:
        obj.with_suffix(".cmd").write_text(stamp)
    return done.returncode, done.stderr


def build(platform: Platform, board_dir: Path, build_dir: Path, tc: dict, posix_flags: list,
          config: list[str] | None = None) -> Path:
    """Compiles and links; returns the ELF. `posix_flags` are the app compile's machine flags (applibc's key)."""
    build_dir.mkdir(parents=True, exist_ok=True)
    lines = config if config is not None else config_lines(board_dir)
    config_txt = build_dir / "kernel.config"
    config_txt.write_text("\n".join(lines) + "\n")
    config_h = build_dir / "config" / "sdkconfig.h"      # the name the kernel includes it by
    write_config_header(lines, config_h)

    libc = applibc.ensure(tc, posix_flags)
    sources, includes = kernel_files(platform.arch, config_txt, build_dir)
    own = [d for d in includes if "duneos_posix" not in str(d)]
    posix = [d for d in includes if "duneos_posix" in str(d)]
    # PicoLibc has <pthread.h>'s neighbours but not the header: the layer's come first, as system headers.
    inc = [f"-I{d}" for d in [*platform.includes, *own, board_dir, config_h.parent]] + [f"-I{d}" for d in posix]
    inc += [f"-isystem{libc.include}"] + [f"-idirafter{d}" for d in platform.system_includes]
    base = [*platform.core_flags, *FLAGS, *ARCH_DEFINES[platform.arch], *platform.defines, "-include", str(config_h), *inc]

    jobs = []
    for src in [*sources, *platform.sources]:
        third = _is_third_party(src)
        rel = src.relative_to(DUNEOS_ROOT)
        obj = build_dir / "obj" / rel.parent / (src.stem + ".o")
        jobs.append((tc["cc"], src, obj, base + (["-w"] if third else OWN_WARNINGS)))
    for src, extra in platform.third:
        obj = build_dir / "obj" / "third" / (src.stem + ".o")
        jobs.append((tc["cc"], src, obj, [*base, "-w", *extra]))

    bad = 0
    with ThreadPoolExecutor(max_workers=int(os.environ.get("DUNEOS_JOBS", os.cpu_count() or 4))) as pool:
        for (_, src, _, _), (rc, err) in zip(jobs, pool.map(_compile, jobs)):
            if err:
                print(err, file=sys.stderr)
            bad += rc != 0
    if bad:
        raise ImageError(f"{bad} file(s) did not compile")

    elf = build_dir / "duneos.elf"
    libgcc = subprocess.run([str(tc["cc"]), *platform.core_flags, "-print-libgcc-file-name"],
                            capture_output=True, text=True).stdout.strip()
    link = [tc["cc"], *platform.core_flags, "-nostdlib", "-nostartfiles", "-static", f"-T{platform.link_script}",
            f"-Wl,-Map={build_dir / 'duneos.map'}", "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments",
            "-Wl,--print-memory-usage", *(obj for _, _, obj, _ in jobs),
            "-Wl,--start-group", libc.archive, libgcc, "-Wl,--end-group", "-o", elf]
    done = subprocess.run([str(c) for c in link], capture_output=True, text=True)
    sys.stderr.write(done.stderr)
    if done.returncode != 0:
        raise ImageError("the kernel did not link")
    print(done.stdout, end="")
    return elf
