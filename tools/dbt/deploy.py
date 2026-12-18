import glob
import sys
from pathlib import Path

from .constants import APP_BUILD_DIR, APP_ELF_NAME, DUNEOS_ROOT
from .manifest import load_manifest
from .sdtarget import DirTarget, Target
from . import board_record, requires


def as_target(sd) -> Target:
    return sd if isinstance(sd, Target) else DirTarget(Path(sd))


def _deploy_data(app_dir: Path, target: Target, manifest: dict) -> bool:
    """Copy an app's `data:` entries onto the SD card, creating folders. Each
    entry is { src, dst }: src is a file, directory, or glob relative to the app
    dir; dst is a directory relative to the SD root (leading '/' and a 'sd/'
    prefix are tolerated). Lets an app ship runtime data — e.g. i2cscope's
    scenarios → /sd/i2cscope/ — so users don't create folders by hand. False when
    a file failed to send."""
    ok = True
    for entry in manifest.get("data", []):
        if not isinstance(entry, dict):
            continue
        src = str(entry.get("src", "")).strip()
        dst = str(entry.get("dst", "")).strip()
        if not src:
            continue

        rel = dst.lstrip("/")
        if rel.startswith("sd/"):
            rel = rel[3:]
        rel = rel.rstrip("/")
        target.ensure_dir(rel)

        src_path = app_dir / src
        files: list[Path] = []
        if src_path.is_dir():
            files = [f for f in sorted(src_path.iterdir()) if f.is_file()]
        elif src_path.is_file():
            files = [src_path]
        else:
            files = [Path(m) for m in sorted(glob.glob(str(app_dir / src))) if Path(m).is_file()]

        for f in files:
            if target.put_file(f"{rel}/{f.name}" if rel else f.name, f) == "failed":
                ok = False
        if files:
            print(f"  ->  {target.display(rel)}  ({len(files)} file(s) from {src})")
        else:
            print(f"  [warn] data: no files matched '{src}'")
    return ok


def deploy_single(app_dir: Path, sd_path, is_bin: bool,
                  board: str | None = None) -> bool:
    """Copy one built app onto sd_path, a directory or a Target. `board` is the
    target the card goes into, for the requires warning (ADR 045); None means the
    active board."""
    target = as_target(sd_path)
    elf = app_dir / APP_BUILD_DIR / APP_ELF_NAME
    if not elf.exists():
        print(f"  ERROR: {elf} not found — was build successful?", file=sys.stderr)
        return False

    try:
        manifest = load_manifest(app_dir)
    except SystemExit as e:
        print(f"  ERROR: {e}", file=sys.stderr)
        return False

    target_board = board or requires.active_board(DUNEOS_ROOT)
    if target_board:
        found = board_record.mismatches([(manifest["name"], app_dir)], target_board)
        if found:
            print("  " + board_record.refusal(
                found, target_board,
                f"dbt build, from {app_dir}").replace("\n", "\n  "), file=sys.stderr)
            return False

    subdir   = "bin" if is_bin else "apps"
    rel = f"{subdir}/{manifest['name']}.dap"
    target.ensure_dir(subdir)
    if target.put_file(rel, elf) == "failed":
        return False
    print(f"  ->  {target.display(rel)}")

    # No icon file travels with the .dap: its icon_svg is in the manifest, and the
    # launcher's miss starts iconcache, which renders it into the SD icon cache.
    data_ok = _deploy_data(app_dir, target, manifest)

    if target_board:
        requires.warn_unmet(manifest, target_board,
                            requires.load_board_cfg(target_board, DUNEOS_ROOT))

    return data_ok
