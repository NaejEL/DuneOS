"""Named app groups for image profiles.

A group is `profiles/groups/<name>.yaml`: a name, a one-line description, an
ordered `members` list of app names (on every board that takes the group) and an
optional `when:` mapping from an app name to the board capabilities it needs (the
app is there only on a board that has them). A profile names one in `apps_flash` or
`apps_sd` with a mapping item, `{group: base, exclude: [edit]}`; the group
is spliced in place, in author order. This module holds the single expansion:
every consumer of a profile's app lists asks it (`apps_flash`, `apps_sd`),
none reads the raw YAML lists.

Importable on its own (no `dbt.system` at import time): `ci_matrix` runs as a
script in CI.
"""

from __future__ import annotations

import json
import sys
from dataclasses import dataclass, field
from pathlib import Path

try:
    import yaml as _yaml
except ImportError:
    sys.exit("ERROR: PyYAML required for profile groups. `pip install pyyaml`.")


GROUP_KEYS = {"group", "exclude"}
LIST_KEYS = ("apps_flash", "apps_sd")


def groups_dir(root: Path) -> Path:
    return Path(root) / "profiles" / "groups"


def _bad(path: Path, field_name: str, why: str):
    sys.exit(f"ERROR: {path}: field '{field_name}' {why}")


def read_group(root: Path, name: str) -> dict | None:
    """The group `name` as {name, description, members, when, excluded, path}, or None when its
    file does not exist. A malformed file exits, naming the file and the field."""
    path = groups_dir(root) / f"{name}.yaml"
    if not path.is_file():
        return None
    try:
        doc = _yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    except _yaml.YAMLError as exc:
        sys.exit(f"ERROR: {path}: not valid YAML: {exc}")
    if not isinstance(doc, dict):
        _bad(path, "name", "is missing: the file must be a mapping")
    gname = doc.get("name")
    if not isinstance(gname, str) or not gname:
        _bad(path, "name", "is missing or not a string")
    if gname != name:
        _bad(path, "name", f"is '{gname}' but the file is named '{name}.yaml'")
    desc = doc.get("description", "")
    if not isinstance(desc, str):
        _bad(path, "description", "must be a string")
    members = doc.get("members")
    if not isinstance(members, list):
        _bad(path, "members", "must be a list of app names")
    seen: set[str] = set()
    for member in members:
        if isinstance(member, dict):
            continue
        if not isinstance(member, str) or not member:
            _bad(path, "members", f"holds {member!r}, which is not an app name")
        if member in seen:
            _bad(path, "members", f"names '{member}' twice")
        seen.add(member)
    when = doc.get("when", {})
    if not isinstance(when, dict) or not all(
            isinstance(k, str) and k and isinstance(v, list) and v
            and all(isinstance(c, str) and c for c in v) for k, v in when.items()):
        _bad(path, "when", "must map an app name to the list of capabilities it needs")
    for app in when:
        if app in seen:
            _bad(path, "when", f"names '{app}', which is also a member")
    left_out = doc.get("excluded", {})
    if not isinstance(left_out, dict) or not all(
            isinstance(k, str) and isinstance(v, str) and v for k, v in left_out.items()):
        _bad(path, "excluded", "must map an app name to the reason it is not a member")
    for app in left_out:
        if app in seen or app in when:
            _bad(path, "excluded", f"names '{app}', which the group places")
    return {"name": gname, "description": desc, "members": list(members),
            "when": {k: list(v) for k, v in when.items()},
            "excluded": dict(left_out), "path": path}


def group_names(root: Path) -> list[str]:
    d = groups_dir(root)
    return sorted(p.stem for p in d.glob("*.yaml")) if d.is_dir() else []


@dataclass
class ListExpansion:
    names: list[str] = field(default_factory=list)
    origin: dict[str, str] = field(default_factory=dict)    # member -> group
    excluded: dict[str, str] = field(default_factory=dict)  # app -> group
    errors: list[str] = field(default_factory=list)
    explicit: list[str] = field(default_factory=list)
    has_group: bool = False


