"""ESP-IDF toolchain plugin for dbt.

Handles:
  sdk=esp-idf, arch=xtensa-esp32s3  (ESP32-S3, ESP32-S2)
  sdk=esp-idf, arch=xtensa-esp32    (plain ESP32 — integrated RMII Ethernet MAC)
  sdk=esp-idf, arch=riscv32          (ESP32-C2/C3/C5/C6/H2/P4)
"""

SDK      = "esp-idf"
SDK_SLUG = "esp_idf"      # directory and module name: platform/esp_idf/, toolchain/esp_idf.py
ARCH     = ["xtensa-esp32s3", "xtensa-esp32s2", "xtensa-esp32", "riscv32"]
TOOLCHAIN_MARKER = ".duneos_idf"   # the user-saved toolchain root, gitignored (ADR 065)

import atexit
import json
import os
import platform
import shutil
import signal
import subprocess
import sys
from pathlib import Path

from ..constants import (
    DUNEOS_ROOT, CFLAGS_COMMON, CFLAGS_XTENSA, CFLAGS_RISCV, LDFLAGS,
    RISCV_CPUS, RISCV_MARCH, riscv_float_abi,
)
from . import _esp_idf_env as _env


# ---------------------------------------------------------------------------
# Toolchain root
# ---------------------------------------------------------------------------

def version() -> str:
    """The SDK version this plugin builds with, as a label for prompts."""
    return "v6.1.x"


def find_toolchain_root() -> Path | None:
    """Locate the ESP-IDF v6.1.x installation root: the marker file, IDF_PATH,
    then the known install locations."""
    return _env.find_idf_root()


def stale_build_problem(build_dir: Path, sdkconfig: Path | None = None) -> str:
    """The refusal for a build directory configured by another ESP-IDF, or ""."""
    root = find_toolchain_root()
    return _env.stale_build_problem(build_dir, root, sdkconfig) if root else ""


def explain_missing() -> str:
    """Why no install was found: the trees of another version that were seen."""
    return _env.explain_missing()


def write_toolchain_path_marker(root: Path) -> None:
    """Save the toolchain root where find_toolchain_root looks first."""
    _env.write_marker(root)


def build_env() -> dict:
    """The environment SDK tools run in: the activated install, Kconfig policy applied."""
    root = find_toolchain_root()
    return _env.build_idf_env(root) if root else _env.with_kconfig_policy(None)


def setup_wizard(console=None) -> bool:
    """The toolchain step of `dbt setup`; True when an install was found."""
    return _env.run_wizard(console)


def setup_cmake() -> Path:
    """The file the root CMakeLists.txt includes for boards of this SDK."""
    return DUNEOS_ROOT / "platform" / SDK_SLUG / "setup.cmake"


# ---------------------------------------------------------------------------
# Compiler discovery
# ---------------------------------------------------------------------------

def find_compiler(arch: str, cpu: str) -> dict[str, Path]:
    """Locate the cross-compiler; return {cc, ld, objcopy, readelf, nm}."""
    is_win = platform.system() == "Windows"
    exe    = ".exe" if is_win else ""

    if arch == "riscv32" or cpu in RISCV_CPUS:
        prefixes = ["riscv32-esp-elf-", "riscv32-unknown-elf-"]
        family = "riscv32-esp-elf"   # the directory the IDF tools installer unpacks it into
    else:
        prefixes = [f"xtensa-{cpu}-elf-", "xtensa-esp-elf-"]
        family = "xtensa-esp-elf"

    tool_names = ["gcc", "ld", "objcopy", "readelf", "nm", "ar"]
    keys       = ["cc",  "ld", "objcopy", "readelf", "nm", "ar"]

    def make_result(bin_dir: Path, prefix: str) -> dict[str, Path]:
        return {k: bin_dir / (prefix + t + exe) for k, t in zip(keys, tool_names)}

    def try_bin_dir(bin_dir: Path, prefix: str) -> dict[str, Path] | None:
        if (bin_dir / (prefix + "gcc" + exe)).exists():
            return make_result(bin_dir, prefix)
        return None

    # 1. PATH
    for prefix in prefixes:
        found = shutil.which(prefix + "gcc")
        if found:
            return make_result(Path(found).parent, prefix)

    # 2. Derive from IDF_PATH env var
    idf_path = os.environ.get("IDF_PATH")
    if idf_path:
        tools_root = Path(idf_path).parent.parent.parent / "tools" / family
        if not tools_root.exists():
            tools_root = Path(idf_path).parent / "tools" / family
        for version_dir in sorted(tools_root.glob("*"), reverse=True):
            bin_dir = version_dir / family / "bin"
            for prefix in prefixes:
                result = try_bin_dir(bin_dir, prefix)
                if result:
                    return result

    # 3. Common install locations
    if is_win:
        candidates = [
            Path("C:/Espressif/tools") / family,
            Path(os.environ.get("USERPROFILE", "C:/Users")) / ".espressif" / "tools" / family,
        ]
    else:
        candidates = [
            Path.home() / ".espressif" / "tools" / family,
            Path("/opt/espressif/tools") / family,
        ]

    # The selected ESP-IDF's own tools first: another version's compiler may sit in ~/.espressif.
    candidates.insert(0, _espressif_roots()[0] / "tools" / family)

    for base in candidates:
        if not base.exists():
            continue
        for version_dir in sorted(base.glob("*"), reverse=True):
            bin_dir = version_dir / family / "bin"
            for prefix in prefixes:
                result = try_bin_dir(bin_dir, prefix)
                if result:
                    print(f"  [toolchain] {bin_dir} (prefix: {prefix})")
                    return result

    sys.exit(
        f"ERROR: {arch.upper()} cross-compiler not found.\n"
        f"Tried prefixes: {prefixes}\n"
        "Options:\n"
        "  1. Add the toolchain bin directory to PATH\n"
        "  2. Set IDF_PATH to your ESP-IDF installation\n"
        "  3. Install ESP-IDF (https://docs.espressif.com/)"
    )


