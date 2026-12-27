"""
release_pages — lay every published release out under `site/flash/` for the
MkDocs build (RELEASE-02, RELEASE-03).

ESP Web Tools fetches the manifest and the image from the browser, and GitHub
Release asset URLs redirect without CORS headers, so the files are served from
Pages itself. Layout and index are pure functions over `gh` JSON; the `gh`
calls sit behind arguments and are replaced in tests.

    flash/<version>/<board>/{manifest.json, manifest-update.json, image, sd.zip, SHA256SUMS}
    flash/<board>/...        aliases of the newest release
    flash/index.json         what the flash page reads

    PYTHONPATH=tools python -m dbt.release_pages --site site
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Callable

from .constants import DUNEOS_ROOT
from .release import (CHIP_FAMILIES, PAGES_FILES, ReleaseError, image_name,
                      release_asset_names, release_profiles)

_TAG_RE = re.compile(r"^v(\d+)\.(\d+)\.(\d+)$")

# Display name and one-line note per board; a board not listed shows its id.
BOARD_INFO = {
    "m5stack-cardputer": (
        "M5Stack CardPuter",
        "Put it in ROM download mode first: hold BOOT (G0), tap RESET, then "
        "release BOOT, or type \"reboot download\" in the DuneOS shell.",
    ),
    "lilygo-t-embed-cc1101": (
        "LilyGo T-Embed CC1101",
        "Put it in ROM download mode first: type \"reboot download\" in the "
        "DuneOS shell, or hold the knob (BOOT) while the board resets. The "
        "board runs USB OTG, so the browser cannot reset it by itself.",
    ),
}


class MissingAsset(ReleaseError):
    """A release lacks an asset a board needs."""


def _version_key(tag: str):
    m = _TAG_RE.match(tag)
    return tuple(int(g) for g in m.groups()) if m else None


def select_releases(releases: list[dict]) -> list[dict]:
    """Every non-draft vX.Y.Z release, newest version first, pre-releases included."""
    kept = [r for r in releases
            if not r.get("isDraft") and _version_key(r.get("tagName", "")) is not None]
    return sorted(kept, key=lambda r: _version_key(r["tagName"]), reverse=True)


def select_release(releases: list[dict]) -> dict | None:
    """The newest non-draft release by version, pre-releases included."""
    ordered = select_releases(releases)
    return ordered[0] if ordered else None


def pages_layout(release: dict, boards: list[str]) -> list[tuple[str, str]]:
    """`(release asset name, path under the site root)` for every board the
    release carries. A board with none of its assets is skipped; one with only
    some of them is an error. Releases published before RELEASE-04 carry the
    SD zip as `-apps.zip`; it is served under the same `sd.zip` name. The kernel's
    ELF stays on the GitHub Release: the page has no use for it."""
    tag = release["tagName"]
    if _version_key(tag) is None:
        raise ReleaseError(f"release tag '{tag}' is not vX.Y.Z")
    version = tag[1:]
    have = {a["name"] for a in release.get("assets", [])}
    layout: list[tuple[str, str]] = []
    for board in boards:
        names = release_asset_names(board, version)
        del names["elf"]
        legacy_sd = names["sd"][:-len("-sd.zip")] + "-apps.zip"
        if names["sd"] not in have and legacy_sd in have:
            names["sd"] = legacy_sd
        present = [a for a in names.values() if a in have]
        if not present:
            continue
        for asset in names.values():
            if asset not in have:
                raise MissingAsset(
                    f"release {tag} has no asset '{asset}' for board '{board}'")
        base = f"flash/{version}/{board}"
        layout.append((names["image"], f"{base}/{image_name(board, version)}"))
        for role, page_file in PAGES_FILES.items():
            layout.append((names[role], f"{base}/{page_file}"))
    return layout


def board_entry(board: str, boards_root: Path) -> dict:
    name, note = BOARD_INFO.get(board, (board, ""))
    chip = ""
    yaml_path = boards_root / board / "board.yaml"
    if yaml_path.is_file():
        import yaml
        cpu = ((yaml.safe_load(yaml_path.read_text(encoding="utf-8")) or {})
               .get("board") or {}).get("cpu", "")
        chip = CHIP_FAMILIES.get(cpu, "")
    return {"id": board, "name": name, "note": note, "chip": chip}


def build_index(entries: list[tuple[dict, list[str]]], repo: str,
                boards: list[str], boards_root: Path) -> dict:
    """`entries`: `(release JSON with publishedAt, boards it carries)`, newest
    first. URLs are relative to `flash/`, where index.json lives."""
    used = {b for _rel, carried in entries for b in carried}
    versions = []
    for rel, carried in entries:
        tag = rel["tagName"]
        version = tag[1:]
        versions.append({
            "version": version,
            "tag": tag,
            "date": (rel.get("publishedAt") or "")[:10],
            "prerelease": bool(rel.get("isPrerelease")),
            "url": f"https://github.com/{repo}/releases/tag/{tag}",
            "boards": {
                b: {
                    "manifest": f"{version}/{b}/{PAGES_FILES['manifest']}",
                    "manifest_update": f"{version}/{b}/{PAGES_FILES['manifest_update']}",
                    "sd": f"{version}/{b}/{PAGES_FILES['sd']}",
                    "sums": f"{version}/{b}/{PAGES_FILES['sums']}",
                } for b in carried
            },
        })
    return {"boards": [board_entry(b, boards_root) for b in boards if b in used],
            "versions": versions}


def copy_aliases(site: Path, version: str, boards: list[str]) -> list[str]:
    """`flash/<board>/…` as a copy of the newest release, for links already shared."""
    done = []
    for board in boards:
        src = site / "flash" / version / board
        for f in sorted(p for p in src.iterdir() if p.is_file()):
            dest = site / "flash" / board / f.name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(f, dest)
            done.append(f"flash/{board}/{f.name}")
    return done


def _gh(*args: str) -> str:
    return subprocess.run(["gh", *args], check=True, capture_output=True,
                          text=True).stdout


def gh_list_releases(repo: str) -> list[dict]:
    return json.loads(_gh("release", "list", "--repo", repo, "--limit", "200",
                          "--json", "tagName,isDraft,isPrerelease,publishedAt"))


def gh_view_release(repo: str, tag: str) -> dict:
    return json.loads(_gh("release", "view", tag, "--repo", repo,
                          "--json", "tagName,isDraft,isPrerelease,publishedAt,assets"))


def gh_download(repo: str, tag: str, asset: str, dest: Path) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    _gh("release", "download", tag, "--repo", repo, "--pattern", asset,
        "--output", str(dest), "--clobber")


def _tree_size(root: Path) -> int:
    return sum(p.stat().st_size for p in root.rglob("*") if p.is_file())


def main(argv=None, *,
         list_releases: Callable[[str], list[dict]] = gh_list_releases,
         view_release: Callable[[str, str], dict] = gh_view_release,
         download: Callable[[str, str, str, Path], None] = gh_download,
         profiles_root: Path = DUNEOS_ROOT / "profiles",
         boards_root: Path = DUNEOS_ROOT / "boards") -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    parser.add_argument("--site", type=Path, required=True)
    parser.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY"))
    args = parser.parse_args(argv)
    if not args.repo:
        print("release_pages: no --repo and GITHUB_REPOSITORY is unset", file=sys.stderr)
        return 1

    published = select_releases(list_releases(args.repo))
    boards = [board for _profile, board in release_profiles(profiles_root)]
    entries: list[tuple[dict, list[str]]] = []
    try:
        for listed in published:
            full = view_release(args.repo, listed["tagName"])
            full.setdefault("publishedAt", listed.get("publishedAt"))
            full.setdefault("isPrerelease", listed.get("isPrerelease"))
            layout = pages_layout(full, boards)
            carried = [b for b in boards
                       if any(rel.startswith(f"flash/{full['tagName'][1:]}/{b}/")
                              for _a, rel in layout)]
            if not carried:
                continue
            for asset, rel in layout:
                download(args.repo, full["tagName"], asset, args.site / rel)
                print(f"  {rel}")
            entries.append((full, carried))
    except ReleaseError as exc:
        print(f"release_pages: {exc}", file=sys.stderr)
        return 1

    if entries:
        newest, carried = entries[0]
        for rel in copy_aliases(args.site, newest["tagName"][1:], carried):
            print(f"  {rel}")
    index = build_index(entries, args.repo, boards, boards_root)
    index_path = args.site / "flash" / "index.json"
    index_path.parent.mkdir(parents=True, exist_ok=True)
    index_path.write_text(json.dumps(index, indent=2) + "\n", encoding="utf-8")
    print(f"release_pages: {len(entries)} release(s), "
          f"{_tree_size(args.site / 'flash')} bytes under flash/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
