import glob
import json
import re
import shutil
import sys
from pathlib import Path

from . import profile_groups
from .constants import DUNEOS_ROOT, MANIFEST_YAML_FILE, MANIFEST_JSON_FILE
from .requires import validate_requires

try:
    import yaml as _yaml
    _HAVE_YAML = True
except ImportError:
    _HAVE_YAML = False


ICON_SVG_FILE = "icon.svg"


def _with_icon_file(app_dir: Path, manifest) -> dict:
    """An `icon.svg` next to the manifest is its `icon_svg` (ICONS-02): embedded
    into the manifest like the field itself. Both at once is ambiguous."""
    icon_file = app_dir / ICON_SVG_FILE
    if not icon_file.exists() or not isinstance(manifest, dict):
        return manifest
    if "icon_svg" in manifest:
        sys.exit(f"ERROR: {app_dir.name}: both 'icon_svg' in the manifest and an "
                 f"{ICON_SVG_FILE} file — keep one")
    manifest["icon_svg"] = icon_file.read_text(encoding="utf-8").strip()
    return manifest


def load_manifest(app_dir: Path) -> dict:
    """
    Load the app manifest. Tries duneos.yaml first, falls back to manifest.json.
    manifest.json support is deprecated and will be removed in a future phase.
    """
    yaml_path = app_dir / MANIFEST_YAML_FILE
    json_path = app_dir / MANIFEST_JSON_FILE

    if yaml_path.exists():
        if not _HAVE_YAML:
            sys.exit(
                "ERROR: duneos.yaml found but PyYAML is not installed.\n"
                "  pip install pyyaml"
            )
        with open(yaml_path) as f:
            return _with_icon_file(app_dir, _yaml.safe_load(f))

    if json_path.exists():
        print(
            f"  WARNING: {json_path.name} is deprecated — "
            f"migrate to {MANIFEST_YAML_FILE}",
            file=sys.stderr,
        )
        with open(json_path) as f:
            return _with_icon_file(app_dir, json.load(f))

    sys.exit(
        f"ERROR: no manifest found in {app_dir}\n"
        f"  Expected {MANIFEST_YAML_FILE} (or legacy {MANIFEST_JSON_FILE})"
    )


_KNOWN_FIELDS = {
    # Identity
    "name", "version", "required_abi_version",
    # Runtime
    "permissions", "stack_size", "heap_size", "wdt_timeout_ms",
    # TEMBED-UI-02 — the heap pool on a board with PSRAM. dbt-only: builder embeds it
    # as `heap_size` when the target has psram_size_mb > 0 and drops the field, so the
    # kernel sees one `heap_size` and a board without PSRAM keeps the plain one.
    "heap_size_psram",
    # SCRIPT-04 — the stack on a board with PSRAM, where the resident shell is a line
    # runner. dbt-only: it replaces the `stack_size` override on such a board.
    "stack_size_psram",
    # Build
    "sources", "capabilities",
    # Capabilities the app works without: resolve() skips them on a board that
    # lacks the hardware, instead of skipping the whole app. dbt-only — builder
    # consumes it and drops it before the manifest is embedded, so the kernel
    # never sees it. A battery daemon that drives a charger when the board has
    # one must still build on a board that only has a gauge.
    "optional_capabilities",
    # Phase 25.4 — UI metadata, consumed by the future app launcher.
    # Free-form short string: builtin name (e.g. "app", "term", "gear")
    # or a path to an RGB565 asset (e.g. "/icons/clock.rgb").
    # Embedded into the manifest blob verbatim; not interpreted by the kernel.
    "icon",
    # ICONS-02 — the app's icon as a restricted SVG (path-only, at most 2 KB and 8
    # shapes, fills are theme roles). An icon.svg file beside duneos.yaml is the
    # same field. dbt renders it into the SD icon cache under the `icon` name;
    # embedded verbatim so iconcache can render what dbt did not.
    "icon_svg",
    # Read-only app data: list of { src, dst? }. src is an app-relative path,
    # $SDK/… or $ROOT/… (a file, a directory or a glob); dst is an optional
    # sub-directory under share/<app>/. dbt installs it in the sysbin or on the
    # SD, wherever the profile puts the app. dbt-only.
    "data",
    # ADR 026 — file-type associations: list of extensions this app opens
    # (e.g. [".vcd"]). A resolver matches a file to its handler app.
    "opens",
    # LAUNCH-01 — false marks a boot asset (splash) or the launcher itself as
    # not a menu entry. Default true; absent means launchable. Embedded in the
    # manifest and honoured by any launcher (libappmeta reads it).
    "launchable",
    # ADR 045 — what the app needs from the board (psram, min_heap, keyboard,
    # capability tokens). Embedded verbatim; dbt and the launcher warn, never hide.
    "requires",
    # LAUNCH-01 (categories) — the launcher screen the app is listed under, one
    # token of _CATEGORIES. Absent → "Other". The SDK's libappmeta reads it and
    # maps a token it does not know to "Other" too (ADR 006: additive field).
    "category",
    # RELEASE-01 — one line for the release catalogue (apps/index.json). dbt-only:
    # builder drops it before the manifest is embedded, like optional_capabilities.
    "description",
}

