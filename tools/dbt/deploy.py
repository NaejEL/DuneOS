import sys
from pathlib import Path

from .constants import APP_BUILD_DIR, APP_ELF_NAME, DUNEOS_ROOT
from .manifest import SHARE, DataError, load_manifest, resolve_data
from .sdtarget import DirTarget, Target
from . import board_record, requires


def as_target(sd) -> Target:
    return sd if isinstance(sd, Target) else DirTarget(Path(sd))


def _deploy_data(target: Target, manifest: dict, files) -> bool:
    """Put an app's data files on the card under share/<app>/, then remove the files
    a previous deploy recorded for the app that this one no longer ships. False when
    a file failed to send."""
    app = manifest["name"]
    ok = True
    keep = set()
    for src, rel in files:
        dest = f"{SHARE}/{app}/{rel}"
        keep.add(dest)
        target.ensure_dir(dest.rpartition("/")[0])
        if target.put_file(dest, src) == "failed":
            ok = False
    if files:
        print(f"  ->  {target.display(f'{SHARE}/{app}')}  ({len(files)} data file(s))")
    target.sweep_app(app, keep)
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

    try:
        files = resolve_data(app_dir, manifest)
    except DataError as e:
        print(f"  ERROR: {e}", file=sys.stderr)
        return False

    subdir   = "bin" if is_bin else "apps"
    rel = f"{subdir}/{manifest['name']}.dap"
    target.ensure_dir(subdir)
    if target.put_file(rel, elf) == "failed":
        return False
    print(f"  ->  {target.display(rel)}")

    # No icon file travels with the .dap: its icon_svg is in the manifest, and the
    # launcher's miss starts iconcache, which renders it into the SD icon cache.
    data_ok = _deploy_data(target, manifest, files)

    if target_board:
        requires.warn_unmet(manifest, target_board,
                            requires.load_board_cfg(target_board, DUNEOS_ROOT))

    return data_ok