# ---------------------------------------------------------------------------
# Compile / link flags
# ---------------------------------------------------------------------------

# Before revision 3 the ESP32 can lose a PSRAM write when an interrupt lands on it. The kernel gets
# the same flags from CONFIG_SPIRAM_CACHE_WORKAROUND.
CFLAGS_ESP32_PSRAM = ["-mfix-esp32-psram-cache-issue", "-mfix-esp32-psram-cache-strategy=memw"]


def cflags(board_cfg: dict, tc: dict | None = None) -> list[str]:
    """Return compile flags for the given board configuration."""
    b    = board_cfg.get("board", {})
    arch = b.get("arch", "xtensa-esp32s3")
    cpu  = b.get("cpu", "esp32s3")

    flags = CFLAGS_COMMON + (
        CFLAGS_RISCV + [f"-mabi={riscv_float_abi(cpu)}", f"-march={RISCV_MARCH[cpu]}"]
        if arch == "riscv32"
        else CFLAGS_XTENSA
    )
    if cpu == "esp32" and int(b.get("psram_size_mb", 0) or 0) > 0:
        flags = flags + CFLAGS_ESP32_PSRAM
    if tc:
        from .. import applibc
        flags = applibc.include_flags(tc, flags) + flags

    return flags


APP_GC_SCRIPT = Path(__file__).with_name("app_gc_xtensa.ld")
GC_SECTIONS_FLAG = "-Wl,--gc-sections"


def ldflags(board_cfg: dict) -> list[str]:
    """Return linker flags for app builds (ET_REL output).

    Xtensa apps are garbage-collected from `app_main` and merged by
    `app_gc_xtensa.ld`; RISC-V keeps the plain `ld -r` link (not measured, and
    the script has no .sdata/.sbss/.srodata).
    """
    arch = board_cfg.get("board", {}).get("arch", "xtensa-esp32s3")
    if arch == "riscv32":
        return LDFLAGS
    return LDFLAGS + [GC_SECTIONS_FLAG, "-Wl,--require-defined=app_main",
                      f"-Wl,-T,{APP_GC_SCRIPT}"]


def linker_script(board_dir: Path) -> Path | None:
    """App builds use -r (ET_REL) — no linker script needed."""
    return None


# ---------------------------------------------------------------------------
# Kernel build / flash / monitor
# ---------------------------------------------------------------------------

def _bat_arg(a: str) -> str:
    """Quote one argument for a generated cmd.exe .bat line.

    Without this, paths with spaces (e.g. C:\\Program Files\\...) split into
    multiple args and cmd.exe metacharacters are interpreted unexpectedly.
    """
    if a and not any(c in a for c in ' \t"&|<>^()%!'):
        return a
    return '"' + a.replace('"', '""') + '"'


def _active_idf_target() -> str:
    """Read the active board's idf_target.txt (e.g. 'esp32s3'), or '' if unknown."""
    board_file = DUNEOS_ROOT / ".duneos_board"
    if not board_file.exists():
        return ""
    board = board_file.read_text().strip()
    tgt = DUNEOS_ROOT / "boards" / board / "idf_target.txt"
    return tgt.read_text().strip() if tgt.exists() else ""


def _espressif_roots() -> list[Path]:
    """Candidate IDF tools trees, most specific first.

    `idf_tools.py` installs under <root>/tools/<tool>/<version>/…; the layout
    is the same on every platform, only the root moves.
    """
    roots: list[Path] = []
    env = os.environ.get("IDF_TOOLS_PATH")
    if env:
        roots.append(Path(env))
    else:
        roots.append(_env.idf_tools_path(find_toolchain_root()))
    if platform.system() == "Windows":
        roots.append(Path(os.environ.get("USERPROFILE", "C:/Users")) / ".espressif")
        roots.append(Path("C:/Espressif"))
    else:
        roots.append(Path.home() / ".espressif")
        roots.append(Path("/opt/espressif"))
    return roots