_ICON_MAX_LEN = 64
_ICON_NAME = re.compile(r"[A-Za-z0-9_-]{1,31}")
DESCRIPTION_MAX_LEN = 120

# Order is the launcher's screen order; sdk/app/libappmeta.c holds the same set.
_CATEGORIES = ("radio", "nfc", "wifi", "tools", "games", "utilities", "system")


def validate_manifest(m: dict) -> None:
    required = ["name", "version", "required_abi_version"]
    missing  = [k for k in required if k not in m]
    if missing:
        sys.exit(f"ERROR: manifest missing fields: {', '.join(missing)}")

    icon = m.get("icon")
    if icon is not None:
        if not isinstance(icon, str):
            sys.exit("ERROR: manifest 'icon' must be a string")
        if len(icon) > _ICON_MAX_LEN:
            sys.exit(
                f"ERROR: manifest 'icon' too long "
                f"({len(icon)} > {_ICON_MAX_LEN} chars)"
            )

    icon_svg = m.get("icon_svg")
    if icon_svg is not None:
        if not isinstance(icon, str) or not _ICON_NAME.fullmatch(icon):
            sys.exit(
                "ERROR: manifest 'icon_svg' needs an 'icon' name of 1 to 31 letters, "
                "digits, '_' or '-': it is the cache file name"
            )
        from .icons import validate_icon_svg
        validate_icon_svg(icon_svg)

    description = m.get("description")
    if description is not None:
        if not isinstance(description, str):
            sys.exit("ERROR: manifest 'description' must be a string")
        if len(description) > DESCRIPTION_MAX_LEN:
            sys.exit(
                f"ERROR: manifest 'description' too long "
                f"({len(description)} > {DESCRIPTION_MAX_LEN} chars)"
            )

    heap_psram = m.get("heap_size_psram")
    if heap_psram is not None and (isinstance(heap_psram, bool)
                                   or not isinstance(heap_psram, int) or heap_psram <= 0):
        sys.exit("ERROR: manifest 'heap_size_psram' must be a positive integer (bytes)")

    stack_psram = m.get("stack_size_psram")
    if stack_psram is not None and (isinstance(stack_psram, bool)
                                    or not isinstance(stack_psram, int) or stack_psram <= 0):
        sys.exit("ERROR: manifest 'stack_size_psram' must be a positive integer (bytes)")

    launchable = m.get("launchable")
    if launchable is not None and not isinstance(launchable, bool):
        sys.exit("ERROR: manifest 'launchable' must be a boolean (true/false)")

    category = m.get("category")
    if category is not None and category not in _CATEGORIES:
        sys.exit(
            f"ERROR: manifest 'category' must be one of: {', '.join(_CATEGORIES)}"
        )

    validate_requires(m.get("requires"))

    unknown = sorted(set(m.keys()) - _KNOWN_FIELDS)
    if unknown:
        # Don't fail the build — apps in the wild may have extra keys —
        # but surface them so typos are visible (e.g. "stak_size:").
        print(
            f"  WARNING: manifest has unrecognised field(s): {', '.join(unknown)}",
            file=sys.stderr,
        )


def _is_bin_app(app_dir: Path) -> bool:
    bin_root = DUNEOS_ROOT / "apps" / "system" / "bin"
    try:
        app_dir.relative_to(bin_root)
        return True
    except ValueError:
        return False


def find_apps() -> list[tuple[Path, bool]]:
    """
    Return [(app_dir, is_bin), ...] for all apps with a manifest.
    Searches apps/system (DuneOS-maintained) and apps/user (third-party / demos).
    """
    search_roots = [DUNEOS_ROOT / "apps" / "system", DUNEOS_ROOT / "apps" / "user"]

    results = []
    for base in search_roots:
        if not base.exists():
            continue
        # Accept either duneos.yaml or manifest.json
        seen = set()
        for pattern in (MANIFEST_YAML_FILE, MANIFEST_JSON_FILE):
            for mpath in sorted(base.rglob(pattern)):
                app_dir = mpath.parent
                if app_dir not in seen:
                    seen.add(app_dir)
                    results.append((app_dir, _is_bin_app(app_dir)))
    return results


# ---------------------------------------------------------------------------
# `data:` — one data directory per app (share/<app>/)
#
# An app named `<app>` owns `share/<app>/`. dbt installs it where the profile
# puts the app: in the sysbin as /share/<app>/ or on the SD as /sd/share/<app>/;
# the app finds a file with duneos_share_path(), SD first, then flash.
# ---------------------------------------------------------------------------

SHARE = "share"

# Entries written directly under share/ by the icon, theme and wallpaper pipelines.
RESERVED_SHARE_NAMES = frozenset({"icons", "wallpapers", "themes.bin"})

PLACE_SYSBIN = "sysbin"
PLACE_SD = "sd"


class DataError(Exception):
    """A `data:` declaration dbt refuses."""


