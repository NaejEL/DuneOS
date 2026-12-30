"""
kernel — Build and flash the DuneOS kernel.

Dispatches to the active board's toolchain plugin so that a future RP2040
board (pico-sdk plugin) works without changing this file.
"""
import functools
import hashlib
import os
import re
import sys
import time
from pathlib import Path

from . import board_reset, cachecheck, ctorcheck, isacheck, serial_ports
from .builddir import kernel_build_dir, kernel_sdkconfig, legacy_notice
from .constants import DUNEOS_ROOT
from .sdkconfig_check import enforce as enforce_sdkconfig
from .sdkconfig_check import (check_build_sdkconfig, declared_config, default_sources,
                              format_conflicts)
from .setup import ensure_board, ensure_port, run_bspgen, _msg
from .toolchain import get_board_plugin


def _resolve_flash_port(args, console) -> "serial_ports.Resolution":
    """The port `flash kernel` writes through; prompts only when nothing is configured."""
    res = serial_ports.resolve(getattr(args, "port", None), getattr(args, "usb", None))
    if res.refusal:
        sys.exit(res.refusal)
    if not res.device:
        ensure_port(console)
        res = serial_ports.resolve()
        if res.refusal:
            sys.exit(res.refusal)
    return board_reset.ensure_flashable(res)


NO_PSRAM_EXEC_ENV = "DUNEOS_NO_PSRAM_EXEC"
NO_PSRAM_EXEC_VARIANT = "no-psram-exec"
NO_PSRAM_EXEC_OVERLAY = "kconfig/sdkconfig.no-psram-exec"


def _board_psram_app_exec(board_cfg: dict) -> bool:
    return (board_cfg or {}).get("board", {}).get("psram_app_exec") is True


# NET-RAM-01: a kernel variant with a named knob set, in its own build directory.
# `probe` is the calibration build (kconfig/sdkconfig.net-ram-probe: lwIP and memp statistics);
# any other name is a tracked tests/board/net_tune/<name>.defaults overlay.
NET_TUNE_PROBE = "probe"
NET_TUNE_PROBE_ENV = "DUNEOS_NET_RAM_PROBE"
NET_TUNE_ENV = "DUNEOS_NET_TUNE"
NET_TUNE_PROBE_OVERLAY = "kconfig/sdkconfig.net-ram-probe"
NET_TUNE_DIR = "tests/board/net_tune"


def net_tune_variants(root=DUNEOS_ROOT) -> list[str]:
    return sorted(p.stem for p in (root / NET_TUNE_DIR).glob("*.defaults"))


def net_tune_overlay(name: str, root=DUNEOS_ROOT) -> tuple[str, dict[str, str]]:
    """(overlay path relative to the repository root, the environment that selects it)."""
    if name == NET_TUNE_PROBE:
        return NET_TUNE_PROBE_OVERLAY, {NET_TUNE_PROBE_ENV: "1"}
    rel = f"{NET_TUNE_DIR}/{name}.defaults"
    if not (root / rel).is_file():
        known = ", ".join([NET_TUNE_PROBE] + net_tune_variants(root))
        sys.exit(f"ERROR: no network tuning variant '{name}' ({rel} is missing). Known: {known}")
    return rel, {NET_TUNE_ENV: rel}


# SD-LOST-WRITE-01: the probe kernel (a CMD25 refused on purpose) in its own build directory, so
# the ordinary one never carries it. The environment is what the kernel's CMake reads at configure.
SD_PROBE_ENV = "DUNEOS_SD_PROBE"
SD_PROBE_VARIANT = "sd-probe"


# The OSAL conformance suite on the target: its own build directory, build-<board>.conformance/.
CONFORMANCE_ENV = "DUNEOS_OSAL_CONFORMANCE"
CONFORMANCE_VARIANT = "conformance"
CONFORMANCE_OVERLAY = "kconfig/sdkconfig.osal-conformance"