def _bat_kconfig_policy() -> str:
    return (f'if not defined {_env.KCONFIG_POLICY_VAR} '
            f'set "{_env.KCONFIG_POLICY_VAR}={_env.KCONFIG_POLICY}"\r\n')


def _run_idf(idf_root: Path, idf_args: list[str], stream=None) -> int:
    """Invoke idf.py with the given arguments from the DuneOS repo root.

    `stream(cmd, cwd=, env=)`, when given, runs the child instead of subprocess.run so
    a caller that owns the screen (the TUI) can show its output; it returns the exit code.
    """
    build_idf_env, idf_python, with_kconfig_policy = (
        _env.build_idf_env, _env.idf_python, _env.with_kconfig_policy)
    is_win = platform.system() == "Windows"
    # Pin IDF_TARGET to the active board's chip so a stale env var left over
    # from a different board (e.g. IDF_TARGET=esp32 after working on an ESP32
    # board, then switching to an esp32s3 board) can't conflict with the
    # board's generated sdkconfig and abort idf.py.
    target = _active_idf_target()
    if is_win:
        import tempfile
        export   = idf_root / "export.bat"
        args_str = " ".join(_bat_arg(a) for a in idf_args)
        # list2cmdline escapes inner quotes with \" which cmd.exe does not
        # understand. Write a temp .bat instead.
        # export.bat changes cwd to IDF_PATH — cd /d back to DUNEOS_ROOT before
        # calling idf.py, otherwise CMake looks for CMakeLists.txt in the wrong dir.
        bat = (
            f'@call "{export}"\r\n'
            + (f'set "IDF_TARGET={target}"\r\n' if target else 'set "IDF_TARGET="\r\n')
            + _bat_kconfig_policy()
            + f'cd /d "{DUNEOS_ROOT}"\r\n'
            f'idf.py {args_str}\r\n'
            f'exit /b %ERRORLEVEL%\r\n'
        )
        fd, bat_path = tempfile.mkstemp(suffix='.bat')
        try:
            # newline='' so the explicit \r\n in `bat` isn't re-translated to
            # \r\r\n by Windows text-mode newline handling.
            with os.fdopen(fd, 'w', newline='') as f:
                f.write(bat)
            if stream:
                return stream(['cmd', '/c', bat_path], cwd=DUNEOS_ROOT, env=None)
            result = subprocess.run(['cmd', '/c', bat_path])
        finally:
            try:
                os.unlink(bat_path)
            except OSError:
                pass
    else:
        env    = build_idf_env(idf_root)
        if target and env is not None:
            env["IDF_TARGET"] = target
        python = idf_python(idf_root)
        idf_py = idf_root / "tools" / "idf.py"
        if python and idf_py.exists():
            cmd = [str(python), str(idf_py)] + idf_args
        else:
            import shlex
            args_str = " ".join(shlex.quote(a) for a in idf_args)
            cmd      = ["bash", "-c",
                        f'source "{idf_root / "export.sh"}" && idf.py {args_str}']
            env      = with_kconfig_policy(None)
        if stream:
            return stream(cmd, cwd=DUNEOS_ROOT, env=env)
        result = subprocess.run(cmd, cwd=DUNEOS_ROOT, env=env)

    return result.returncode


def _sdkconfig_args(sdkconfig: Path | None) -> list[str]:
    """CMake override pinning the sdkconfig file.

    Without it every build directory shares ${CMAKE_SOURCE_DIR}/sdkconfig, so
    two boards built side by side overwrite each other's cached Kconfig.
    """
    return ["-D", f"SDKCONFIG={sdkconfig}"] if sdkconfig else []


def build_kernel(board_dir: Path, build_dir: Path, port: str | None,
                 sdkconfig: Path | None = None, stream=None) -> int:
    """Build the DuneOS kernel via idf.py. Returns the exit code."""
    idf_root = find_toolchain_root()
    if not idf_root:
        sys.exit("ERROR: ESP-IDF not found. Run 'dbt setup'.")
    stale = _env.stale_build_problem(build_dir, idf_root, sdkconfig)
    if stale:
        sys.exit(f"ERROR: {stale}")
    return _run_idf(idf_root,
                    ["-B", str(build_dir)] + _sdkconfig_args(sdkconfig) + ["build"],
                    stream=stream)


def _build_target_args(build_dir: Path | None, sdkconfig: Path | None) -> list[str]:
    return (["-B", str(build_dir)] if build_dir else []) + _sdkconfig_args(sdkconfig)


def flash_kernel(build_dir: Path, port: str, baud: int,
                 reset: list[str], sdkconfig: Path | None = None, stream=None) -> int:
    """Flash the DuneOS kernel; `reset` non-empty means esptool, else idf.py."""
    if reset:
        return _flash_kernel_esptool(build_dir, port, baud, reset, stream)
    idf_root = find_toolchain_root()
    if not idf_root:
        sys.exit("ERROR: ESP-IDF not found. Run 'dbt setup'.")
    return _run_idf(idf_root, flash_args(build_dir, port, sdkconfig), stream=stream)


