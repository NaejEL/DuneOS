"""ESP-IDF locating and environment: the part of the ESP-IDF plugin that used to sit in
setup.py (ADR 065). Only toolchain/esp_idf.py and the wizard below use it; everything
else reaches ESP-IDF through the plugin. Named with a leading underscore so the plugin
loader never mistakes it for an SDK.
"""
import os
import platform
import subprocess
import sys
from pathlib import Path

from ..constants import DUNEOS_ROOT

MARKER_FILE = ".duneos_idf"                  # user-saved IDF root (gitignored)
_IDF_FILE   = DUNEOS_ROOT / MARKER_FILE


_IDF_REQUIRED_VERSION = "v6.0"  # major.minor prefix — patch level doesn't matter


def _check_idf_version(idf_root: Path) -> bool:
    """Return True if the IDF at idf_root is v6.0.x (required version)."""
    # Primary: tools/cmake/version.cmake  — present since IDF v4
    vcmake = idf_root / "tools" / "cmake" / "version.cmake"
    if vcmake.exists():
        major = minor = None
        for line in vcmake.read_text().splitlines():
            if "IDF_VERSION_MAJOR" in line:
                try:
                    major = int(line.split()[-1].rstrip(")"))
                except (ValueError, IndexError):
                    pass
            elif "IDF_VERSION_MINOR" in line:
                try:
                    minor = int(line.split()[-1].rstrip(")"))
                except (ValueError, IndexError):
                    pass
        if major is not None and minor is not None:
            return major == 6 and minor == 0
    # Fallback: legacy version.txt
    version_file = idf_root / "version.txt"
    if version_file.exists():
        return version_file.read_text().strip().startswith(_IDF_REQUIRED_VERSION)
    # Cannot verify — let it through
    return True


def find_idf_root() -> Path | None:
    """
    Locate the ESP-IDF v6.0.x root directory by checking (in order):
      1. .duneos_idf file in the repo root
      2. IDF_PATH environment variable
      3. idf.py found in PATH (export.sh was sourced)
      4. Common install locations (~/.espressif, ~/esp, C:/Espressif …)
    Only returns paths that match ESP-IDF v6.0.x.
    """
    def _valid(p: Path) -> bool:
        return (p / "tools" / "idf.py").exists() and _check_idf_version(p)

    # 1. Saved path
    if _IDF_FILE.exists():
        p = Path(_IDF_FILE.read_text().strip())
        if _valid(p):
            return p

    # 2. IDF_PATH env
    idf_env = os.environ.get("IDF_PATH")
    if idf_env:
        p = Path(idf_env)
        if _valid(p):
            return p

    # 3. idf.py already on PATH (export.sh sourced in the shell)
    import shutil
    if shutil.which("idf.py") and idf_env:
        p = Path(idf_env)
        if _valid(p):
            return p

    # 4. Common install locations — check both direct and version-namespaced layouts:
    #    ~/esp/esp-idf              (direct clone)
    #    ~/esp/v6.0.1/esp-idf      (version-prefixed)
    #    ~/.espressif/v6.0.1/esp-idf   (vscode-idf installer layout)
    #    C:/Espressif/frameworks/esp-idf-v6.0.1  (Windows installer)
    is_win = platform.system() == "Windows"
    if is_win:
        search_bases = [
            Path("C:/Espressif/frameworks"),
            Path(os.environ.get("USERPROFILE", "C:/Users")) / ".espressif" / "frameworks",
            Path("C:/esp"),   # version-prefixed layout: C:/esp/v6.0.1/esp-idf
        ]
    else:
        home = Path.home()
        search_bases = [
            home / ".espressif",   # vscode-idf + idf_tools_path default
            home / "esp",          # manual clone convention
            Path("/opt/espressif"),
        ]

    for base in search_bases:
        if not base.exists():
            continue
        # Direct: base/esp-idf
        for name in ["esp-idf"] + [d.name for d in sorted(base.glob("esp-idf*"), reverse=True)]:
            candidate = base / name
            if candidate.is_dir() and _valid(candidate):
                return candidate
        # Version-prefixed: base/v*/esp-idf  (e.g. ~/.espressif/v6.0.1/esp-idf)
        for version_dir in sorted(base.glob("v*"), reverse=True):
            if not version_dir.is_dir():
                continue
            candidate = version_dir / "esp-idf"
            if _valid(candidate):
                return candidate

    return None


def find_idf_activate_script(idf_root: Path) -> Path | None:
    """Find the VSCode-idf activation script for idf_root.

    VSCode layout: ~/.espressif/v6.0.1/esp-idf → ~/.espressif/tools/activate_idf_v6.0.1.sh
    """
    version_dir = idf_root.parent
    tools_dir   = version_dir.parent / "tools"
    candidate   = tools_dir / f"activate_idf_{version_dir.name}.sh"
    if candidate.exists():
        return candidate
    hits = sorted(tools_dir.glob("activate_idf_v*.sh"), reverse=True)
    return hits[0] if hits else None


