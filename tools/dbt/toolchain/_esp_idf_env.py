"""ESP-IDF locating and environment: the part of the ESP-IDF plugin that used to sit in
setup.py (ADR 065). Only toolchain/esp_idf.py and the wizard below use it; everything
else reaches ESP-IDF through the plugin. Named with a leading underscore so the plugin
loader never mistakes it for an SDK.
"""
import os
import platform
import re
import subprocess
import sys
from pathlib import Path

from ..constants import DUNEOS_ROOT

MARKER_FILE = ".duneos_idf"                  # user-saved IDF root (gitignored)
_IDF_FILE   = DUNEOS_ROOT / MARKER_FILE


IDF_REQUIRED = (6, 1)            # major, minor: any 6.1.x, no other line
IDF_REQUIRED_LABEL = "v6.1.1"     # the release DuneOS is built and tested on


def idf_version(idf_root: Path) -> tuple[int, int, int] | None:
    """The (major, minor, patch) of the ESP-IDF tree at idf_root, or None when unreadable."""
    vcmake = idf_root / "tools" / "cmake" / "version.cmake"
    if vcmake.exists():
        found: dict[str, int] = {}
        for line in vcmake.read_text().splitlines():
            for key in ("MAJOR", "MINOR", "PATCH"):
                if f"IDF_VERSION_{key}" in line and key not in found:
                    try:
                        found[key] = int(line.split()[-1].rstrip(")"))
                    except (ValueError, IndexError):
                        pass
        if "MAJOR" in found and "MINOR" in found:
            return found["MAJOR"], found["MINOR"], found.get("PATCH", 0)
    version_file = idf_root / "version.txt"
    if version_file.exists():
        m = re.match(r"v?(\d+)\.(\d+)(?:\.(\d+))?", version_file.read_text().strip())
        if m:
            return int(m[1]), int(m[2]), int(m[3] or 0)
    return None


def _check_idf_version(idf_root: Path) -> bool:
    """True if the IDF at idf_root is a 6.1.x tree. An unreadable version is refused."""
    v = idf_version(idf_root)
    return v is not None and v[:2] == IDF_REQUIRED


def version_problem(idf_root: Path) -> str:
    """The refusal for a tree that is not 6.1.x, naming the version found."""
    v = idf_version(idf_root)
    found = "v%d.%d.%d" % v if v else "an unreadable version"
    return (f"ESP-IDF {IDF_REQUIRED_LABEL} is required (any 6.1.x); {idf_root} is {found}.")


def _candidate_roots() -> list[Path]:
    """Every place an ESP-IDF tree may sit, most specific first (no version filter)."""
    found: list[Path] = []
    if _IDF_FILE.exists():
        found.append(Path(_IDF_FILE.read_text().strip()))
    idf_env = os.environ.get("IDF_PATH")
    if idf_env:
        found.append(Path(idf_env))

    #    ~/esp/esp-idf              (direct clone)
    #    ~/esp/v6.1.1/esp-idf       (version-prefixed)
    #    ~/.espressif/v6.1.1/esp-idf   (installer layout)
    #    C:/Espressif/frameworks/esp-idf-v6.1.1  (Windows installer)
    if platform.system() == "Windows":
        search_bases = [
            Path("C:/Espressif/frameworks"),
            Path(os.environ.get("USERPROFILE", "C:/Users")) / ".espressif" / "frameworks",
            Path("C:/esp"),
        ]
    else:
        home = Path.home()
        search_bases = [home / ".espressif", home / "esp", Path("/opt/espressif")]

    for base in search_bases:
        if not base.exists():
            continue
        for name in ["esp-idf"] + [d.name for d in sorted(base.glob("esp-idf*"), reverse=True)]:
            found.append(base / name)
        for version_dir in sorted(base.glob("v*"), reverse=True):
            if version_dir.is_dir():
                found.append(version_dir / "esp-idf")
    return found


def _is_idf_tree(p: Path) -> bool:
    return (p / "tools" / "idf.py").exists()