def flash_args(build_dir: Path, port: str, sdkconfig: Path | None = None) -> list[str]:
    """The idf.py arguments of a kernel flash. `--all` turns off ESP-IDF's fast
    reflash, which writes only what differs from the last flashed build of this
    directory: one build directory flashed to several boards would skip regions."""
    return (_build_target_args(build_dir, sdkconfig)
            + ["-p", port, "flash", "--all"])


# What the root CMakeLists.txt leaves in a build directory: the board it was configured for.
BOARD_STAMP = "duneos_last_board.stamp"


def built_image_problem(build_dir: Path, board: str) -> str:
    """Why --flash-only has nothing to flash for `board`, or ""."""
    build = "build it first: `dbt flash kernel --build-only`"
    args = build_dir / "flash_args"
    files = [ln.split()[1] for ln in args.read_text().splitlines() if ln.startswith("0x")] if args.exists() else []
    missing = [f for f in files or ["flash_args"] if not (build_dir / f).exists()]
    if missing:
        return f"no built kernel in {build_dir} ({missing[0]} is missing); {build}."
    stamp = build_dir / BOARD_STAMP
    built_for = stamp.read_text().strip() if stamp.exists() else ""
    if built_for != board:
        return (f"the kernel in {build_dir} was built for {built_for or 'a board it does not name'}, "
                f"not for {board}; {build}.")
    return ""


def built_image_resets(build_dir: Path) -> list[str]:
    """The resets idf.py would give esptool for this build, where the port asks for none."""
    path = build_dir / "flasher_args.json"
    extra = json.loads(path.read_text()).get("extra_esptool_args", {}) if path.exists() else {}
    return ["--before", extra.get("before", "default-reset"), "--after", extra.get("after", "hard-reset")]


def _flash_kernel_esptool(build_dir: Path, port: str, baud: int,
                          reset: list[str], stream=None) -> int:
    """esptool on the build's own `flash_args`, with `reset` as its reset flags.

    idf.py takes its reset flags from the sdkconfig and puts any extra argument
    after the `write-flash` subcommand, where esptool no longer accepts global
    options — so a port that needs other reset flags bypasses it, and so does
    `--flash-only`, because idf.py builds before it flashes.
    """
    esptool = _find_esptool()
    if not esptool:
        sys.exit("ERROR: esptool not found — `pip install esptool` or set DUNEOS_ESPTOOL.")
    if not (build_dir / "flash_args").exists():
        sys.exit(f"ERROR: {build_dir / 'flash_args'} missing — build this board's "
                 "kernel first: `dbt flash kernel --build-only`.")
    fa = build_dir / "flasher_args.json"
    chip = (json.loads(fa.read_text()).get("extra_esptool_args", {}).get("chip")
            if fa.exists() else None) or _active_idf_target()
    cmd = [esptool, *(["--chip", chip] if chip else []),
           "--port", port, "--baud", str(baud), *reset,
           "write_flash", "@flash_args"]
    print("  " + " ".join(cmd))
    if stream:
        return stream(cmd, cwd=build_dir, env=None)
    return subprocess.run(cmd, cwd=build_dir).returncode


RAM_IMAGE_CPUS = ("esp32s3",)


def build_ram_image(build_dir: Path, image: str, stream=None) -> int:
    """Build a test image that lives in SRAM only (_esp_image.IMAGES). Returns the exit code."""
    from . import _esp_image
    if image not in _esp_image.IMAGES:
        print(f"ERROR: no test image {image!r} (one of {', '.join(_esp_image.IMAGES)}).", file=sys.stderr)
        return 1
    idf_root = find_toolchain_root()
    if not idf_root:
        sys.exit("ERROR: ESP-IDF not found. Run 'dbt setup'.")
    try:
        return _esp_image.build(idf_root, build_dir, find_compiler("xtensa-esp32s3", "esp32s3"), image, stream=stream)
    except _esp_image.ImageError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


def load_ram_image(build_dir: Path, port: str, baud: int, reset: list[str]) -> int:
    """Load a built test image in SRAM through the boot ROM and start it. Nothing is written to flash."""
    esptool = _find_esptool()
    if not esptool:
        sys.exit("ERROR: esptool not found — `pip install esptool` or set DUNEOS_ESPTOOL.")
    image = build_dir / "image.bin"
    if not image.exists():
        print(f"ERROR: {image} is missing: build first.", file=sys.stderr)
        return 1
    cmd = [esptool, "--chip", "esp32s3", "--port", port, "--baud", str(baud), "--no-stub", *reset,
           "load-ram", str(image)]
    print("  " + " ".join(cmd))
    rc = subprocess.run(cmd).returncode
    if rc != 0:
        print("  The image was not started and flash was not touched. If esptool does not know `load-ram`, it is "
              "older than the version in tools/constraints.txt.", file=sys.stderr)
    return rc


