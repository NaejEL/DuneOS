"""
kernel — Build and flash the DuneOS kernel.

Dispatches to the active board's toolchain plugin so that a future RP2040
board (pico-sdk plugin) works without changing this file.
"""
import functools
import os
import sys

from . import serial_ports
from .constants import DUNEOS_ROOT
from .sdkconfig_check import enforce as enforce_sdkconfig
from .setup import ensure_board, ensure_port, run_bspgen, _IDF_FILE, _msg
from .toolchain import get_board_plugin


def _resolve_flash_port(args, console) -> "serial_ports.Resolution":
    """The port `flash kernel` writes through; prompts only when nothing is configured."""
    res = serial_ports.resolve(getattr(args, "port", None))
    if res.refusal:
        sys.exit(res.refusal)
    if not res.device:
        ensure_port(console)
        res = serial_ports.resolve()
        if res.refusal:
            sys.exit(res.refusal)
    return res


PSRAM_EXEC_ENV = "DUNEOS_PSRAM_EXEC"
PSRAM_EXEC_SYMBOL = "CONFIG_DUNEOS_PSRAM_APP_EXEC"
PSRAM_EXEC_BUILD_DIR = "build-psram-exec"
PSRAM_EXEC_OVERLAY = "sdkconfig.psram-exec"


def _board_psram_mb(board_cfg: dict) -> int:
    value = (board_cfg or {}).get("board", {}).get("psram_size_mb", 0)
    try:
        return max(0, int(value))
    except (TypeError, ValueError):
        return 0


def _refuse_cached_psram_exec(sdkconfig) -> None:
    """The default build must never inherit the experiment from a cached sdkconfig."""
    if not sdkconfig.exists():
        return
    for raw in sdkconfig.read_text(encoding="utf-8").splitlines():
        if raw.strip() == f"{PSRAM_EXEC_SYMBOL}=y":
            sys.exit(
                f"ERROR: {sdkconfig} has {PSRAM_EXEC_SYMBOL}=y, so this default build "
                "would silently run app code from PSRAM.\n"
                "Build the experiment with `dbt flash kernel --psram-exec` (its own "
                f"{PSRAM_EXEC_BUILD_DIR}/), and delete this sdkconfig for the default "
                "build.")


def _overlay_env(fn):
    """Run `fn` with DUNEOS_PSRAM_EXEC as the --psram-exec flag says, then restore it.

    The env var is the only thing that selects the overlay (root CMakeLists.txt):
    the default build clears it, so one left in the shell cannot turn the product
    build into the experiment, and --psram-exec leaves nothing behind for the next
    call in this process.
    """
    @functools.wraps(fn)
    def wrapper(args):
        prior = os.environ.pop(PSRAM_EXEC_ENV, None)
        if getattr(args, "psram_exec", False):
            os.environ[PSRAM_EXEC_ENV] = "1"
        try:
            return fn(args)
        finally:
            os.environ.pop(PSRAM_EXEC_ENV, None)
            if prior is not None:
                os.environ[PSRAM_EXEC_ENV] = prior
    return wrapper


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
    psram_exec = getattr(args, "psram_exec", False)

    # 1. Ensure board configured (auto-wizard if missing)
    board = ensure_board(console)

    # 2. Regenerate BSP headers for the active board
    _msg(console, f"\n[bold]Generating BSP for [cyan]{board}[/cyan]…[/bold]",
                  f"\nGenerating BSP for {board}…")
    if not run_bspgen(board, console):
        sys.exit("ERROR: bspgen failed — check boards/{board}/board.yaml")

    # 3. Load toolchain plugin for this board
    plugin, arch, cpu, board_cfg = get_board_plugin()

    idf_root = plugin.find_toolchain_root()
    if not idf_root:
        _msg(
            console,
            "[red]Toolchain root not found.[/red]\n"
            "Run [cyan]python tools/dbt.py setup[/cyan] for installation instructions.",
            "ERROR: Toolchain root not found.\nRun: python tools/dbt.py setup",
        )
        sys.exit(1)
    _msg(console, f"[dim]Toolchain: {idf_root}[/dim]", f"Toolchain: {idf_root}")
    # Cache discovered path so setup.py finds it next time
    if not _IDF_FILE.exists():
        _IDF_FILE.write_text(str(idf_root) + "\n")

    board_dir = DUNEOS_ROOT / "boards" / board

    if psram_exec and _board_psram_mb(board_cfg) <= 0:
        sys.exit(f"ERROR: --psram-exec needs a board with PSRAM, and "
                 f"boards/{board}/board.yaml declares no psram_size_mb.")

    if psram_exec:
        build_dir = DUNEOS_ROOT / PSRAM_EXEC_BUILD_DIR
        sdkconfig = build_dir / "sdkconfig"
        extra = [DUNEOS_ROOT / PSRAM_EXEC_OVERLAY]
        build_dir.mkdir(parents=True, exist_ok=True)
    else:
        build_dir = DUNEOS_ROOT / "build"
        sdkconfig = None
        extra = []
        _refuse_cached_psram_exec(DUNEOS_ROOT / "sdkconfig")

    # 3b. A cached sdkconfig outranks the freshly generated fragment, silently.
    # Checked before the flash path too, not just the build: --flash-only reuses
    # a binary whose Kconfig may already be the stale one.
    if psram_exec:
        enforce_sdkconfig(board, sdkconfig, extra_sources=extra)
    else:
        enforce_sdkconfig(board, DUNEOS_ROOT / "sdkconfig")

    # 4. Build
    if not flash_only:
        _msg(console, "\n[bold]Building kernel…[/bold]", "\nBuilding kernel…")
        rc = (plugin.build_kernel(board_dir, build_dir, None, sdkconfig=sdkconfig)
              if psram_exec else plugin.build_kernel(board_dir, build_dir, None))
        if rc != 0:
            sys.exit(f"ERROR: kernel build failed (exit {rc})")
        _msg(console, "[green]✓ Build OK[/green]", "✓ Build OK")

    # 5. Flash
    if not build_only:
        resolved = _resolve_flash_port(args, console)
        port = resolved.device
        for note in resolved.notes:
            print(f"  {note}")
        _msg(console, f"\n[bold]Flashing kernel to [cyan]{port}[/cyan]…[/bold]",
                      f"\nFlashing kernel to {port}…")
        rc = (plugin.flash_kernel(build_dir, port, 460800, resolved.reset_args(),
                                  sdkconfig=sdkconfig)
              if psram_exec else
              plugin.flash_kernel(build_dir, port, 460800, resolved.reset_args()))
        if rc != 0:
            sys.exit(f"ERROR: kernel flash failed (exit {rc})")
        _msg(console, "[bold green]✓ Kernel flashed![/bold green]",
                      "✓ Kernel flashed!")

    # 6. Optional monitor
    if do_monitor and not build_only:
        port = ensure_port(console)
        _msg(console, f"\n[bold]Opening monitor on {port}…[/bold]",
                      f"\nOpening monitor on {port}…")
        plugin.monitor(port)
    elif not build_only and not do_monitor:
        _msg(console,
             "\n[dim]Tip: add [cyan]--monitor[/cyan] to open the serial console immediately.[/dim]",
             "\nTip: add --monitor to open the serial console immediately.")