def expand_list(raw, root: Path, profile_name: str, key: str,
                unusable=None, lacks=None) -> ListExpansion:
    """Splice every group reference of one profile list into its place.

    `unusable(app)` returns why a `members:` app cannot run on the board, or None;
    that is an error. `lacks(capabilities)` returns why the board does not have
    them, or None; a `when:` app whose capabilities the board lacks is left out,
    silently, and a call without `lacks` keeps every `when:` app. An explicit
    entry is never filtered here (its refusal is `check_profile`'s hard error)."""
    out = ListExpansion()
    if not isinstance(raw, list):
        return out
    names: list[str] = []
    written = {i for i in raw if isinstance(i, str)}
    for item in raw:
        if isinstance(item, str):
            names.append(item)
            out.explicit.append(item)
            continue
        if not isinstance(item, dict):
            out.errors.append(f"profile '{profile_name}': {key} holds {item!r}, "
                              f"neither an app name nor a {{group: ...}} mapping")
            continue
        out.has_group = True
        extra = sorted(set(item) - GROUP_KEYS)
        gname = item.get("group")
        if extra or not isinstance(gname, str) or not gname:
            out.errors.append(
                f"profile '{profile_name}': {key} entry {item!r} must be "
                f"{{group: <name>}} with an optional `exclude:` list")
            continue
        exclude = item.get("exclude", [])
        if not isinstance(exclude, list) or not all(isinstance(e, str) for e in exclude):
            out.errors.append(f"profile '{profile_name}': group '{gname}' in {key}: "
                              f"`exclude` must be a list of app names")
            continue
        group = read_group(root, gname)
        if group is None:
            out.errors.append(f"profile '{profile_name}': unknown group '{gname}' "
                              f"in {key} (expected profiles/groups/{gname}.yaml)")
            continue
        plain = [m for m in group["members"] if isinstance(m, str)]
        conditional = group["when"]
        for member in group["members"]:
            if isinstance(member, dict):
                out.errors.append(
                    f"profile '{profile_name}': group '{gname}' lists the "
                    f"reference {member!r}: groups do not nest")
        for name in exclude:
            if name not in plain and name not in conditional:
                out.errors.append(
                    f"profile '{profile_name}': group '{gname}' excludes "
                    f"'{name}', which is not a member")
        for member in [*plain, *conditional]:
            if member in exclude:
                out.excluded[member] = gname
                continue
            if member not in written:
                if member in conditional:
                    if lacks and lacks(conditional[member]):
                        out.excluded.setdefault(member, gname)
                        continue
                else:
                    why = unusable(member) if unusable else None
                    if why:
                        out.errors.append(
                            f"profile '{profile_name}': group '{gname}' member "
                            f"'{member}' cannot run on the board: {why}; move it "
                            f"under `when:`")
                        out.excluded.setdefault(member, gname)
                        continue
            names.append(member)
            if member not in written:
                out.origin.setdefault(member, gname)
    out.names = list(dict.fromkeys(names))
    return out


def expanded_names(raw, root: Path) -> list[str]:
    """The app names of one raw list with every group spliced in, no board
    filtering and no error reporting (for `ci_matrix`, which only counts)."""
    return expand_list(raw, root, "?", "apps", None).names


# --- expansion of a whole profile, memoised on the profile dict -----------------

@dataclass
class Expansion:
    flash: ListExpansion
    sd: ListExpansion
    overlap: list[str] = field(default_factory=list)

    @property
    def errors(self) -> list[str]:
        return self.flash.errors + self.sd.errors

    @property
    def groups(self) -> dict[str, str]:
        return {**self.sd.origin, **self.flash.origin}


_MEMO: dict[int, tuple[dict, str, Expansion]] = {}


def _root() -> Path:
    from . import system
    return system.DUNEOS_ROOT


def _board_cfg(profile: dict, root: Path):
    from .capabilities import load_board_yaml
    try:
        return load_board_yaml(root, profile["board"])
    except (SystemExit, Exception):
        return None