def app_name_error(app: str) -> str | None:
    if app in RESERVED_SHARE_NAMES:
        return (f"app name '{app}' is reserved: share/{app} holds system-wide shared "
                f"data (reserved names: {', '.join(sorted(RESERVED_SHARE_NAMES))})")
    return None


def _normalise_dst(dst: str, app: str) -> str:
    where = f"`dst` '{dst}' of app '{app}'"
    meaning = (f"`dst` is now a sub-directory under share/{app}/ (default: its root); "
               f"dbt picks the place, flash or SD")
    if dst == "":
        return ""
    if dst.startswith("/") or re.match(r"^[A-Za-z]:", dst):
        raise DataError(f"{where} is absolute: {meaning}")
    parts = dst.rstrip("/").split("/")
    if parts[0] == "sd":
        raise DataError(f"{where} starts with 'sd/': {meaning}")
    if ".." in parts:
        raise DataError(f"{where} contains '..': {meaning}")
    if any(p in ("", ".") for p in parts):
        raise DataError(f"{where} has an empty or '.' component: {meaning}")
    if "/".join(parts) == app:
        raise DataError(f"{where} repeats the app's own name: the data already lands "
                        f"in share/{app}/, so drop `dst` or name a sub-directory")
    return "/".join(parts)


def _files_under(root: Path) -> list[tuple[Path, str]]:
    return [(p, p.relative_to(root).as_posix())
            for p in sorted(root.rglob("*")) if p.is_file()]


def _expand_data_src(src: str, app_dir: Path, app: str) -> list[tuple[Path, str]]:
    from .builder import resolve_source
    try:
        base = resolve_source(src, app_dir)
    except SystemExit as exc:
        raise DataError(f"app '{app}': data src '{src}': {exc}") from exc
    if base.is_dir():
        return _files_under(base)
    if base.is_file():
        return [(base, base.name)]
    out: list[tuple[Path, str]] = []
    for match in sorted(glob.glob(str(base), recursive=True)):
        path = Path(match)
        if path.is_dir():
            out += _files_under(path)
        elif path.is_file():
            out.append((path, path.name))
    return out


def resolve_data(app_dir: Path, manifest: dict) -> list[tuple[Path, str]]:
    """[(source file, path relative to share/<app>/)] for the app's `data:`, sorted
    by destination. Raises DataError for a declaration dbt refuses."""
    entries = manifest.get("data")
    if not entries:
        return []
    app = str(manifest.get("name", Path(app_dir).name))
    if not isinstance(entries, list):
        raise DataError(f"app '{app}': `data` must be a list of {{src, dst}} entries")
    taken: dict[str, Path] = {}
    for entry in entries:
        if (not isinstance(entry, dict) or not isinstance(entry.get("src"), str)
                or not entry["src"].strip()):
            raise DataError(f"app '{app}': each `data` entry needs a `src` string, "
                            f"got {entry!r}")
        unknown = sorted(set(entry) - {"src", "dst"})
        if unknown:
            raise DataError(f"app '{app}': unknown `data` key(s): {', '.join(unknown)}")
        dst_raw = entry.get("dst", "")
        if not isinstance(dst_raw, str):
            raise DataError(f"app '{app}': `dst` must be a string")
        dst = _normalise_dst(dst_raw.strip(), app)
        src = entry["src"].strip()
        files = _expand_data_src(src, Path(app_dir), app)
        if not files:
            raise DataError(f"app '{app}': data src '{src}' matches nothing")
        for path, rel in files:
            dest = f"{dst}/{rel}" if dst else rel
            if dest in taken:
                raise DataError(f"app '{app}': two `data` entries produce "
                                f"share/{app}/{dest} ({taken[dest]} and {path})")
            taken[dest] = path
    return [(path, dest) for dest, path in sorted(taken.items())]


def data_errors(app: str, app_dir: Path, manifest: dict) -> list[str]:
    out = []
    bad = app_name_error(app)
    if bad:
        out.append(bad)
    try:
        resolve_data(app_dir, manifest)
    except DataError as exc:
        out.append(str(exc))
    return out


def data_bytes(app_dir: Path, manifest: dict) -> int:
    return sum(p.stat().st_size for p, _ in resolve_data(app_dir, manifest))


def data_placement(profile: dict, app: str) -> str | None:
    """Where the profile puts an app's data: the sysbin, the SD, or nowhere."""
    if app in profile_groups.apps_flash(profile):
        return PLACE_SD if app in profile.get("data_on_sd", []) else PLACE_SYSBIN
    if app in profile_groups.apps_sd(profile):
        return PLACE_SD
    return None


def stage_data(root: Path, app: str, files: list[tuple[Path, str]]) -> int:
    """Copy `files` to <root>/share/<app>/<rel>; returns how many."""
    for path, rel in files:
        dest = Path(root) / SHARE / app / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, dest)
    return len(files)


def data_owner(rel: str) -> str | None:
    """The app a card path belongs to: share/<app>/... outside the reserved names."""
    parts = rel.split("/")
    if len(parts) >= 3 and parts[0] == SHARE and parts[1] not in RESERVED_SHARE_NAMES:
        return parts[1]
    return None
