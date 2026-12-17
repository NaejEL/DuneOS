"""
setup — Interactive wizard for board, port and toolchain configuration.

The toolchain step is the active board's plugin (toolchain/<sdk>.py): nothing here
names an SDK.
"""
import subprocess
import sys

from .constants import DUNEOS_ROOT, write_board_file

_BOARD_FILE = DUNEOS_ROOT / ".duneos_board"
_PORT_FILE  = DUNEOS_ROOT / ".duneos_port"


# ---------------------------------------------------------------------------
# Detection helpers
# ---------------------------------------------------------------------------

def _list_boards() -> list[tuple[str, str]]:
    """Return [(board_dir_name, human_description)] from boards/*/board.yaml."""
    boards = []
    boards_dir = DUNEOS_ROOT / "boards"
    try:
        import yaml
        _have_yaml = True
    except ImportError:
        _have_yaml = False

    for yaml_path in sorted(boards_dir.glob("*/board.yaml")):
        name = yaml_path.parent.name
        desc = ""
        if _have_yaml:
            try:
                with open(yaml_path, encoding="utf-8") as f:
                    doc = yaml.safe_load(f)
                board = doc.get("board", {})
                parts = []
                cpu = board.get("cpu", "")
                if cpu:
                    parts.append(cpu)
                flash = board.get("flash_size_mb")
                if flash:
                    parts.append(f"{flash}MB flash")
                psram = board.get("psram_size_mb", 0)
                if psram:
                    parts.append(f"{psram}MB PSRAM")
                desc = "  ".join(parts)
            except Exception:
                pass
        boards.append((name, desc))
    return boards


def _list_ports() -> list[str]:
    """List available serial ports via pyserial."""
    try:
        from serial.tools.list_ports import comports
        return sorted(p.device for p in comports())
    except Exception:
        return []


def run_bspgen(board: str, console=None) -> bool:
    """Run duneos-bspgen.py for the given board. Returns True on success."""
    yaml_path = DUNEOS_ROOT / "boards" / board / "board.yaml"
    bspgen    = DUNEOS_ROOT / "tools" / "duneos-bspgen.py"

    if not yaml_path.exists():
        _msg(console, f"[red]Board YAML not found:[/red] {yaml_path}",
                      f"ERROR: Board YAML not found: {yaml_path}")
        return False
    if not bspgen.exists():
        _msg(console, f"[red]duneos-bspgen.py not found:[/red] {bspgen}",
                      f"ERROR: duneos-bspgen.py not found: {bspgen}")
        return False

    result = subprocess.run(
        [sys.executable, str(bspgen), str(yaml_path)],
        cwd=DUNEOS_ROOT,
    )
    return result.returncode == 0


# ---------------------------------------------------------------------------
# Interactive prompts
# ---------------------------------------------------------------------------

def _prompt(text: str) -> str:
    """Read a line from stdin, handling Ctrl-C gracefully."""
    try:
        return input(text).strip()
    except (KeyboardInterrupt, EOFError):
        print()
        sys.exit("Aborted.")


def prompt_board(console=None) -> str:
    """Interactively select a board; returns its directory name."""
    boards = _list_boards()
    if not boards:
        sys.exit("ERROR: no boards found under boards/")

    if console:
        from rich.table import Table
        t = Table(show_header=True, header_style="bold cyan", box=None, padding=(0, 2))
        t.add_column("#", style="dim", width=3)
        t.add_column("Board", style="bold")
        t.add_column("Specs", style="dim")
        for i, (name, desc) in enumerate(boards, 1):
            t.add_row(str(i), name, desc)
        console.print(t)
    else:
        for i, (name, desc) in enumerate(boards, 1):
            print(f"  [{i}] {name:<40} {desc}")

    current = _BOARD_FILE.read_text().strip() if _BOARD_FILE.exists() else ""
    suffix  = f" (current: {current}, Enter to keep)" if current else ""

    while True:
        raw = _prompt(f"Select board [1-{len(boards)}]{suffix}: ")
        if not raw and current:
            return current
        if raw.isdigit():
            idx = int(raw)
            if 1 <= idx <= len(boards):
                return boards[idx - 1][0]
        if raw in {n for n, _ in boards}:
            return raw
        print(f"  Enter 1–{len(boards)} or a board name.")