def _find_esptool() -> str | None:
    """Locate esptool via DUNEOS_ESPTOOL, the current venv, or PATH."""
    override = os.environ.get("DUNEOS_ESPTOOL")
    if override:
        return override
    # When running inside the dbt venv, esptool lives next to the Python binary.
    bin_dir = Path(sys.executable).parent
    for name in ("esptool.exe", "esptool.py", "esptool"):
        candidate = bin_dir / name
        if candidate.exists():
            return str(candidate)
    for name in ("esptool.py", "esptool"):
        found = shutil.which(name)
        if found:
            return found
    return None


def _write_flash_cmd(esptool: str, port: str, baud: int, offset: int,
                     image: Path, reset: list[str]) -> list[str]:
    return [esptool, "--port", port, "--baud", str(baud), *reset,
            "write_flash", hex(offset), str(image)]


def flash_partition(image: Path, offset: int, partition: str, port: str,
                    baud: int, reset: list[str]) -> int:
    """Write `image` to flash at `offset`; `partition` names it for the messages.

    `reset` is the resolved port's reset flags (serial_ports). Returns the exit code,
    non-zero with the cause printed when the tool is missing.
    """
    esptool = _find_esptool()
    if not esptool:
        print(f"Image ready at {image}")
        print("ERROR: esptool not found in PATH.")
        print("  Set DUNEOS_ESPTOOL=/path/to/esptool.py  or install it:")
        print("  pip install esptool")
        return 127
    cmd = _write_flash_cmd(esptool, port, baud, offset, image, reset)
    print(f"Flashing {partition} @ {hex(offset)} via {port}…")
    print("  " + " ".join(cmd))
    return subprocess.run(cmd).returncode


def recover_rom_download(port: str, baud: int, reset: list[str]) -> int:
    """One read-only esptool call on a ROM download port after a failed write.

    The same `reset` flags as the write (`--before no-reset`: a default reset is
    refused with Errno 71 there). When the loader answers, `--after watchdog-reset`
    takes the chip out of download mode. Returns esptool's exit code, 127 when
    esptool is missing."""
    esptool = _find_esptool()
    if not esptool:
        print("  esptool not found: `pip install esptool` or set DUNEOS_ESPTOOL.")
        return 127
    cmd = [esptool, "--port", port, "--baud", str(baud), *reset, "chip_id"]
    try:
        done = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as exc:
        print(f"  Recovery attempt: {type(exc).__name__}: {exc}")
        return 1
    if done.returncode != 0:
        tail = ((done.stdout or "") + (done.stderr or "")).strip().splitlines()[-8:]
        print(f"  Recovery attempt (esptool chip_id) exited {done.returncode}:")
        for line in tail:
            print(f"    {line}")
    return done.returncode


# esp_app_desc_t: magic word, then secure_version, reserv1[2], version[32],
# project_name[32]. It sits at offset 0x20 of an app image, right after the
# 24-byte image header plus the 8-byte segment header.
_APP_DESC_OFFSET = 0x20
_APP_DESC_MAGIC  = b"\x32\x54\xcd\xab"


def _app_version_from_bytes(blob: bytes) -> str | None:
    """Pull the version string out of an esp_app_desc_t at the start of blob."""
    if len(blob) < 0x30 or blob[:4] != _APP_DESC_MAGIC:
        return None
    raw = blob[0x10:0x30]
    return raw.split(b"\x00", 1)[0].decode("utf-8", "replace") or None


def image_kernel_version(image: Path) -> str | None:
    """The version recorded in a built kernel image, or None."""
    if not image.exists():
        return None
    data = image.read_bytes()
    return _app_version_from_bytes(data[_APP_DESC_OFFSET:_APP_DESC_OFFSET + 0x40])


def read_kernel_version(port: str, baud: int, app_offset: int,
                        reset: list[str]) -> str | None:
    """The version of the kernel currently on the device, read from flash at the
    app partition `app_offset`; None (one info line) when it cannot be read."""
    esptool = _find_esptool()
    if not esptool:
        return None
    import tempfile
    with tempfile.TemporaryDirectory() as td:
        dump = Path(td) / "appdesc.bin"
        cmd = [esptool, "--port", port, "--baud", str(baud), *reset,
               "read_flash", hex(app_offset + _APP_DESC_OFFSET), "0x40", str(dump)]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        except (OSError, subprocess.TimeoutExpired):
            print("  [info] kernel version on the device could not be read; "
                  "flashing anyway")
            return None
        if r.returncode != 0 or not dump.exists():
            print("  [info] kernel version on the device could not be read "
                  f"(esptool exit {r.returncode}); flashing anyway")
            return None
        return _app_version_from_bytes(dump.read_bytes())


# Every idf.py started here, until it is reaped. A `finally:` in the caller
# covers the normal path, but not Ctrl-C and not a SIGTERM — and a survivor is
# not a harmless orphan: qemu-system-xtensa spins a CPU core at 100% and keeps
# holding whatever TCP port it was given, which is enough to make the *next*
# run fail with a firmware-looking verdict.
_LIVE_IDF_PROCS: set = set()
_CLEANUP_HOOKED = False