# DuneOS's own scheduler instead of FreeRTOS. It combines with the conformance and the measurement builds.
SCHED_ENV = "DUNEOS_SCHED"
SCHED_OVERLAY = "kconfig/sdkconfig.dsched"
SCHED_CPUS = ("esp32s3",)
# On that scheduler the first C code of the chip is ESP-IDF's, unless this variable says 1 in the environment: DuneOS's own
# start, which does not run on a real ESP32-S3 yet. Each start has its own build directory.
OWN_CHIP_START_ENV = "DUNEOS_OWN_CHIP_START"
_CHIP_START_DEFINE = re.compile(r"-DDUNEOS_OWN_CHIP_START=([01])\b")


def own_chip_start() -> bool:
    return os.environ.get(OWN_CHIP_START_ENV) == "1"


def dsched_variant(variant: str | None, own: bool) -> str:
    return "-".join(["dsched"] + (["own"] if own else []) + ([variant] if variant else []))


def configured_chip_start(build_dir: Path) -> bool | None:
    """The start a configured build directory was set up with (True: DuneOS's own), or None when it is not configured."""
    ninja = Path(build_dir) / "build.ninja"
    if not ninja.is_file():
        return None
    found = _CHIP_START_DEFINE.search(ninja.read_text(encoding="utf-8", errors="replace"))
    return None if found is None else found[1] == "1"


def _start_name(own: bool) -> str:
    return "DuneOS's own (chip_start_s3.c)" if own else "ESP-IDF's cpu_start.c"


def check_chip_start(build_dir: Path, own: bool) -> None:
    """A directory configured with one start is never turned into the other: CMake does not see the environment change."""
    have = configured_chip_start(build_dir)
    if have is not None and have != own:
        sys.exit(f"ERROR: {build_dir} was configured with {_start_name(have)}, and this build asks for "
                 f"{_start_name(own)}: use the build directory of that start, or delete this one.")


def chip_start_line(build_dir: Path, own: bool) -> str:
    have = configured_chip_start(build_dir)
    note = " (does not run on a real ESP32-S3 yet)" if (own if have is None else have) else ""
    return f"  chip start: {_start_name(own if have is None else have)}{note}"


# MEASURE-01: the measurement kernel and the 240 MHz trial, each in its own build directory. Like
# every overlay above they are selected by an environment variable that only these flags set.
MEASURE_ENV = "DUNEOS_MEASURE"
MEASURE_GPIO_ENV = "DUNEOS_MEASURE_GPIO_OVERLAY"
CPU_TRIAL_ENV = "DUNEOS_CPU_TRIAL"
MEASURE_OVERLAY = "kconfig/sdkconfig.measure"
CPU_TRIAL_OVERLAYS = {"240": "kconfig/sdkconfig.cpu240", "240dfs": "kconfig/sdkconfig.cpu240-dfs"}
MEASURE_GPIO_OVERLAY_NAME = "measure-gpio.defaults"

_OVERLAY_ENV = (NO_PSRAM_EXEC_ENV, NET_TUNE_PROBE_ENV, NET_TUNE_ENV, CONFORMANCE_ENV,
                MEASURE_ENV, MEASURE_GPIO_ENV, CPU_TRIAL_ENV, SD_PROBE_ENV, SCHED_ENV)


def measure_variant(measure: bool, cpu_trial: str | None) -> str | None:
    """Build-directory suffix of the MEASURE-01 variants: measure, cpu240, measure-cpu240, ..."""
    parts = (["measure"] if measure else []) + ([f"cpu{cpu_trial}"] if cpu_trial else [])
    return "-".join(parts) or None


def measure_gpio_overlay(build_dir: Path, pin: int) -> Path:
    """The one-line Kconfig overlay that gives the GPIO probe its pin, written into the build dir."""
    path = Path(build_dir) / MEASURE_GPIO_OVERLAY_NAME
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(f"CONFIG_DUNEOS_MEASURE_GPIO={pin}\n", encoding="utf-8")
    return path


