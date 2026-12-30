"""Tracked profiles as the tests read them: from the git index, group references
spliced in by the same expansion `dbt system` uses (LEG-38: never the working tree)."""

import atexit
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import profile_groups  # noqa: E402

_ROOT: list[Path] = []
_CACHE: dict = {}


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          text=True, check=True).stdout


def tracked_groups_root() -> Path:
    """A directory whose profiles/groups/ holds the groups of the index."""
    if not _ROOT:
        root = Path(tempfile.mkdtemp(prefix="dbt-groups-"))
        atexit.register(shutil.rmtree, root, ignore_errors=True)
        groups = root / "profiles" / "groups"
        groups.mkdir(parents=True)
        for line in _git("ls-files", "-s", "profiles/groups/*.yaml").splitlines():
            meta, path = line.split("\t")
            (groups / Path(path).name).write_text(_git("cat-file", "blob", meta.split()[1]),
                                                  encoding="utf-8")
        _ROOT.append(root)
    return _ROOT[0]


def _tracked_manifests() -> dict[str, dict]:
    if "manifests" not in _CACHE:
        found = {}
        for line in _git("ls-files", "-s", "apps/*duneos.yaml").splitlines():
            meta, path = line.split("\t")
            if Path(path).name != "duneos.yaml":
                continue
            doc = yaml.safe_load(_git("cat-file", "blob", meta.split()[1])) or {}
            if isinstance(doc, dict) and doc.get("name"):
                found[doc["name"]] = doc
        _CACHE["manifests"] = found
    return _CACHE["manifests"]


def _unusable_for(board: str):
    from dbt.capabilities import unavailable
    try:
        board_cfg = yaml.safe_load(_git("show", f":boards/{board}/board.yaml")) or {}
    except subprocess.CalledProcessError:
        return None
    manifests = _tracked_manifests()

    def unusable(app: str):
        m = manifests.get(app)
        if m is None:
            return None
        return unavailable(m.get("capabilities"), board_cfg, m.get("optional_capabilities"))
    return unusable


def _lacks_for(board: str):
    from dbt.capabilities import unavailable
    try:
        board_cfg = yaml.safe_load(_git("show", f":boards/{board}/board.yaml")) or {}
    except subprocess.CalledProcessError:
        return None
    return lambda caps: unavailable(caps, board_cfg)


def expand_doc(doc: dict, root: Path | None = None) -> dict:
    """`doc` (a parsed profile.yaml) with apps_flash and apps_sd expanded as
    `dbt system` does: groups spliced in place, `when:` members the board lacks left
    out, an app in both lists kept in apps_flash only. Groups and board data come
    from the git index unless `root` names a directory holding profiles/groups/."""
    root = root or tracked_groups_root()
    name = doc.get("name", "?")
    unusable = _unusable_for(doc["board"]) if doc.get("board") else None
    lacks = _lacks_for(doc["board"]) if doc.get("board") else None
    flash = profile_groups.expand_list(doc.get("apps_flash") or [], root, name,
                                       "apps_flash", unusable, lacks)
    sd = profile_groups.expand_list(doc.get("apps_sd") or [], root, name,
                                    "apps_sd", unusable, lacks)
    assert not (flash.errors or sd.errors), flash.errors + sd.errors
    out = dict(doc)
    out["apps_flash"] = flash.names
    out["apps_sd"] = sd.names
    if flash.has_group or sd.has_group:
        out["apps_sd"] = [a for a in sd.names if a not in set(flash.names)]
    return out


def tracked_profile(name: str) -> dict:
    return expand_doc(yaml.safe_load(_git("show", f":profiles/{name}/profile.yaml")) or {})