def find_idf_root() -> Path | None:
    """Locate the ESP-IDF 6.1.x root: .duneos_idf, IDF_PATH, then the known install
    locations. A tree of any other version is never returned."""
    for p in _candidate_roots():
        if _is_idf_tree(p) and _check_idf_version(p):
            return p
    return None


def find_idf_root_of(needed: str) -> Path | None:
    """A tree of exactly this version ("6.0.1"), wherever it sits: the companion firmware
    keeps the ESP-IDF its lock file records, whatever the repository builds with."""
    for p in _candidate_roots():
        if _is_idf_tree(p) and idf_version(p) is not None and "%d.%d.%d" % idf_version(p) == needed:
            return p
    return None


def explain_missing() -> str:
    """Why find_idf_root found nothing: the wrong-version trees that were seen."""
    seen: list[str] = []
    for p in _candidate_roots():
        if _is_idf_tree(p) and not _check_idf_version(p) and str(p) not in seen:
            seen.append(str(p))
    if not seen:
        return f"ESP-IDF {IDF_REQUIRED_LABEL} not found."
    return "\n".join(version_problem(Path(p)) for p in seen)


def find_idf_activate_script(idf_root: Path) -> Path | None:
    """The installer's activation script for exactly this tree, or None.

    Installer layout: ~/.espressif/v6.1.1/esp-idf -> ~/.espressif/tools/activate_idf_v6.1.1.sh.
    The script of another version is never used: it would put another toolchain on PATH.
    """
    version_dir = idf_root.parent
    tools_dir   = version_dir.parent / "tools"
    candidate   = tools_dir / f"activate_idf_{version_dir.name}.sh"
    return candidate if candidate.exists() else None


def idf_tools_path(idf_root: Path | None = None) -> Path:
    """The tools directory of a git-clone install: IDF_TOOLS_PATH, then a
    ~/.espressif-<x.y.z> directory of the version the tree says it is (a second ESP-IDF
    next to the first, each with its own tools), then ~/.espressif (the installer's
    default)."""
    env = os.environ.get("IDF_TOOLS_PATH")
    if env:
        return Path(env)
    if idf_root is not None:
        version = idf_version(idf_root)
        if version:
            versioned = Path.home() / (".espressif-%d.%d.%d" % version)
            if versioned.is_dir():
                return versioned
    return Path.home() / ".espressif"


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


def _parse_key_values(text: str) -> dict:
    env: dict = {}
    for line in text.splitlines():
        if "=" not in line:
            continue
        key, _, val = line.partition("=")
        env[key.strip()] = val.strip()
    return env