def _enforce_net_tune(board: str, sdkconfig, extra: list) -> None:
    # A clamped knob and a stale one look alike in the sdkconfig; the stamp of the
    # overlay it was configured with tells them apart.
    sdkconfig = Path(sdkconfig)
    stamp = sdkconfig.with_name(sdkconfig.name + ".net-tune")
    digest = hashlib.sha256(b"".join(Path(p).read_bytes() for p in extra)).hexdigest()
    same = stamp.is_file() and stamp.read_text(encoding="utf-8").strip() == digest
    tuned = declared_config(extra) if same else {}
    conflicts = [c for c in check_build_sdkconfig(board, sdkconfig, extra)
                 if c[0] not in tuned]
    if conflicts:
        print(format_conflicts(conflicts, sdkconfig, default_sources(board, extra)))
        raise SystemExit(1)
    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text(digest + "\n", encoding="utf-8")


def _overlay_env(fn):
    """Run `fn` with the overlay variables as the flags say, then restore them.

    The env vars are the only things that select an overlay (the platform's setup.cmake):
    the default build clears them, so one left in the shell cannot turn the product
    build into an A/B or measurement build, and a flag leaves nothing behind for the
    next call in this process.
    """
    @functools.wraps(fn)
    def wrapper(args):
        prior = {k: os.environ.pop(k, None) for k in _OVERLAY_ENV}
        if getattr(args, "no_psram_exec", False):
            os.environ[NO_PSRAM_EXEC_ENV] = "1"
        tune = getattr(args, "net_tune", None)
        if tune:
            os.environ.update(net_tune_overlay(tune)[1])
        if getattr(args, "conformance", False):
            os.environ[CONFORMANCE_ENV] = "1"
        if getattr(args, "measure", False):
            os.environ[MEASURE_ENV] = "1"
        trial = getattr(args, "cpu_trial", None)
        if trial:
            os.environ[CPU_TRIAL_ENV] = trial
        if getattr(args, "sd_probe", False):
            os.environ[SD_PROBE_ENV] = "1"
        if getattr(args, "sched", None) == "dsched":
            os.environ[SCHED_ENV] = "dsched"
        try:
            return fn(args)
        finally:
            for k in _OVERLAY_ENV:
                os.environ.pop(k, None)
                if prior[k] is not None:
                    os.environ[k] = prior[k]
    return wrapper


def enforce_dsched_image(build_dir: Path, plugin, diagnostic: bool = False) -> None:
    """An image on DuneOS's own scheduler is no build result when an interrupt can leave internal RAM during a flash
    write, or when a library calls FreeRTOS that did not before (a diagnostic build may: it tests those calls)."""
    from . import iramcheck, rtos_ledger
    build_dir = Path(build_dir)
    prefix = str(plugin.find_compiler("xtensa", "esp32s3")["cc"]).removesuffix("gcc")
    found = iramcheck.check_elf(build_dir / "duneos.elf", prefix + "objdump")
    if found:
        print("\n".join(["ERROR: an interrupt that comes during a flash write can reach the flash:"] + found))
        raise SystemExit(1)
    calls = rtos_ledger.callers(build_dir, prefix)
    new = rtos_ledger.compare(calls, rtos_ledger.load(DUNEOS_ROOT / rtos_ledger.LEDGER))
    print(rtos_ledger.summary(calls))
    if new and not diagnostic:
        print("\n".join([f"ERROR: calls of FreeRTOS that {rtos_ledger.LEDGER} does not have:"] + new))
        raise SystemExit(1)


def _load_sram_image(args, plugin, board: str, console) -> None:
    """`--ram` on a chip whose plugin builds SRAM test images: no Kconfig, no variant, nothing for flash."""
    refused = [flag for flag, name in (("--net-tune", "net_tune"), ("--no-psram-exec", "no_psram_exec"),
                                       ("--measure", "measure"), ("--cpu-trial", "cpu_trial"),
                                       ("--sd-probe", "sd_probe"), ("--sched", "sched"))
               if getattr(args, name, None)]
    if getattr(args, "arch", "arm") == "riscv":
        refused.append("--arch riscv")
    if refused:
        sys.exit(f"ERROR: --ram loads a test image, not a kernel: it does not combine with {', '.join(refused)}.")
    asked = getattr(args, "conformance", False)
    image = asked if isinstance(asked, str) else "clauses" if asked else "bare"
    build_dir = kernel_build_dir(board, f"ram-{image}")
    if not getattr(args, "flash_only", False):
        _msg(console, f"\n[bold]Building the test image {image}…[/bold]", f"\nBuilding the test image {image}…")
        rc = plugin.build_ram_image(build_dir, image)
        if rc != 0:
            sys.exit(f"ERROR: image build failed (exit {rc})")
    if getattr(args, "build_only", False):
        return
    resolved = _resolve_flash_port(args, console)
    for note in resolved.notes:
        print(f"  {note}")
    rc = plugin.load_ram_image(build_dir, resolved.device, 460800, resolved.reset_args(after="no-reset"))
    if rc != 0:
        sys.exit(f"ERROR: image load failed (exit {rc})")


