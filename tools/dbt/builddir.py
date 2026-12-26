"""One kernel build directory, and one sdkconfig, per board.

Every kernel consumer resolves its paths here: a build directory only ever
configured for one board never meets another board's cached Kconfig.
"""
from pathlib import Path

from . import constants


def kernel_build_dir(board: str, variant: str | None = None) -> Path:
    name = f"build-{board}" + (f".{variant}" if variant else "")
    return constants.DUNEOS_ROOT / name


def board_of(build_dir: Path) -> str:
    return build_dir.name.removeprefix("build-").split(".")[0]


def kernel_sdkconfig(board: str, variant: str | None = None) -> Path:
    return kernel_build_dir(board, variant) / "sdkconfig"


def legacy_paths() -> list[Path]:
    """Files of the single-directory layout that dbt no longer reads or writes."""
    root = constants.DUNEOS_ROOT
    found = [root / name for name in ("sdkconfig", "sdkconfig.old")
             if (root / name).exists()]
    if (root / "build" / "CMakeCache.txt").exists():
        found.append(root / "build")
    return found


def legacy_notice() -> str | None:
    found = legacy_paths()
    if not found:
        return None
    names = ", ".join(p.name for p in found)
    return (f"  [notice] unused since dbt builds in build-<board>/: {names} "
            "(build/ holds regenerable outputs) - remove with: "
            "rm -rf build sdkconfig sdkconfig.old")