def _reap_live_idf_procs() -> None:
    for proc in list(_LIVE_IDF_PROCS):
        _kill_idf(proc)


def _hook_process_cleanup() -> None:
    """Arrange for orphaned emulators to be killed on exit and on a signal.

    SIGKILL of dbt itself remains unrecoverable — nothing in the process can
    run then. That is the one leak this cannot close.
    """
    global _CLEANUP_HOOKED
    if _CLEANUP_HOOKED:
        return
    _CLEANUP_HOOKED = True
    atexit.register(_reap_live_idf_procs)
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            previous = signal.getsignal(sig)
        except (ValueError, OSError):
            continue

        def handler(signum, frame, _previous=previous):
            _reap_live_idf_procs()
            if callable(_previous):
                _previous(signum, frame)
            else:
                raise SystemExit(128 + signum)

        try:
            signal.signal(sig, handler)
        except (ValueError, OSError):
            # Not the main thread, or the signal does not exist here.
            pass


def _popen_idf(idf_root: Path, idf_args: list[str], extra_path: Path | None = None):
    """Start idf.py with stdout+stderr on a pipe, in its own process group.

    The group matters: killing idf.py alone would leave the QEMU child running
    and holding the serial socket.

    `extra_path` is prepended to the child's PATH. `qemu-xtensa` is an
    `on_request` IDF tool: `export.sh` does not put it on PATH, so idf.py's
    own `qemu` action would not find it either — passing the directory here is
    what makes the emulator usable without the caller editing their PATH.
    """
    build_idf_env, idf_python, with_kconfig_policy = (
        _env.build_idf_env, _env.idf_python, _env.with_kconfig_policy)
    is_win = platform.system() == "Windows"
    target = _active_idf_target()
    _hook_process_cleanup()

    def _track(proc):
        _LIVE_IDF_PROCS.add(proc)
        return proc

    if is_win:
        import tempfile
        export   = idf_root / "export.bat"
        args_str = " ".join(_bat_arg(a) for a in idf_args)
        bat = (
            f'@call "{export}"\r\n'
            + (f'set "IDF_TARGET={target}"\r\n' if target else 'set "IDF_TARGET="\r\n')
            + (f'set "PATH={extra_path};%PATH%"\r\n' if extra_path else '')
            + _bat_kconfig_policy()
            + f'cd /d "{DUNEOS_ROOT}"\r\n'
            f'idf.py {args_str}\r\n'
            f'exit /b %ERRORLEVEL%\r\n'
        )
        fd, bat_path = tempfile.mkstemp(suffix='.bat')
        with os.fdopen(fd, 'w', newline='') as f:
            f.write(bat)
        proc = subprocess.Popen(
            ['cmd', '/c', bat_path],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            stdin=subprocess.PIPE,
            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP,
        )
        proc._duneos_bat = bat_path  # cleaned up by _kill_idf
        return _track(proc)

    env    = build_idf_env(idf_root)
    if target and env is not None:
        env["IDF_TARGET"] = target
    if extra_path and env is not None:
        env["PATH"] = f"{extra_path}{os.pathsep}{env.get('PATH', '')}"
    python = idf_python(idf_root)
    idf_py = idf_root / "tools" / "idf.py"
    if python and idf_py.exists():
        cmd = [str(python), str(idf_py)] + idf_args
    else:
        import shlex
        args_str = " ".join(shlex.quote(a) for a in idf_args)
        prefix   = (f'export PATH={shlex.quote(str(extra_path))}:"$PATH"; '
                    if extra_path else "")
        cmd = ["bash", "-c",
               f'source "{idf_root / "export.sh"}" && {prefix}idf.py {args_str}']
        env = with_kconfig_policy(None)
    return _track(subprocess.Popen(
        cmd, cwd=DUNEOS_ROOT, env=env,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        stdin=subprocess.PIPE,
        start_new_session=True,
    ))


def _kill_idf(proc) -> None:
    """Terminate idf.py and every process it spawned (QEMU included)."""
    _LIVE_IDF_PROCS.discard(proc)
    if proc.poll() is None:
        if platform.system() == "Windows":
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        else:
            import signal
            try:
                os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
            except (ProcessLookupError, PermissionError):
                proc.kill()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        pass
    bat = getattr(proc, "_duneos_bat", None)
    if bat:
        try:
            os.unlink(bat)
        except OSError:
            pass


QEMU_PROGRAM      = "qemu-system-xtensa"
QEMU_TOOL         = "qemu-xtensa"
QEMU_TOOL_VERSION = "esp_develop_9.2.2_20260417"


def qemu_platform_supported() -> bool:
    """False on Windows: Espressif ships no qemu-xtensa build dbt can drive.

    Reported as a configuration error rather than a fruitless PATH hunt —
    "not supported here" and "installed but not found" call for different
    reactions from whoever reads the failure.
    """
    return platform.system() != "Windows"


