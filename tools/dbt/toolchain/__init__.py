import sys
from importlib import import_module

# The plugin interface, enforced (ADR 065). Each entry is (member, parameters): None for
# a data member, a tuple of parameter names for a callable (the plugin may add trailing
# optional ones). `check_plugin` and `load_plugin` refuse a plugin that lacks one by name;
# the module docstring below is generated from this tuple.
REQUIRED_MEMBERS = (
    ("SDK",                       None),   # matched against board.yaml sdk:
    ("SDK_SLUG",                  None),   # directory and module name: platform/<slug>/
    ("ARCH",                      None),   # supported arch values
    ("TOOLCHAIN_MARKER",          None),   # file name of the saved toolchain root
    ("version",                   ()),
    ("find_toolchain_root",       ()),
    ("write_toolchain_path_marker", ("root",)),
    ("build_env",                 ()),
    ("setup_wizard",              ("console",)),
    ("setup_cmake",               ()),
    ("find_compiler",             ("arch", "cpu")),
    ("cflags",                    ("board_cfg", "tc")),
    ("ldflags",                   ("board_cfg",)),
    ("linker_script",             ("board_dir",)),
    ("build_kernel",              ("board_dir", "build_dir", "port", "sdkconfig", "stream")),
    ("flash_kernel",              ("build_dir", "port", "baud", "reset", "sdkconfig", "stream")),
    ("monitor",                   ("port", "build_dir", "sdkconfig")),
    ("run_qemu",                  ("build_dir", "flash_image", "timeout_s", "consume",
                                   "sdkconfig", "gdb_port", "before_kill", "psram_mb")),
    ("flash_partition",           ("image", "offset", "partition", "port", "baud", "reset")),
    ("read_kernel_version",       ("port", "baud", "app_offset", "reset")),
    ("image_kernel_version",      ("image",)),
)

_MEANING = {
    "SDK": "matched against board.yaml sdk:",
    "SDK_SLUG": "directory and module name: platform/<slug>/, toolchain/<slug>.py",
    "ARCH": "list[str], supported arch values",
    "TOOLCHAIN_MARKER": "file name (repo root) of the saved toolchain root",
    "version": "-> str, the SDK version as a label for prompts",
    "find_toolchain_root": "-> Path | None",
    "write_toolchain_path_marker": "save the root found, where find_toolchain_root looks first",
    "build_env": "-> dict, the environment SDK tools run in",
    "setup_wizard": "-> bool, the toolchain step of `dbt setup`; True when found",
    "setup_cmake": "-> Path, the root CMakeLists.txt's setup file for this SDK",
    "find_compiler": "-> dict {cc, ld, objcopy, readelf, nm}",
    "cflags": "-> list[str]",
    "ldflags": "-> list[str]",
    "linker_script": "-> Path | None",
    "build_kernel": "-> int; `stream(cmd, cwd=, env=) -> int` runs the child for a caller that owns the screen",
    "flash_kernel": "-> int; `reset` non-empty means the plugin's own flasher",
    "monitor": "-> None",
    "run_qemu": "-> (status, returncode)   # ADR 039 — emulator",
    "flash_partition": "-> int, write `image` at `offset`; `partition` names it in messages",
    "read_kernel_version": "-> str | None, the kernel on the device, from its app partition at `app_offset`",
    "image_kernel_version": "-> str | None, the version recorded in a built kernel image",
}


def _signature(name, params):
    return name if params is None else f"{name}({', '.join(params)})"


def _contract_doc():
    return "\n".join(f"    {_signature(n, p):<86}{_MEANING[n]}" for n, p in REQUIRED_MEMBERS)


__doc__ = """Toolchain plugin system for dbt.

Each SDK family is a plugin module in this directory:
  esp_idf.py   → sdk: esp-idf  (Xtensa + RISC-V ESP32 families)
  pico_sdk.py  → sdk: pico-sdk (RP2040, Phase 23)
  ...

Usage:
    from .toolchain import get_board_plugin
    plugin, arch, cpu, board_cfg = get_board_plugin()
    tc    = plugin.find_compiler(arch, cpu)
    flags = plugin.cflags(board_cfg, tc)

Plugin interface (REQUIRED_MEMBERS; each plugin module must export):
""" + _contract_doc() + "\n"


def check_plugin(module):
    """Problems of `module` against REQUIRED_MEMBERS, one line each ([] when it conforms).

    A missing member is named; a callable must carry the documented parameter names,
    in order, and may add trailing ones with defaults.
    """
    import inspect
    problems = []
    for name, params in REQUIRED_MEMBERS:
        if not hasattr(module, name):
            problems.append(f"missing member: {name}")
            continue
        member = getattr(module, name)
        if params is None:
            continue
        if not callable(member):
            problems.append(f"{name} must be callable")
            continue
        try:
            got = tuple(inspect.signature(member).parameters)
        except (TypeError, ValueError):
            continue
        if got[:len(params)] != params:
            problems.append(f"{name} takes {got}, the contract says {params}")
    return problems


