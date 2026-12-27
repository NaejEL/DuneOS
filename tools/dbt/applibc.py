"""OSAL-03: the libc an app links against, built from the pinned PicoLibc.

`third_party/picolibc` (a git submodule, upstream, unpatched) is built by
PicoLibc's own CMake project for the app's compiler and ISA flags, with no
thread-local storage and `errno` reached through `__errno()`. The result is the
archive `purelibc` takes members from and the header tree apps compile against.
The ESP-IDF kernels link the same PicoLibc in a second configuration (`KERNEL_*`
below), built through this file by platform/esp_idf/esp_libc. The two never link
together, because an app is `ld -r`.

The build is cached under `build/applibc/<key>/`; the key covers the PicoLibc
commit, the compiler and the machine flags, so a toolchain or board change
builds its own copy.
"""

import argparse
import hashlib
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

from . import isacheck
from .constants import APP_ERRNO_FUNCTION, DUNEOS_ROOT

PICOLIBC_DIR = DUNEOS_ROOT / "third_party" / "picolibc"
CACHE_DIR = DUNEOS_ROOT / "build" / "applibc"
STAMP = ".dbt-applibc-complete"
ARCHIVE = "libc.a"
INCLUDE_SUBDIR = Path("picolibc") / "include"

# What makes the app libc an app libc. TLS off turns errno into a call to the
# function below; MinSizeRel is -Os, the flag the apps themselves use.
CMAKE_OPTIONS = {
    "CMAKE_BUILD_TYPE": "MinSizeRel",
    "__THREAD_LOCAL_STORAGE": "OFF",
    "__PICOLIBC_ERRNO_FUNCTION": APP_ERRNO_FUNCTION,
}

# The toolchain's PicoLibc is upstream plus Espressif's POSIX layer: the pthread
# types, `<dirent.h>`, `htonl` in `<endian.h>`, `sched_yield`, the POSIX feature
# macros. The kernel's headers carry the same layer, so these files are what the
# app and the kernel share. They are laid over the vendored tree; only
# `picolibc.h`, the build configuration (no TLS, errno through a function), is
# never taken from the toolchain.
CONFIG_HEADER = "picolibc.h"

# The kernel's configuration: what ESP-IDF's toolchain chose for its own build, so that the
# snprintf family apps take from the kernel formats as before. PicoLibc's CMake has no option
# for the lines below; meson writes them in the same generated header. With __INIT_FINI_FUNCS,
# __libc_init_array() of 1.8.10 ends its second loop at the wrong address and runs no constructor.
# Without the core's own description (the last one) the Xtensa assembly, setjmp and memcpy among it,
# is that of a core with no register windows.
KERNEL_CMAKE_OPTIONS = {"__IO_LONG_LONG": "ON", "__IO_POS_ARGS": "ON"}
KERNEL_CONFIG_LINES = """
/* DuneOS's kernel (tools/dbt/applibc.py) */
#define __STDIO_LOCKING
#define __FAST_BUFIO
#define BUFSIZ 128
#undef __INIT_FINI_FUNCS
#ifdef __XTENSA__
#define _XTENSA_HAVE_CONFIG_CORE_ISA_H
#endif
"""
PSRAM_FIX_FLAG = "-mfix-esp32-psram-cache-issue"
OVERLAY_DIR = "include"
# A neutral toolchain has no such layer: the kernel's own (ADR 090) goes in front of the vendored tree.
POSIX_LAYER = DUNEOS_ROOT / "kernel" / "duneos_posix" / "include"

# PicoLibc's CMake writes `#define __OBSOLETE_MATH_FLOAT ON`, which `#if` reads as 0 and which
# also stops ieeefp.h from defaulting it to 1 (meson leaves it undefined). The `*f` functions
# then come from the ARM-optimized-routines code, which computes in double: library calls on
# a cpu with F and no D. 1 selects the fdlibm single-precision code, FPU instructions only.
# PicoLibc also compiles with -frounding-math, which keeps a constant like `(float)0.333...`
# as a run-time __truncdfsf2 call; it is taken out of the generated build files too.
_OBSOLETE_FLOAT_ON = "#define __OBSOLETE_MATH_FLOAT ON"
_OBSOLETE_FLOAT_SINGLE = "#define __OBSOLETE_MATH_FLOAT 1"
_ROUNDING_MATH = " -frounding-math"
_BUILD_FILES = ("build.ninja", "flags.make")
FLOAT_ONLY_MATH_KEY = "math=fdlibm-float-norounding"