def find_qemu() -> Path | None:
    """Locate qemu-system-xtensa: DUNEOS_QEMU, then the IDF tools tree, then PATH.

    `qemu-xtensa` is an `on_request` tool in ESP-IDF's tools.json: installing
    it does NOT put it on PATH, because `export.sh` only exports tools marked
    for the current target. Looking only at PATH is why `dbt qemu` used to
    tell people to run the very install command they had just run.

    In a tools tree only the pinned version counts: a PC that also holds an older
    ESP-IDF has that one's QEMU too, and the bench must not run on it unnoticed.
    """
    override = os.environ.get("DUNEOS_QEMU")
    if override and Path(override).exists():
        return Path(override)

    exe = ".exe" if platform.system() == "Windows" else ""
    for root in _espressif_roots():
        candidate = (root / "tools" / QEMU_TOOL / QEMU_TOOL_VERSION
                     / "qemu" / "bin" / (QEMU_PROGRAM + exe))
        if candidate.exists():
            return candidate

    found = shutil.which(QEMU_PROGRAM)
    return Path(found) if found else None


def qemu_available() -> bool:
    """True when the emulator binary can be resolved.

    Exposed so the caller can bail out before the expensive build steps
    instead of discovering the missing tool at launch time.
    """
    return find_qemu() is not None


def install_qemu() -> bool:
    """Install qemu-xtensa through idf_tools.py. Needs no root.

    Returns True when the binary is resolvable afterwards.
    """
    idf_python = _env.idf_python

    idf_root = find_toolchain_root()
    if not idf_root:
        return False
    tools_py = idf_root / "tools" / "idf_tools.py"
    if not tools_py.exists():
        return False
    python = idf_python(idf_root) or Path(sys.executable)

    env = dict(os.environ)
    env.setdefault("IDF_PATH", str(idf_root))
    env.setdefault("IDF_TOOLS_PATH", str(_env.idf_tools_path(idf_root)))
    print(f"  installing {QEMU_TOOL} (expected {QEMU_TOOL_VERSION}) — "
          f"this downloads ~30 MB, please wait…", flush=True)
    rc = subprocess.run([str(python), str(tools_py), "install", QEMU_TOOL],
                        env=env).returncode
    if rc != 0:
        return False
    return find_qemu() is not None


# QEMU never needs to talk to a network for this bench, and the open_eth NIC
# idf.py adds by default is what drags in libslirp — a distribution package the
# user would otherwise have to install by hand. `qemu_ext.py` only adds the NIC
# when '-nic' is absent from the extra args, so passing it here suppresses it.
QEMU_EXTRA_ARGS_BASE = "-nic none"


def qemu_psram_args(psram_mb: int) -> str:
    """QEMU arguments that make the machine model the board's declared PSRAM.

    `idf.py qemu` hardcodes `-M esp32s3 -m 32M` for every ESP32-S3, and on that
    machine `-m` sizes the emulated `ssi_psram` device. ESP-IDF v6.1.1 has no
    say in the matter: `CONFIG_SPIRAM_TYPE_*` is a vestigial Kconfig choice
    that no source in `components/esp_psram` reads, so the driver always
    auto-detects and maps whatever the model reports. Mapping 32 MiB fills the
    ESP32-S3's 32 MiB external-memory data vaddr window and leaves the flash
    mmap of the partition table with nothing (SPEC-leg-30).

    The size therefore has to reach the emulator, and it comes from the board's
    own `psram_size_mb` so the bench boots the board as declared rather than as
    the emulator happens to default. Repeated `-m` merges in QEMU with the last
    occurrence winning, and idf.py appends `--qemu-extra-args` after its own
    arguments, so this overrides the hardcoded 32M.

    A board declaring no PSRAM is left alone: its firmware has CONFIG_SPIRAM=n
    and never touches the device, and `-m 0` is not a size QEMU accepts.
    """
    return f" -m {int(psram_mb)}M" if int(psram_mb) > 0 else ""