KCONFIG_POLICY_VAR = "KCONFIG_DEFAULTS_POLICY"
KCONFIG_POLICY     = "kconfig"


def with_kconfig_policy(env: dict | None) -> dict:
    """Environment for an idf.py child, with a changed Kconfig default honoured.

    ESP-IDF's default policy ("sdkconfig") keeps a cached `# default:` entry
    forever, so a build tree configured before a Kconfig default changed kept
    the old value until its sdkconfig was deleted. "kconfig" re-derives such
    an entry from the current Kconfig and still keeps a value set explicitly
    (menuconfig). A value the developer exported is left alone.
    """
    env = dict(os.environ) if env is None else env
    env.setdefault(KCONFIG_POLICY_VAR, KCONFIG_POLICY)
    return env


def build_idf_env(idf_root: Path) -> dict:
    """Build a complete env dict for running idf.py via the VSCode activation script.

    Every idf.py caller (dbt CLI and TUI) goes through here, so the Kconfig
    policy is applied once, on every return path.
    """
    return with_kconfig_policy(_activation_env(idf_root))


def _activation_env(idf_root: Path) -> dict:
    """Parses KEY=VALUE output of activate_idf_*.sh -e so we get the full PATH
    (cmake, ninja, xtensa-esp-elf-gcc, venv/bin) without needing to source
    export.sh, which silently fails when ~/.espressif/python_env/ is absent.
    """
    script = find_idf_activate_script(idf_root)
    if not script:
        return os.environ.copy()

    try:
        result = subprocess.run(
            ["bash", str(script), "-e"],
            capture_output=True, text=True, timeout=10,
        )
        if result.returncode != 0:
            return os.environ.copy()
    except Exception:
        return os.environ.copy()

    env       = os.environ.copy()
    tool_path = ""
    for line in result.stdout.splitlines():
        if "=" not in line:
            continue
        key, _, val = line.partition("=")
        key = key.strip(); val = val.strip()
        if key == "PATH":
            tool_path = val
        elif key == "SYSTEM_PATH":
            pass  # we reconstruct PATH below
        else:
            env[key] = val

    if tool_path:
        env["PATH"] = tool_path + ":" + os.environ.get("PATH", "")

    return env


def idf_python(idf_root: Path) -> Path | None:
    """Return the path to the IDF Python venv executable for idf_root."""
    env    = build_idf_env(idf_root)
    py_env = env.get("IDF_PYTHON_ENV_PATH")
    if py_env:
        for name in ("python3", "python"):
            p = Path(py_env) / "bin" / name
            if p.exists():
                return p
    return None


def _msg(console, rich_text: str, plain_text: str) -> None:
    if console:
        console.print(rich_text)
    else:
        print(plain_text)


def run_wizard(console=None) -> bool:
    """The ESP-IDF step of `dbt setup`: find the install, save its path, or say how to
    install it. True when an install was found."""
    _msg(console, "[bold]Step 3/3 — ESP-IDF toolchain[/bold]\n",
                  "Step 3/3 — ESP-IDF toolchain\n")
    idf_root = find_idf_root()
    if idf_root:
        write_marker(idf_root)
        _msg(console, f"[green]✓[/green] ESP-IDF found: [dim]{idf_root}[/dim]",
                      f"✓ ESP-IDF found: {idf_root}")
        return True

    _msg(console,
         "[red]✗ ESP-IDF v6.0.x not found.[/red]\n\n"
         "[bold]DuneOS requires ESP-IDF v6.0.1[/bold] (other versions are not supported).\n\n"
         "Install on Linux / macOS:\n\n"
         "  [cyan]mkdir -p ~/esp && cd ~/esp[/cyan]\n"
         "  [cyan]git clone --recursive https://github.com/espressif/esp-idf.git -b v6.0.1[/cyan]\n"
         "  [cyan]cd esp-idf && ./install.sh esp32s3[/cyan]\n"
         "  [cyan]source ~/esp/esp-idf/export.sh[/cyan]\n\n"
         "Then save the path so dbt finds it automatically:\n"
         "  [cyan]echo ~/esp/esp-idf > .duneos_idf[/cyan]\n\n"
         "[dim]Full guide: https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32s3/get-started/[/dim]",
         "✗ ESP-IDF v6.0.x not found.\n\n"
         "DuneOS requires ESP-IDF v6.0.1 (other versions are not supported).\n\n"
         "Install:\n"
         "  mkdir -p ~/esp && cd ~/esp\n"
         "  git clone --recursive https://github.com/espressif/esp-idf.git -b v6.0.1\n"
         "  cd esp-idf && ./install.sh esp32s3\n"
         "  source ~/esp/esp-idf/export.sh\n\n"
         "Then save the path:\n"
         "  echo ~/esp/esp-idf > .duneos_idf\n")
    return False


def write_marker(idf_root: Path) -> None:
    _IDF_FILE.write_text(str(idf_root) + "\n")
