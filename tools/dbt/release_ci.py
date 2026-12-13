"""
release_ci — the small steps `.github/workflows/release.yml` runs.

Runs without a toolchain, from a plain runner:

    PYTHONPATH=tools python -m dbt.release_ci <check|matrix|prerelease|notes|stage>
"""

import argparse
import json
import sys
from pathlib import Path

from . import release
from .constants import DUNEOS_ROOT


def _abi() -> str:
    return release.ABI_HEADER.read_text(encoding="utf-8")


def _changelog() -> str:
    return release.CHANGELOG.read_text(encoding="utf-8")


def _boards() -> list[str]:
    return [board for _p, board in release.release_profiles(DUNEOS_ROOT / "profiles")]


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("check", help="tag against version and changelog, no build")
    p.add_argument("--tag", required=True)
    p = sub.add_parser("matrix", help="the release profiles as a matrix")
    p.add_argument("--github-output", type=Path, default=None)
    sub.add_parser("prerelease", help="print --prerelease when the version needs it")
    p = sub.add_parser("notes", help="write the CHANGELOG section of this version")
    p.add_argument("--out", type=Path, required=True)
    p = sub.add_parser("stage", help="flat release asset names from the build artefacts")
    p.add_argument("--artifacts", type=Path, required=True)
    p.add_argument("--dest", type=Path, required=True)
    args = parser.parse_args(argv)

    try:
        if args.cmd == "check":
            print(f"release check passed: v{release.check_release(args.tag, _abi(), _changelog())}")
        elif args.cmd == "matrix":
            include = [{"profile": p, "board": b}
                       for p, b in release.release_profiles(DUNEOS_ROOT / "profiles")]
            if not include:
                raise release.ReleaseError("no *-release profile in profiles/")
            line = "matrix=" + json.dumps({"include": include}, separators=(",", ":"))
            print(line)
            if args.github_output:
                with args.github_output.open("a", encoding="utf-8") as handle:
                    handle.write(line + "\n")
        elif args.cmd == "prerelease":
            if release.is_prerelease(release.read_version(_abi())):
                print("--prerelease")
        elif args.cmd == "notes":
            args.out.write_text(
                release.release_notes(_changelog(), release.read_version(_abi())),
                encoding="utf-8")
        else:
            for path in release.stage_assets(args.artifacts, args.dest, _boards(),
                                             release.read_version(_abi())):
                print(path.name)
    except release.ReleaseError as exc:
        print(f"release_ci: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