try:
    import yaml as _yaml
    _HAVE_YAML = True
except ImportError:
    _HAVE_YAML = False


def _board_yaml_path(board_name: str):
    from .. import constants
    # Support both flat (boards/<name>.yaml) and nested (boards/<name>/board.yaml) layouts
    for yaml_path in (
        constants.DUNEOS_ROOT / "boards" / board_name / "board.yaml",
        constants.DUNEOS_ROOT / "boards" / f"{board_name}.yaml",
    ):
        if yaml_path.exists():
            return yaml_path
    return None


def _read_board_yaml(board_name: str) -> dict:
    yaml_path = _board_yaml_path(board_name)
    if yaml_path is None:
        return {}

    if _HAVE_YAML:
        # Board YAMLs contain UTF-8 comments — don't depend on the Windows
        # locale codepage (cp1252 rejects some UTF-8 continuation bytes).
        with open(yaml_path, encoding="utf-8") as f:
            return _yaml.safe_load(f) or {}

    # Fallback without PyYAML: parse only the fields we need
    board: dict = {}
    for line in yaml_path.read_text().splitlines():
        s = line.strip()
        for key in ("arch", "sdk", "cpu", "name"):
            if s.startswith(f"{key}:") and key not in board:
                board[key] = s.split(":", 1)[1].strip().strip('"\'')
    return {"board": board}


def load_plugin(sdk: str):
    """Return the plugin module for a given sdk name.

    sdk="esp-idf" → loads toolchain/esp_idf.py
    sdk="pico-sdk" → loads toolchain/pico_sdk.py
    """
    module_name = sdk.replace("-", "_")
    try:
        module = import_module(f".{module_name}", package=__name__)
    except ModuleNotFoundError:
        raise SystemExit(
            f"ERROR: no toolchain plugin for sdk={sdk!r}.\n"
            f"Expected: tools/dbt/toolchain/{module_name}.py\n"
            "To add a new SDK family, create that file implementing the plugin interface."
        )
    problems = check_plugin(module)
    if problems:
        raise SystemExit(
            f"ERROR: toolchain plugin {module_name}.py does not implement the plugin "
            "interface (tools/dbt/toolchain/__init__.py REQUIRED_MEMBERS):\n  "
            + "\n  ".join(problems))
    return module


def drive_plugin(board_name: str):
    """The plugin of a board that is written through its boot drive, None for one with a serial flasher."""
    if _board_yaml_path(board_name) is None:
        return None
    plugin = load_plugin((_read_board_yaml(board_name).get("board") or {}).get("sdk", "esp-idf"))
    return plugin if getattr(plugin, "FLASHES_BY_DRIVE", False) else None


def get_board_plugin():
    """Return (plugin, arch, cpu, board_cfg) for the active board.

    Reads .duneos_board → boards/<board>/board.yaml → dispatches to plugin.
    Falls back to sdk=esp-idf / arch=xtensa-esp32s3 for boards without those fields.
    """
    from .. import constants
    from ..constants import RISCV_CPUS

    board_file = constants.DUNEOS_ROOT / ".duneos_board"
    text = board_file.read_text().strip() if board_file.exists() else ""
    board_name = text.splitlines()[0].strip() if text else ""

    # stderr only: nine commands call this, and some have their stdout parsed.
    if not board_name:
        print(f"WARNING: {board_file} is absent or empty — no board selected, "
              "so no board capabilities are available (defaulting to esp32s3).",
              file=sys.stderr)
        board_cfg = {}
    elif _board_yaml_path(board_name) is None:
        print(f"WARNING: board '{board_name}' named in .duneos_board has no "
              f"boards/{board_name}/board.yaml — no board capabilities are "
              "available (defaulting to esp32s3).", file=sys.stderr)
        board_cfg = {}
    else:
        board_cfg = _read_board_yaml(board_name)
    b = board_cfg.get("board", {})

    cpu  = b.get("cpu", "esp32s3")
    sdk  = b.get("sdk", "esp-idf")

    _XTENSA_CPU_ARCH = {
        "esp32s3": "xtensa-esp32s3",
        "esp32s2": "xtensa-esp32s2",
        "esp32":   "xtensa-esp32",
    }
    arch = b.get("arch") or (
        "riscv32" if cpu in RISCV_CPUS
        else _XTENSA_CPU_ARCH.get(cpu, "xtensa-esp32s3")
    )

    # Ensure arch/cpu are present in board_cfg so plugins can rely on them
    board_cfg.setdefault("board", {})
    board_cfg["board"].setdefault("arch", arch)
    board_cfg["board"].setdefault("cpu",  cpu)

    return load_plugin(sdk), arch, cpu, board_cfg