def run_qemu(build_dir: Path, flash_image: Path | None, timeout_s: float,
             consume, sdkconfig: Path | None = None,
             gdb_port: int | None = None,
             before_kill=None, psram_mb: int = 0) -> tuple[str, int | None]:
    """Boot the built firmware under QEMU, non-interactively.

    `consume(chunk)` is called with every piece of serial output ("" when the
    stream is idle) and returns a stop reason, or None to keep going.

    `gdb_port` opens QEMU's GDB server on that TCP port without halting the
    machine, so the caller can inspect a wedged system post-mortem.

    Returns (status, returncode). `status` is one of "complete", "panic",
    "eof", "timeout" (from the consumer / the deadline), "unavailable" when
    the emulator is not installed, or "no-sdk" when ESP-IDF itself is missing.
    `returncode` is None whenever the verdict was reached with QEMU still
    alive — the normal case — and must not be reported as a process exit code.
    """
    from ..qemu import chunk_reader, run_loop

    idf_root = find_toolchain_root()
    if not idf_root:
        return "no-sdk", None
    qemu_bin = find_qemu()
    if not qemu_bin:
        return "unavailable", None

    extra = QEMU_EXTRA_ARGS_BASE + qemu_psram_args(psram_mb)
    if gdb_port:
        extra += f" -gdb tcp::{gdb_port}"

    idf_args = ["-B", str(build_dir)] + _sdkconfig_args(sdkconfig) + [
        "qemu", "--qemu-extra-args", extra,
    ]
    if flash_image:
        idf_args += ["--flash-file", str(flash_image)]

    proc   = _popen_idf(idf_root, idf_args, extra_path=qemu_bin.parent)
    status = "eof"
    try:
        status = run_loop(chunk_reader(proc.stdout), consume, timeout_s)
    finally:
        rc = proc.poll()
        # The machine is still alive here when the verdict was reached before
        # QEMU exited: that is the only moment a post-mortem over the GDB port
        # is possible, so the caller gets its shot before the kill.
        if before_kill is not None and rc is None:
            try:
                before_kill(status)
            except Exception as exc:                      # noqa: BLE001
                print(f"  [warn] post-mortem inspection failed: {exc}")
        _kill_idf(proc)
    return status, rc


def _find_gdb() -> Path | None:
    """Locate the Xtensa GDB shipped with ESP-IDF, or None."""
    exe = ".exe" if platform.system() == "Windows" else ""
    for name in ("xtensa-esp32s3-elf-gdb", "xtensa-esp-elf-gdb"):
        found = shutil.which(name)
        if found:
            return Path(found)
    for root in _espressif_roots():
        base = root / "tools" / "xtensa-esp-elf-gdb"
        if not base.is_dir():
            continue
        for version_dir in sorted(base.glob("*"), reverse=True):
            # The layout below the version directory differs between tool
            # packages: xtensa-esp-elf-gdb/<ver>/xtensa-esp-elf-gdb/bin, but
            # xtensa-esp-elf/<ver>/xtensa-esp-elf/bin. Try both, plus bin/.
            for middle in ("xtensa-esp-elf-gdb", "xtensa-esp-elf", "."):
                for name in ("xtensa-esp32s3-elf-gdb", "xtensa-esp-elf-gdb"):
                    candidate = version_dir / middle / "bin" / (name + exe)
                    if candidate.exists():
                        return candidate
    return None


def klog_gdb_commands(ring_dump: Path) -> list[str]:
    """GDB commands that read klog.c's ring (`s_klog_store`); the first print
    is the write counter, the dump is the ring storage."""
    return [
        "print s_klog_store.hdr.write_abs",
        "print sizeof(s_klog_store.data)",
        f"dump binary memory {ring_dump} s_klog_store.data "
        "(char *)s_klog_store.data + sizeof(s_klog_store.data)",
    ]


def qemu_gdb_report(elf: Path, port: int, ring_dump: Path,
                    timeout_s: float = 60.0) -> tuple[str, bytes | None, int]:
    """Interrogate a still-running QEMU through its GDB port.

    Returns (gdb transcript, raw klog ring bytes or None, ring write counter).
    The ring is DuneOS's own boot log; reading it out of memory is the only way
    to see the kernel's info-level lines, since klog.c forwards only level 'E'
    to the console. It is diagnostic output — never an assertion source.
    """
    gdb = _find_gdb()
    if not gdb:
        return ("no Xtensa GDB found — install the ESP-IDF toolchain to get "
                "post-mortem backtraces"), None, 0
    if not elf.exists():
        return f"no ELF at {elf} — cannot symbolise", None, 0

    cmds = [
        "set pagination off", "set confirm off",
        f"target remote :{port}",
        "info threads",
        "thread apply all backtrace 25",
        *klog_gdb_commands(ring_dump),
        "detach",
    ]
    argv: list[str] = [str(gdb), "-batch", "-nx", str(elf)]
    for c in cmds:
        argv += ["-ex", c]
    try:
        res = subprocess.run(argv, capture_output=True, text=True,
                             timeout=timeout_s)
    except (subprocess.TimeoutExpired, OSError) as exc:
        return f"GDB inspection failed: {exc}", None, 0

    text = (res.stdout or "") + (res.stderr or "")
    write_abs = 0
    import re as _re
    m = _re.search(r"^\$1 = (\d+)", text, _re.M)
    if m:
        write_abs = int(m.group(1))
    data = ring_dump.read_bytes() if ring_dump.exists() else None
    return text, data, write_abs


def monitor(port: str, build_dir: Path | None = None,
            sdkconfig: Path | None = None) -> None:
    """Open the ESP-IDF serial monitor."""
    idf_root = find_toolchain_root()
    if not idf_root:
        sys.exit("ERROR: ESP-IDF not found. Run 'dbt setup'.")
    _run_idf(idf_root, _build_target_args(build_dir, sdkconfig)
             + ["-p", port, "monitor"])
