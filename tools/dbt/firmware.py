"""The firmware catalogue: which companion-chip images DuneOS ships, and how they are staged.

`firmware/catalogue.yaml` is hand-edited. A board's `companions:` entry names one of its images
(bspgen refuses a name or a version the catalogue does not carry), `dbt companion build` makes the
image of a `build` entry, and `dbt system deploy/flash` and `dbt release` carry the catalogue and
the images onto the device as `lib/firmware/catalogue.json` and `lib/firmware/<id>-<version>.bin`.

A `blob` entry is never vendored: its image is fetched by the user and only its hash is pinned.
"""

import hashlib
import json
import re
from pathlib import Path

import yaml

from . import board_facts

CATALOGUE_REL = Path("firmware") / "catalogue.yaml"
BUILD_REL = Path("build") / "firmware"
DEVICE_DIR = "lib/firmware"
DEVICE_CATALOGUE = f"{DEVICE_DIR}/catalogue.json"

KIND_BUILD = "build"
KIND_BLOB = "blob"
STATUS_SHIPPED = "shipped"
STATUS_PLANNED = "planned"

ENTRY_KEYS = ("id", "chip", "role", "backend", "version", "status", "source", "path", "licence",
              "notice", "host_components", "sha256", "size", "max_size", "min_running_version",
              "recovery", "recovery_note")
SOURCE_KEYS = ("kind", "recipe", "fetch")
_SHA256 = re.compile(r"[0-9a-f]{64}\Z")
_VERSION = re.compile(r"\d+\.\d+\.\d+\Z")
_ID = re.compile(board_facts.COMPANION_ID + r"\Z")

# The fields companion reads on the device. Every one is a string or an integer: the file is parsed
# by a flat scanner in apps/system/bin/companion, one image object per line.
DEVICE_FIELDS = ("id", "chip", "role", "backend", "version", "sha256", "size", "max_size",
                 "min_running_version", "recovery", "licence")


class CatalogueError(Exception):
    pass


def default_root() -> Path:
    return Path(__file__).resolve().parents[2]


def catalogue_path(root: Path | None = None) -> Path:
    return (root or default_root()) / CATALOGUE_REL


def parse_version(text) -> tuple | None:
    if not isinstance(text, str) or not _VERSION.match(text):
        return None
    return tuple(int(p) for p in text.split("."))


def validate_catalogue(data, root: Path) -> list:
    """Every way `data` (the parsed catalogue) is not a catalogue; [] when it is one."""
    problems = []
    if not isinstance(data, dict) or not isinstance(data.get("images"), list):
        return ["the catalogue must be a mapping with an `images:` list"]
    seen = set()
    for i, entry in enumerate(data["images"]):
        where = f"images[{i}]"
        if not isinstance(entry, dict):
            problems.append(f"{where} must be a mapping")
            continue
        eid = entry.get("id")
        where = f"image '{eid}'" if isinstance(eid, str) else where
        problems += _validate_entry(entry, where, root)
        if eid in seen:
            problems.append(f"{where}: duplicate id")
        seen.add(eid)
    return problems


def _validate_entry(entry: dict, where: str, root: Path) -> list:
    problems = []
    for key in sorted(k for k in entry if k not in ENTRY_KEYS):
        problems.append(f"{where}: unknown key '{key}'")
    for key in ("id", "chip", "role", "backend", "version", "status", "source", "licence",
                "recovery"):
        if key not in entry:
            problems.append(f"{where}: missing '{key}'")
    if not isinstance(entry.get("id"), str) or not _ID.match(entry.get("id") or ""):
        problems.append(f"{where}: id must match {board_facts.COMPANION_ID}")
    if entry.get("recovery") not in board_facts.RECOVERY_CLASSES:
        problems.append(f"{where}: recovery must be one of "
                        f"{', '.join(board_facts.RECOVERY_CLASSES)}, got {entry.get('recovery')!r}")
    status = entry.get("status")
    if status not in (STATUS_SHIPPED, STATUS_PLANNED):
        problems.append(f"{where}: status must be {STATUS_SHIPPED} or {STATUS_PLANNED}")
    if parse_version(entry.get("version")) is None and status == STATUS_SHIPPED:
        problems.append(f"{where}: version must be X.Y.Z, got {entry.get('version')!r}")
    source = entry.get("source")
    if not isinstance(source, dict) or source.get("kind") not in (KIND_BUILD, KIND_BLOB):
        problems.append(f"{where}: source.kind must be {KIND_BUILD} or {KIND_BLOB}")
        return problems
    for key in sorted(k for k in source if k not in SOURCE_KEYS):
        problems.append(f"{where}: unknown source key '{key}'")
    if source["kind"] == KIND_BUILD:
        recipe = source.get("recipe")
        if not isinstance(recipe, str) or not (root / recipe).is_dir():
            problems.append(f"{where}: a build entry needs a recipe directory, "
                            f"{recipe!r} is not one")
    else:
        if entry.get("path"):
            problems.append(f"{where}: a blob is never vendored, it has no image path "
                            f"in the repository (got {entry.get('path')!r})")
        if not source.get("fetch"):
            problems.append(f"{where}: a blob entry says how the user fetches it (source.fetch)")
    if status == STATUS_SHIPPED:
        if not isinstance(entry.get("sha256"), str) or not _SHA256.match(entry["sha256"]):
            problems.append(f"{where}: sha256 must be 64 hex characters")
        for key in ("size", "max_size"):
            if isinstance(entry.get(key), bool) or not isinstance(entry.get(key), int) \
                    or entry[key] <= 0:
                problems.append(f"{where}: {key} must be a positive integer")
        if (isinstance(entry.get("size"), int) and isinstance(entry.get("max_size"), int)
                and entry["size"] > entry["max_size"]):
            problems.append(f"{where}: size {entry['size']} exceeds max_size {entry['max_size']}")
        if parse_version(entry.get("min_running_version")) is None:
            problems.append(f"{where}: min_running_version must be X.Y.Z")
        if not entry.get("notice") or not (root / entry["notice"]).is_file():
            problems.append(f"{where}: notice must name a file of the repository")
        if not isinstance(entry.get("host_components"), dict) or not entry["host_components"]:
            problems.append(f"{where}: host_components names the host-side pins it must equal")
    elif entry.get("sha256") not in (None, "") and not _SHA256.match(str(entry["sha256"])):
        problems.append(f"{where}: sha256 must be 64 hex characters when given")
    return problems