_VERSION = re.compile(r"project\(Picolibc\s+VERSION\s+([0-9.]+)")
_MACHINE_FLAG = re.compile(r"^-m")


class AppLibcError(RuntimeError):
    pass


@dataclass(frozen=True)
class Built:
    archive: Path
    include: Path
    posix: Path | None = None   # headers that go in front of `include`


_memo: dict = {}


def pinned_version(root: Path = PICOLIBC_DIR) -> str:
    cmake = root / "CMakeLists.txt"
    if not cmake.is_file():
        raise AppLibcError(
            f"{cmake} is missing: the PicoLibc submodule is not checked out. "
            "Run: git submodule update --init --recursive")
    m = _VERSION.search(cmake.read_text())
    if not m:
        raise AppLibcError(f"no project version found in {cmake}")
    return m.group(1)


def machine_flags(cflags: list) -> list:
    """The `-m...` flags of an app compile: what picks the ISA and ABI."""
    return [f for f in cflags if _MACHINE_FLAG.match(f)]


def float_only_math(flags: list) -> bool:
    """True for a cpu with single-precision hardware and no double (`-mabi=ilp32f`, an Arm
    `-sp-` FPU), where the double-based `*f` code would run as software double. Xtensa builds
    are left as they were."""
    return "-mabi=ilp32f" in flags or any(re.match(r"-mfpu=.*-sp-", f) for f in flags)


def cache_key(version: str, compiler_id: str, flags: list, kernel: bool = False) -> str:
    extra = [FLOAT_ONLY_MATH_KEY] if float_only_math(flags) else []
    if kernel:
        extra += [f"{k}={v}" for k, v in sorted(KERNEL_CMAKE_OPTIONS.items())] + [KERNEL_CONFIG_LINES]
    blob = "\n".join([version, compiler_id, *sorted(flags), *extra,
                      *(f"{k}={v}" for k, v in sorted(CMAKE_OPTIONS.items()))])
    return hashlib.sha256(blob.encode()).hexdigest()[:16]


def find_tool(name: str) -> str:
    found = shutil.which(name)
    if found:
        return found
    for cand in sorted((Path.home() / ".espressif" / "tools" / name)
                       .glob(f"*/bin/{name}"), reverse=True):
        return str(cand)
    raise AppLibcError(f"`{name}` not found: the app libc is built with CMake")


def _processor(cc: Path) -> str:
    return next((p for p in ("riscv", "arm") if cc.name.startswith(p)), "xtensa")


def toolchain_file(tc: dict, flags: list) -> str:
    cc = Path(str(tc["cc"]))
    opts = " ".join(flags)
    return "\n".join([
        "set(CMAKE_SYSTEM_NAME Generic)",
        f"set(CMAKE_SYSTEM_PROCESSOR {_processor(cc)})",
        f'set(CMAKE_C_COMPILER "{cc.as_posix()}")',
        f'set(CMAKE_ASM_COMPILER "{cc.as_posix()}")',
        f'set(CMAKE_AR "{Path(str(tc["ar"])).as_posix()}")',
        "set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)",
        f"set(TARGET_COMPILE_OPTIONS {opts})",
        "",
    ])


def compiler_version(cc: Path) -> str:
    out = subprocess.run([str(cc), "--version"], capture_output=True,
                         text=True, check=True).stdout
    return out.splitlines()[0].strip()


def _compiler_id(cc: Path) -> str:
    """The version line alone is the same for every Xtensa chip."""
    core = hashlib.sha256(isacheck.macros(cc).encode()).hexdigest()
    return f"{compiler_version(cc)} {core}"


