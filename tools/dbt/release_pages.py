"""
release_pages — lay the newest published release out under `site/flash/` for
the MkDocs build (RELEASE-02).

ESP Web Tools fetches the manifest and the image from the browser, and GitHub
Release asset URLs redirect without CORS headers, so the files are served from
Pages itself. Selection and layout are pure functions over `gh` JSON; the two
`gh` calls sit behind arguments and are replaced in tests.

    PYTHONPATH=tools python -m dbt.release_pages --site site
"""

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path
from typing import Callable

from .constants import DUNEOS_ROOT
from .release import PAGES_FILES, ReleaseError, image_name, release_asset_names, release_profiles

_TAG_RE = re.compile(r"^v(\d+)\.(\d+)\.(\d+)$")


class MissingAsset(ReleaseError):
    """A release lacks an asset a board needs."""


def _version_key(tag: str):
    m = _TAG_RE.match(tag)
    return tuple(int(g) for g in m.groups()) if m else None


def select_release(releases: list[dict]) -> dict | None:
    """The newest non-draft release by version, pre-releases included."""
    best, best_key = None, None
    for rel in releases:
        key = _version_key(rel.get("tagName", ""))
        if rel.get("isDraft") or key is None:
            continue
        if best_key is None or key > best_key:
            best, best_key = rel, key
    return best


def pages_layout(release: dict, boards: list[str]) -> list[tuple[str, str]]:
    """`(release asset name, path under the site root)` for every board."""
    tag = release["tagName"]
    if _version_key(tag) is None:
        raise ReleaseError(f"release tag '{tag}' is not vX.Y.Z")
    version = tag[1:]
    have = {a["name"] for a in release.get("assets", [])}
    layout: list[tuple[str, str]] = []
    for board in boards:
        names = release_asset_names(board, version)
        for role, asset in names.items():
            if asset not in have:
                raise MissingAsset(
                    f"release {tag} has no asset '{asset}' for board '{board}'")
        layout.append((names["image"], f"flash/{board}/{image_name(board, version)}"))
        for role, page_file in PAGES_FILES.items():
            layout.append((names[role], f"flash/{board}/{page_file}"))
    return layout


def _gh(*args: str) -> str:
    return subprocess.run(["gh", *args], check=True, capture_output=True,
                          text=True).stdout


def gh_list_releases(repo: str) -> list[dict]:
    return json.loads(_gh("release", "list", "--repo", repo, "--limit", "200",
                          "--json", "tagName,isDraft,isPrerelease"))


def gh_view_release(repo: str, tag: str) -> dict:
    return json.loads(_gh("release", "view", tag, "--repo", repo,
                          "--json", "tagName,isDraft,isPrerelease,assets"))


def gh_download(repo: str, tag: str, asset: str, dest: Path) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    _gh("release", "download", tag, "--repo", repo, "--pattern", asset,
        "--output", str(dest), "--clobber")


def main(argv=None, *,
         list_releases: Callable[[str], list[dict]] = gh_list_releases,
         view_release: Callable[[str, str], dict] = gh_view_release,
         download: Callable[[str, str, str, Path], None] = gh_download,
         profiles_root: Path = DUNEOS_ROOT / "profiles") -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    parser.add_argument("--site", type=Path, required=True)
    parser.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY"))
    args = parser.parse_args(argv)
    if not args.repo:
        print("release_pages: no --repo and GITHUB_REPOSITORY is unset", file=sys.stderr)
        return 1

    newest = select_release(list_releases(args.repo))
    if newest is None:
        print("release_pages: no published release, nothing to lay out")
        return 0
    boards = [board for _profile, board in release_profiles(profiles_root)]
    try:
        layout = pages_layout(view_release(args.repo, newest["tagName"]), boards)
    except ReleaseError as exc:
        print(f"release_pages: {exc}", file=sys.stderr)
        return 1
    for asset, rel in layout:
        download(args.repo, newest["tagName"], asset, args.site / rel)
        print(f"  {rel}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