def _lacks_for(profile: dict, root: Path):
    from .capabilities import unavailable
    board_cfg = _board_cfg(profile, root)
    if board_cfg is None:
        return None
    return lambda caps: unavailable(caps, board_cfg)


def _unusable_for(profile: dict, root: Path):
    from . import system
    from .capabilities import unavailable
    board_cfg = _board_cfg(profile, root)
    if board_cfg is None:
        return None
    app_map = system._app_map()

    def unusable(app: str):
        path = app_map.get(app)
        if path is None:
            return None
        try:
            m = system.load_manifest(path)
        except SystemExit:
            return None
        return unavailable(m.get("capabilities"), board_cfg,
                           m.get("optional_capabilities"))
    return unusable


def expand_profile(profile: dict) -> Expansion:
    """The expansion of `profile`'s apps_flash and apps_sd. A profile with no
    group reference costs nothing: its lists come back unchanged."""
    raw = {k: profile.get(k, []) for k in LIST_KEYS}
    plain = all(isinstance(i, str) for k in LIST_KEYS
                for i in (raw[k] if isinstance(raw[k], list) else []))
    name = profile.get("name", "?")
    if plain:
        flash = ListExpansion(names=list(dict.fromkeys(raw["apps_flash"] or [])),
                              explicit=list(raw["apps_flash"] or []))
        sd = ListExpansion(names=list(dict.fromkeys(raw["apps_sd"] or [])),
                           explicit=list(raw["apps_sd"] or []))
        return Expansion(flash, sd)
    root = _root()
    sig = json.dumps([raw, profile.get("board"), str(root)], sort_keys=True,
                     default=str)
    hit = _MEMO.get(id(profile))
    if hit and hit[0] is profile and hit[1] == sig:
        return hit[2]
    unusable = _unusable_for(profile, root)
    lacks = _lacks_for(profile, root)
    flash = expand_list(raw["apps_flash"], root, name, "apps_flash", unusable, lacks)
    sd = expand_list(raw["apps_sd"], root, name, "apps_sd", unusable, lacks)
    overlap: list[str] = []
    if flash.has_group or sd.has_group:
        in_flash = set(flash.names)
        overlap = [a for a in sd.names if a in in_flash]
        sd.names = [a for a in sd.names if a not in in_flash]
    result = Expansion(flash, sd, overlap)
    _MEMO[id(profile)] = (profile, sig, result)
    return result


def apps_flash(profile: dict) -> list[str]:
    return list(expand_profile(profile).flash.names)


def apps_sd(profile: dict) -> list[str]:
    return list(expand_profile(profile).sd.names)


def rebuild_list(raw, staged: list[str], group_members: set[str]) -> list:
    """The list to save after an edit: every group reference exactly as written,
    each explicit name that is still staged, then the newly staged apps. A group
    member is never written out by name."""
    keep = set(staged)
    out: list = []
    covered: set[str] = set()
    for item in raw if isinstance(raw, list) else []:
        if isinstance(item, str):
            if item in keep and item not in covered:
                out.append(item)
                covered.add(item)
        else:
            out.append(item)
    for name in staged:
        if name not in covered and name not in group_members:
            out.append(name)
            covered.add(name)
    return out


def explicit_apps(profile: dict, key: str) -> list[str]:
    """The names the author wrote in `key` (a duplicate is the author's typo)."""
    ex = expand_profile(profile)
    return list((ex.flash if key == "apps_flash" else ex.sd).explicit)


def resolved(profile: dict) -> dict:
    """A copy of `profile` whose app lists are the expansion."""
    out = dict(profile)
    out["apps_flash"] = apps_flash(profile)
    out["apps_sd"] = apps_sd(profile)
    return out


def report(profile: dict) -> None:
    """One printed line per app a flash group entry takes from the SD list."""
    ex = expand_profile(profile)
    for app in ex.overlap:
        if app in ex.flash.origin and app in ex.sd.origin:
            continue    # a group in both lists: the SD entry is meant to take what flash leaves out
        print(f"  · '{app}' is in apps_flash and apps_sd of profile "
              f"'{profile.get('name', '?')}': the flash copy wins, not staged on the SD")