def _run(cmd: list, log: Path):
    done = subprocess.run(cmd, capture_output=True, text=True)
    log.write_text((log.read_text() if log.exists() else "")
                   + f"$ {' '.join(cmd)}\n{done.stdout}{done.stderr}")
    if done.returncode != 0:
        raise AppLibcError(f"`{' '.join(cmd[:2])}` failed (log: {log})\n"
                           + "\n".join((done.stdout + done.stderr)
                                       .splitlines()[-12:]))


def _build(tc: dict, flags: list, out: Path, kernel: bool = False):
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    # The assembly string functions carry the ESP32's PSRAM fix, behind a macro of their own.
    defines = ["-DXTENSA_ESP32_PSRAM_CACHE_FIX=1"] if kernel and PSRAM_FIX_FLAG in flags else []
    (out / "toolchain.cmake").write_text(toolchain_file(tc, flags + defines))
    log = out / "build.log"
    cmake = find_tool("cmake")
    configure = [cmake, "-S", str(PICOLIBC_DIR), "-B", str(out / "b"),
                 f"-DCMAKE_TOOLCHAIN_FILE={out / 'toolchain.cmake'}"]
    options = {**CMAKE_OPTIONS, **(KERNEL_CMAKE_OPTIONS if kernel else {})}
    configure += [f"-D{k}={v}" for k, v in options.items()]
    try:
        configure += ["-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={find_tool('ninja')}"]
    except AppLibcError:
        pass
    print(f"  [applibc] building PicoLibc {pinned_version()} for "
          f"{'the kernel, ' if kernel else ''}{' '.join(flags) or 'defaults'} (cached in {out})",
          file=sys.stderr if kernel else sys.stdout, flush=True)
    _run(configure, log)
    if kernel:
        header = out / "b" / INCLUDE_SUBDIR / CONFIG_HEADER
        header.write_text(header.read_text() + KERNEL_CONFIG_LINES)
    if float_only_math(flags):
        select_float_only_math(out / "b")
    _run([cmake, "--build", str(out / "b"), "--parallel"], log)
    if why := isacheck.foreign(tc, out / "b" / ARCHIVE, flags):
        raise AppLibcError(f"{out / 'b' / ARCHIVE} is another core's: {why}")
    (out / STAMP).write_text("ok\n")


def select_float_only_math(build: Path):
    """Edit a configured PicoLibc build tree: the `*f` functions become the fdlibm float code."""
    header = build / INCLUDE_SUBDIR / CONFIG_HEADER
    text = header.read_text()
    if _OBSOLETE_FLOAT_ON not in text:
        raise AppLibcError(f"{header} has no `{_OBSOLETE_FLOAT_ON}`: PicoLibc changed how it "
                           "selects the float math code, update tools/dbt/applibc.py")
    header.write_text(text.replace(_OBSOLETE_FLOAT_ON, _OBSOLETE_FLOAT_SINGLE))
    edited = 0
    for path in (p for p in build.rglob("*") if p.name in _BUILD_FILES):
        body = path.read_text()
        if _ROUNDING_MATH in body:
            path.write_text(body.replace(_ROUNDING_MATH, ""))
            edited += 1
    if not edited:
        raise AppLibcError(f"no -frounding-math in the build files under {build}: PicoLibc "
                           "changed its compile options, update tools/dbt/applibc.py")