def _describe_image(plugin, build_dir: Path) -> str:
    image = build_dir / "duneos.bin"
    built = time.strftime("%Y-%m-%d %H:%M", time.localtime(image.stat().st_mtime))
    return f"{plugin.image_kernel_version(image) or 'no version'}, {image.stat().st_size} bytes, built {built}"


@_overlay_env
def cmd_flash_kernel(args) -> None:
    """Build and/or flash the DuneOS kernel."""
    try:
        from rich.console import Console
        console = Console()
    except ImportError:
        console = None

    build_only = getattr(args, "build_only", False)
    flash_only = getattr(args, "flash_only", False)
    do_monitor = getattr(args, "monitor", False)
    no_psram_exec = getattr(args, "no_psram_exec", False)
    ram_load = getattr(args, "ram", False)

    # 1. Ensure board configured (auto-wizard if missing)
    board = ensure_board(console)

    # 2. Regenerate BSP headers for the active board
    _msg(console, f"\n[bold]Generating BSP for [cyan]{board}[/cyan]…[/bold]",
                  f"\nGenerating BSP for {board}…")
    if not run_bspgen(board, console):
        sys.exit("ERROR: bspgen failed — check boards/{board}/board.yaml")

    # 3. Load toolchain plugin for this board
    plugin, arch, cpu, board_cfg = get_board_plugin()

    toolchain_root = plugin.find_toolchain_root()
    if not toolchain_root:
        why = getattr(plugin, "explain_missing", lambda: "")()
        _msg(
            console,
            "[red]Toolchain root not found.[/red]\n" + (why + "\n" if why else "") +
            "Run [cyan]python tools/dbt.py setup[/cyan] for installation instructions.",
            "ERROR: Toolchain root not found.\n" + (why + "\n" if why else "") +
            "Run: python tools/dbt.py setup",
        )
        sys.exit(1)
    _msg(console, f"[dim]Toolchain: {toolchain_root}[/dim]", f"Toolchain: {toolchain_root}")
    # Cache the discovered path so the next lookup finds it first
    if not (DUNEOS_ROOT / plugin.TOOLCHAIN_MARKER).exists():
        plugin.write_toolchain_path_marker(toolchain_root)

    if ram_load and cpu in getattr(plugin, "RAM_IMAGE_CPUS", ()):
        _load_sram_image(args, plugin, board, console)
        return

    board_dir = DUNEOS_ROOT / "boards" / board
    if ram_load and not getattr(plugin, "SUPPORTS_RAM_LOAD", False):
        sys.exit(f"ERROR: --ram is not available on {board}: its chip ({cpu}) cannot do it. "
                 "It exists for the RP2350 and the ESP32-S3.")
    if no_psram_exec and not _board_psram_app_exec(board_cfg):
        sys.exit(f"ERROR: --no-psram-exec has nothing to turn off: "
                 f"boards/{board}/board.yaml does not set psram_app_exec: true.")

    net_tune = getattr(args, "net_tune", None)
    if net_tune and no_psram_exec:
        sys.exit("ERROR: --net-tune and --no-psram-exec are two different variants; pick one.")
    conformance = getattr(args, "conformance", False)
    measure = getattr(args, "measure", False)
    cpu_trial = getattr(args, "cpu_trial", None)
    gpio_pin = getattr(args, "measure_gpio", None)
    sd_probe = getattr(args, "sd_probe", False)
    if sd_probe and (net_tune or no_psram_exec or conformance or measure or cpu_trial):
        sys.exit("ERROR: --sd-probe is its own variant; combine it with none of --net-tune, "
                 "--no-psram-exec, --conformance, --measure or --cpu-trial.")
    if isinstance(conformance, str) and getattr(plugin, "USES_SDKCONFIG", True):
        sys.exit(f"ERROR: --conformance={conformance}: the named images are loaded in RAM, with --ram; "
                 "without it this board has one conformance build (--conformance).")
    riscv = getattr(args, "arch", "arm") == "riscv"
    if riscv and not getattr(plugin, "SUPPORTS_RISCV", False):
        sys.exit(f"ERROR: --arch is not available on {board}: its chip ({cpu}) has one kind of core.")
    if riscv and not ram_load:
        sys.exit("ERROR: --arch riscv needs --ram: the RISC-V images run from SRAM and write nothing to flash.")
    if conformance and not getattr(plugin, "USES_SDKCONFIG", True) and not ram_load:
        sys.exit("ERROR: --conformance on this board needs --ram: the test images run from SRAM and "
                 "write nothing to flash.")
    if conformance and (net_tune or no_psram_exec or measure or cpu_trial):
        sys.exit("ERROR: --conformance is its own variant; it does not combine with "
                 "--net-tune, --no-psram-exec, --measure or --cpu-trial.")
    if (measure or cpu_trial) and (net_tune or no_psram_exec):
        sys.exit("ERROR: --measure and --cpu-trial are their own variants; "
                 "they do not combine with --net-tune or --no-psram-exec.")
    if gpio_pin is not None and not measure:
        sys.exit("ERROR: --measure-gpio gives the pin of the measurement kernel's GPIO probe; "
                 "it needs --measure.")
    if cpu_trial is not None and cpu_trial not in CPU_TRIAL_OVERLAYS:
        sys.exit(f"ERROR: --cpu-trial takes {' or '.join(CPU_TRIAL_OVERLAYS)}, not '{cpu_trial}'.")
    variant = (SD_PROBE_VARIANT if sd_probe else
               (f"conformance-{conformance}" if isinstance(conformance, str) and conformance != "clauses" else CONFORMANCE_VARIANT) if conformance else
               NO_PSRAM_EXEC_VARIANT if no_psram_exec
               else (f"net-{net_tune}" if net_tune else measure_variant(measure, cpu_trial)))
    if riscv:
        variant = f"{variant}-riscv" if variant else "riscv"
    dsched = getattr(args, "sched", None) == "dsched"
    own_start = dsched and own_chip_start()
    if dsched:
        if cpu not in SCHED_CPUS or not getattr(plugin, "USES_SDKCONFIG", True):
            sys.exit(f"ERROR: --sched dsched is not available on {board}: the choice exists for the ESP32-S3.")
        variant = dsched_variant(variant, own_start)
    build_dir = kernel_build_dir(board, variant)
    sdkconfig = kernel_sdkconfig(board, variant)
    extra = [DUNEOS_ROOT / NO_PSRAM_EXEC_OVERLAY] if no_psram_exec else []
    if conformance:
        extra = [DUNEOS_ROOT / CONFORMANCE_OVERLAY]
    if net_tune:
        extra = [DUNEOS_ROOT / net_tune_overlay(net_tune)[0]]
    if measure:
        extra.append(DUNEOS_ROOT / MEASURE_OVERLAY)
        if gpio_pin is not None:
            gpio_overlay = measure_gpio_overlay(build_dir, gpio_pin)
            os.environ[MEASURE_GPIO_ENV] = str(gpio_overlay)
            extra.append(gpio_overlay)
    if cpu_trial:
        extra.append(DUNEOS_ROOT / CPU_TRIAL_OVERLAYS[cpu_trial])
    if dsched:
        extra.append(DUNEOS_ROOT / SCHED_OVERLAY)

    notice = legacy_notice()
    if notice:
        print(notice)

    # 3a. Before the Kconfig comparison: a directory of another SDK version differs in many
    # symbols, and that list would hide the one cause.
    uses_sdkconfig = getattr(plugin, "USES_SDKCONFIG", True)
    stale = (getattr(plugin, "stale_build_problem", lambda *a: "")(build_dir, sdkconfig)
             if uses_sdkconfig else "")
    if stale:
        sys.exit(f"ERROR: {stale}")

    # 3b. A cached sdkconfig outranks the freshly generated fragment, silently.
    # Checked before the flash path too, not just the build: --flash-only reuses
    # a binary whose Kconfig may already be the stale one.
    # A tuning knob Kconfig refused is kept clamped in the variant's sdkconfig by
    # design (docs/dev/network-memory.md), so the overlay's own symbols are exempt
    # while the overlay is the one that sdkconfig was configured with.
    if not uses_sdkconfig:
        pass
    elif net_tune:
        _enforce_net_tune(board, sdkconfig, extra)
    elif extra:
        enforce_sdkconfig(board, sdkconfig, extra_sources=extra)
    else:
        enforce_sdkconfig(board, sdkconfig)

    if dsched:
        check_chip_start(build_dir, own_start)

    # 4. Build
    if flash_only and uses_sdkconfig:
        problem = getattr(plugin, "built_image_problem", lambda *a: "")(build_dir, board)
        if problem:
            sys.exit(f"ERROR: {problem}")
    if not flash_only:
        _msg(console, "\n[bold]Building kernel…[/bold]", "\nBuilding kernel…")
        build_kwargs = ({"conformance": conformance}
                        if conformance and not uses_sdkconfig else {})
        if riscv:
            build_kwargs["arch"] = "riscv"
        if ram_load:
            build_kwargs["ram"] = True
        rc = plugin.build_kernel(board_dir, build_dir, None, sdkconfig=sdkconfig, **build_kwargs)
        if rc != 0:
            sys.exit(f"ERROR: kernel build failed (exit {rc})")
        why = (isacheck.refusal(plugin, arch, cpu, build_dir)
               or ctorcheck.refusal(plugin, arch, cpu, build_dir)
               or cachecheck.refusal(plugin, arch, cpu, build_dir))
        if why:
            sys.exit(f"ERROR: {why}")
        if dsched:
            enforce_dsched_image(build_dir, plugin, bool(conformance or measure))
        _msg(console, "[green]✓ Build OK[/green]", "✓ Build OK")

    if dsched:
        print(chip_start_line(build_dir, own_start))

    # 5. Flash
    if not build_only:
        if not uses_sdkconfig:
            rc = plugin.flash_kernel(build_dir, getattr(args, "port", None) or "", 0, [], ram=ram_load,
                                     usb=getattr(args, "usb", None))
            if rc != 0:
                sys.exit(f"ERROR: image load failed (exit {rc})")
            return
        resolved = _resolve_flash_port(args, console)
        port = resolved.device
        for note in resolved.notes:
            print(f"  {note}")
        _msg(console, f"\n[bold]Flashing kernel to [cyan]{port}[/cyan]…[/bold]",
                      f"\nFlashing kernel to {port}…")
        reset = resolved.reset_args()
        if flash_only:
            print(f"  Image: {_describe_image(plugin, build_dir)}")
            # With resets the plugin writes the files itself, and never builds.
            reset = reset or getattr(plugin, "built_image_resets", lambda *a: [])(build_dir)
        rc = plugin.flash_kernel(build_dir, port, 460800, reset, sdkconfig=sdkconfig)
        if rc != 0:
            sys.exit(f"ERROR: kernel flash failed (exit {rc})")
        _msg(console, "[bold green]✓ Kernel flashed![/bold green]",
                      "✓ Kernel flashed!")

    # 6. Optional monitor
    if do_monitor and not build_only:
        port = ensure_port(console)
        _msg(console, f"\n[bold]Opening monitor on {port}…[/bold]",
                      f"\nOpening monitor on {port}…")
        plugin.monitor(port, build_dir, sdkconfig)
    elif not build_only and not do_monitor:
        _msg(console,
             "\n[dim]Tip: add [cyan]--monitor[/cyan] to open the serial console immediately.[/dim]",
             "\nTip: add --monitor to open the serial console immediately.")