def prompt_port(console=None) -> str:
    """Interactively select or type a serial port; returns the port string."""
    ports = _list_ports()
    current = _PORT_FILE.read_text().strip() if _PORT_FILE.exists() else ""

    if ports:
        if console:
            console.print("\n[bold]Detected serial ports:[/bold]")
            for i, p in enumerate(ports, 1):
                console.print(f"  [cyan]{i}[/cyan]  {p}")
        else:
            print("\nDetected serial ports:")
            for i, p in enumerate(ports, 1):
                print(f"  [{i}] {p}")
        suffix = f"[1-{len(ports)}], path" + (f", Enter for {current}" if current else "")
    else:
        print("  (no serial ports detected)")
        suffix = "path" + (f", Enter for {current}" if current else "")

    while True:
        raw = _prompt(f"Select port ({suffix}): ")
        if not raw and current:
            return current
        if raw.isdigit() and ports:
            idx = int(raw)
            if 1 <= idx <= len(ports):
                return ports[idx - 1]
        if raw:
            return raw
        print("  Please enter a port.")


# ---------------------------------------------------------------------------
# Ensure helpers (called from other commands to auto-configure if missing)
# ---------------------------------------------------------------------------

def ensure_board(console=None) -> str:
    """Return active board name, prompting interactively if not configured."""
    if _BOARD_FILE.exists():
        b = _BOARD_FILE.read_text().strip()
        if b:
            return b

    _msg(console, "\n[yellow]Board not configured.[/yellow] Choose one:\n",
                  "\nBoard not configured. Choose one:\n")
    board = prompt_board(console)
    write_board_file(board)
    _msg(console, f"[green]✓ Board set:[/green] {board}", f"✓ Board set: {board}")
    return board


def ensure_port(console=None) -> str:
    """Return active port, prompting interactively if not configured."""
    if _PORT_FILE.exists():
        p = _PORT_FILE.read_text().strip()
        if p:
            return p

    _msg(console, "\n[yellow]Port not configured.[/yellow] Choose one:",
                  "\nPort not configured. Choose one:")
    port = prompt_port(console)
    _PORT_FILE.write_text(port + "\n")
    _msg(console, f"[green]✓ Port set:[/green] {port}", f"✓ Port set: {port}")
    return port


# ---------------------------------------------------------------------------
# Setup wizard command
# ---------------------------------------------------------------------------

def cmd_setup(args) -> None:
    """Full interactive setup wizard: board → port → toolchain."""
    try:
        from rich.console import Console
        console = Console()
    except ImportError:
        console = None

    _msg(console, "\n[bold cyan]DuneOS Setup Wizard[/bold cyan]\n",
                  "\n=== DuneOS Setup Wizard ===\n")

    # --- Step 1: Board ---
    _msg(console, "[bold]Step 1/3 — Target board[/bold]\n",
                  "Step 1/3 — Target board\n")
    board = prompt_board(console)
    write_board_file(board)
    _msg(console, f"\n[green]✓[/green] Board: [bold]{board}[/bold]\n",
                  f"\n✓ Board: {board}\n")

    # --- Step 2: Port ---
    _msg(console, "[bold]Step 2/3 — Serial port[/bold]",
                  "Step 2/3 — Serial port")
    port = prompt_port(console)
    _PORT_FILE.write_text(port + "\n")
    _msg(console, f"\n[green]✓[/green] Port: [bold]{port}[/bold]\n",
                  f"\n✓ Port: {port}\n")

    # --- Step 3: toolchain, in the board's SDK ---
    from .toolchain import get_board_plugin
    plugin = get_board_plugin()[0]
    if plugin.setup_wizard(console):
        # Run bspgen
        _msg(console, f"\nGenerating BSP headers for [bold]{board}[/bold]…",
                      f"\nGenerating BSP headers for {board}…")
        if not run_bspgen(board, console):
            _msg(console, "[red]✗ bspgen failed — check board YAML.[/red]",
                          "✗ bspgen failed — check board YAML.")
        else:
            _msg(console, "[green]✓[/green] BSP headers generated.",
                          "✓ BSP headers generated.")

        _msg(console,
             "\n[bold green]Setup complete![/bold green]\n\n"
             "Next:\n"
             "  [cyan]python tools/dbt.py flash kernel[/cyan]    ← build & flash kernel\n"
             "  [cyan]python tools/dbt.py system flash[/cyan]   ← build & flash the sysbin image\n",
             "\nSetup complete!\n"
             "  python tools/dbt.py flash kernel\n"
             "  python tools/dbt.py system flash\n")


# ---------------------------------------------------------------------------
# Shared output helper
# ---------------------------------------------------------------------------

def _msg(console, rich_text: str, plain_text: str) -> None:
    if console:
        console.print(rich_text)
    else:
        print(plain_text)