def ensure(tc: dict, cflags: list, kernel: bool = False) -> Built:
    """The app libc, or the kernel's, for these compiler flags: cached, built on first use."""
    flags = machine_flags(cflags)
    cc = Path(str(tc["cc"]))
    key = cache_key(pinned_version(), _compiler_id(cc), flags, kernel)
    if key in _memo:
        return _memo[key]
    out = CACHE_DIR / key
    if not (out / STAMP).is_file():
        _build(tc, flags, out, kernel)
    archive, upstream = out / "b" / ARCHIVE, out / "b" / INCLUDE_SUBDIR
    if not archive.is_file() or not upstream.is_dir():
        raise AppLibcError(f"{out} has no {ARCHIVE} / {INCLUDE_SUBDIR}")
    sdk = cc.parent.parent / "picolibc" / "include"
    if sdk.is_dir() and not (out / OVERLAY_DIR).is_dir():
        overlay_headers(sdk, upstream, out / OVERLAY_DIR)
    built = Built(archive, out / OVERLAY_DIR) if sdk.is_dir() else Built(archive, upstream, POSIX_LAYER)
    assert_tls_free(tc, built.archive)
    _memo[key] = built
    return built


def overlay_headers(sdk: Path, built: Path, dest: Path) -> list:
    """`built` copied to `dest`, then every header the SDK's tree has that
    differs from upstream's laid over it (except the configuration header).
    Returns the overlaid paths, relative."""
    if dest.exists():
        shutil.rmtree(dest)
    shutil.copytree(built, dest)
    laid = []
    for src in sorted(p for p in sdk.rglob("*") if p.is_file()):
        rel = src.relative_to(sdk)
        if rel == Path(CONFIG_HEADER):
            continue
        target = dest / rel
        if target.is_file() and target.read_bytes() == src.read_bytes():
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, target)
        laid.append(rel.as_posix())
    return laid


def include_flags(tc: dict, cflags: list) -> list:
    """The header flag of an app compile: the vendored tree with the SDK's
    POSIX layer laid over it."""
    built = ensure(tc, cflags)
    return [f"-isystem{d}" for d in (built.posix, built.include) if d]


def tls_members(readelf_text: str) -> set:
    from .purelibc import parse_tls_members
    return parse_tls_members(readelf_text)


def assert_tls_free(tc: dict, archive: Path):
    """AC2 build-time assertion: no member of the archive carries TLS."""
    out = subprocess.run([str(tc["readelf"]), "-S", "-W", str(archive)],
                         capture_output=True, text=True, check=True).stdout
    bad = tls_members(out)
    if bad:
        raise AppLibcError(f"{archive} carries TLS in {sorted(bad)}: the app "
                           "libc must be built without thread-local storage")
    nm = subprocess.run([str(tc["nm"]), "-g", str(archive)],
                        capture_output=True, text=True, check=True).stdout
    if not errno_through_function(nm):
        raise AppLibcError(f"{archive} does not reach errno through "
                           f"{APP_ERRNO_FUNCTION}")


def errno_through_function(nm_text: str) -> bool:
    """AC2: `U __errno` is there, and no member defines or needs a plain
    `errno` object."""
    refs = {line.split()[-1] for line in nm_text.splitlines()
            if line.strip().startswith("U ")}
    defined = {line.split()[-1] for line in nm_text.splitlines()
               if re.match(r"^[0-9a-fA-F]{8}\s+[A-Za-z]\s+errno$", line.strip())}
    return APP_ERRNO_FUNCTION in refs and "errno" not in refs and not defined


def main(argv=None) -> int:
    """`python -m dbt.applibc CC FLAG...`: the kernel's libc for the CMake build of an ESP-IDF
    image. Prints the archive, the include directory and PicoLibc's sources, a line each."""
    ap = argparse.ArgumentParser(prog="dbt.applibc")
    ap.add_argument("cc", type=Path)
    ap.add_argument("flags", nargs=argparse.REMAINDER)
    args = ap.parse_args(argv)
    if not args.cc.name.removesuffix(".exe").endswith("gcc"):
        ap.error(f"{args.cc} is not a gcc")
    tool = lambda name: args.cc.with_name(re.sub(r"gcc(?=(\.exe)?$)", name, args.cc.name))  # noqa: E731
    tc = {"cc": args.cc, **{name: tool(name) for name in ("ar", "nm", "readelf")}}
    try:
        built = ensure(tc, args.flags, kernel=True)
    except AppLibcError as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1
    print(built.archive.as_posix(), built.include.as_posix(), PICOLIBC_DIR.as_posix(), sep="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