def _activation_env(idf_root: Path) -> dict:
    """The environment of an activated install, without sourcing export.sh.

    1. The installer's activate_idf_<this version>.sh, when it exists.
    2. A git clone: `idf_tools.py export` against the tools directory (IDF_TOOLS_PATH,
       ~/.espressif-<version> or ~/.espressif). Nothing is written outside the repository.
    3. The caller's own environment (export.sh already sourced).
    """
    script = find_idf_activate_script(idf_root)
    if script:
        try:
            result = subprocess.run(
                ["bash", str(script), "-e"],
                capture_output=True, text=True, timeout=10,
            )
        except Exception:
            result = None
        if result is not None and result.returncode == 0:
            env       = os.environ.copy()
            tool_path = ""
            for key, val in _parse_key_values(result.stdout).items():
                if key == "PATH":
                    tool_path = val
                elif key != "SYSTEM_PATH":
                    env[key] = val
            if tool_path:
                env["PATH"] = tool_path + ":" + os.environ.get("PATH", "")
            return env
        return os.environ.copy()

    tools = idf_tools_path(idf_root)
    idf_tools = idf_root / "tools" / "idf_tools.py"
    if not idf_tools.exists() or not tools.is_dir():
        return os.environ.copy()
    probe = os.environ.copy()
    probe["IDF_TOOLS_PATH"] = str(tools)
    probe["IDF_PATH"] = str(idf_root)
    probe["IDF_DEACTIVATE_FILE_PATH"] = os.devnull
    try:
        result = subprocess.run(
            [sys.executable, str(idf_tools), "export", "--format", "key-value"],
            capture_output=True, text=True, timeout=60, env=probe,
        )
    except Exception:
        return os.environ.copy()
    if result.returncode != 0:
        return os.environ.copy()
    env = os.environ.copy()
    env["IDF_TOOLS_PATH"] = str(tools)
    env["IDF_PATH"] = str(idf_root)
    for key, val in _parse_key_values(result.stdout).items():
        if key == "PATH":
            env["PATH"] = val.replace("$PATH", os.environ.get("PATH", ""))
        elif key != "IDF_DEACTIVATE_FILE_PATH":
            env[key] = val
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
         "[red]✗ " + explain_missing().replace("\n", "\n  ") + "[/red]\n\n"
         "[bold]DuneOS requires ESP-IDF v6.1.1[/bold] (other versions are not supported).\n\n"
         "Install on Linux / macOS:\n\n"
         "  [cyan]mkdir -p ~/esp && cd ~/esp[/cyan]\n"
         "  [cyan]git clone --recursive https://github.com/espressif/esp-idf.git -b v6.1.1[/cyan]\n"
         "  [cyan]cd esp-idf && ./install.sh esp32s3[/cyan]\n"
         "  [cyan]source ~/esp/esp-idf/export.sh[/cyan]\n\n"
         "Then save the path so dbt finds it automatically:\n"
         "  [cyan]echo ~/esp/esp-idf > .duneos_idf[/cyan]\n\n"
         "[dim]Full guide: https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s3/get-started/[/dim]",
         "✗ " + explain_missing() + "\n\n"
         "DuneOS requires ESP-IDF v6.1.1 (other versions are not supported).\n\n"
         "Install:\n"
         "  mkdir -p ~/esp && cd ~/esp\n"
         "  git clone --recursive https://github.com/espressif/esp-idf.git -b v6.1.1\n"
         "  cd esp-idf && ./install.sh esp32s3\n"
         "  source ~/esp/esp-idf/export.sh\n\n"
         "Then save the path:\n"
         "  echo ~/esp/esp-idf > .duneos_idf\n")
    return False


def write_marker(idf_root: Path) -> None:
    _IDF_FILE.write_text(str(idf_root) + "\n")


_CACHE_IDF_PATH = re.compile(r"^esp-idf_SOURCE_DIR:[A-Z]+=(.*)$", re.MULTILINE)
_SDKCONFIG_IDF = re.compile(r"\(ESP-IDF\)\s+v?(\d+)\.(\d+)")


def stale_build_problem(build_dir: Path, idf_root: Path, sdkconfig: Path | None = None) -> str:
    """The one message for a build directory configured by another ESP-IDF, or "".

    CMake's cache keeps the ESP-IDF source directory it was configured with (esp-idf_SOURCE_DIR) and the sdkconfig header the
    version that wrote it; neither survives a change of tree, so the directory is removed
    by hand rather than rebuilt half-way.
    """
    cache = build_dir / "CMakeCache.txt"
    if cache.exists():
        m = _CACHE_IDF_PATH.search(cache.read_text(errors="replace"))
        # CMake stores the real path; the marker file or IDF_PATH may name a symlink to it.
        if m and m[1].strip() and Path(m[1].strip()).resolve() != idf_root.resolve():
            return (f"{build_dir} was configured with ESP-IDF at {m[1].strip()}, not {idf_root}. "
                    f"Remove it and build again: rm -rf {build_dir}")
    cfg = sdkconfig if sdkconfig is not None else build_dir / "sdkconfig"
    if cfg.exists():
        with cfg.open(errors="replace") as f:
            head = f.read(400)
        m = _SDKCONFIG_IDF.search(head)
        if m and (int(m[1]), int(m[2])) != IDF_REQUIRED:
            return (f"{build_dir} holds a configuration made by ESP-IDF {m[1]}.{m[2]}, "
                    f"not {IDF_REQUIRED_LABEL}. Remove it and build again: rm -rf {build_dir}")
    return ""