def load_catalogue(root: Path | None = None) -> dict:
    """id -> entry, validated. Raises CatalogueError naming every problem."""
    root = root or default_root()
    path = catalogue_path(root)
    if not path.is_file():
        raise CatalogueError(f"{path} does not exist")
    data = yaml.safe_load(path.read_text(encoding="utf-8"))
    problems = validate_catalogue(data, root)
    if problems:
        raise CatalogueError("firmware/catalogue.yaml: " + "; ".join(problems))
    return {e["id"]: e for e in data["images"]}


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def image_name(entry: dict) -> str:
    return f"{entry['id']}-{entry['version']}.bin"


def built_image(entry: dict, root: Path | None = None) -> Path:
    """Where `dbt companion build` leaves the image of a build entry."""
    root = root or default_root()
    return root / BUILD_REL / entry["id"] / entry["version"] / image_name(entry)


def board_images(board: dict, catalogue: dict) -> list:
    """The catalogue entries a board's companions name, in declaration order."""
    return [catalogue[c["image"]] for c in board_facts.companions(board)
            if c.get("image") in catalogue]


def device_catalogue_json(entries: list) -> str:
    """The `catalogue.json` a board carries: one flat object per line (see DEVICE_FIELDS)."""
    rows = []
    for e in entries:
        row = {k: e[k] for k in DEVICE_FIELDS if k in e}
        rows.append(json.dumps(row, sort_keys=True, separators=(",", ":")))
    return '{"images":[\n' + ",\n".join(rows) + "\n]}\n"


class StageError(Exception):
    pass


def stage_companion_files(board: dict, root: Path | None = None, notes=None) -> dict:
    """{device path relative to the root of the card or flash: bytes} for a board, {} when it has
    no companion. An image that is not built is left out with a note; one whose hash is not the
    catalogue's is refused (StageError), so a stale or foreign image never reaches a device."""
    if not board_facts.has_companions(board):
        return {}
    root = root or default_root()
    notes = notes if notes is not None else []
    catalogue = load_catalogue(root)
    entries = board_images(board, catalogue)
    files = {DEVICE_CATALOGUE: device_catalogue_json(entries).encode("utf-8")}
    for entry in entries:
        path = built_image(entry, root)
        if not path.is_file():
            notes.append(f"companion image {entry['id']} {entry['version']} is not built "
                         f"(python3 tools/dbt.py companion build {entry['id']}): "
                         f"companion will list it absent")
            continue
        data = path.read_bytes()
        digest = sha256_hex(data)
        if digest != entry["sha256"] or len(data) != entry["size"]:
            raise StageError(
                f"{path} is not the catalogue's {entry['id']} {entry['version']}: sha256 "
                f"{digest} ({len(data)} bytes), the catalogue says {entry['sha256']} "
                f"({entry['size']} bytes). Rebuild it or fix the catalogue.")
        files[f"{DEVICE_DIR}/{image_name(entry)}"] = data
    return files


def pin_problems(host_pin: str, board_version: str, recipe_version: str, entry: dict) -> list:
    """Where the places a companion's version is written disagree. They must move together:
    the host component the kernel links, the board's pinned version, the recipe's source and
    the catalogue entry (and the host component version it records)."""
    places = {
        "the host component pin (platform/esp_idf/duneos_hosted/idf_component.yml)": host_pin,
        "the board's companions[].version": board_version,
        "the recipe's version (recipe.yaml)": recipe_version,
        "the catalogue image's version": entry.get("version"),
        "the catalogue image's host_components['espressif/esp_hosted']":
            (entry.get("host_components") or {}).get("espressif/esp_hosted"),
    }
    if len({str(v) for v in places.values()}) > 1:
        return ["the esp_hosted version is not the same everywhere: "
                + "; ".join(f"{k} = {v}" for k, v in places.items())]
    return []
