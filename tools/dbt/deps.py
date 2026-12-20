"""Third-party dependency manifest (ADR 078): its gates and `dbt deps report`.

`third_party/DEPENDENCIES.yaml` has one entry per dependency of every class. The
functions here are pure: the callers hand over tracked paths, gitlinks and file
texts (the git index in the test, LEG-38; the working tree and the ESP-IDF tree
in `dbt deps --check`).
"""

import re
import subprocess
from pathlib import Path

import yaml

MANIFEST_PATH = "third_party/DEPENDENCIES.yaml"
LICENSES_DIR = "LICENSES"
ADAPTER_HEADER = "components/esp_wifi/include/esp_private/wifi_os_adapter.h"

REQUIRED_FIELDS = ("name", "class", "upstream", "version", "commit", "license",
                   "notice", "patches", "consumers", "port_layer", "switch")
CLASSES = ("A", "A'", "B", "C", "D", "E")
PATCHES = ("none", "owned")
SDK_NAME = "esp-idf"


def parse_manifest(text: str) -> list[dict]:
    data = yaml.safe_load(text) or {}
    entries = data.get("dependencies")
    if not isinstance(entries, list):
        raise ValueError(f"{MANIFEST_PATH}: no `dependencies:` list")
    return entries


def check_fields(entries: list[dict]) -> list[str]:
    problems = []
    seen = set()
    for entry in entries:
        name = entry.get("name", "<unnamed>")
        if name in seen:
            problems.append(f"{name}: listed twice")
        seen.add(name)
        for field in REQUIRED_FIELDS:
            if field not in entry:
                problems.append(f"{name}: missing field `{field}`")
        if entry.get("class") not in CLASSES:
            problems.append(f"{name}: class {entry.get('class')!r} is not one of {CLASSES}")
        if entry.get("patches") not in PATCHES:
            problems.append(f"{name}: patches {entry.get('patches')!r} is not none|owned")
    return problems


def parse_gitmodules(text: str) -> list[str]:
    return re.findall(r"^\s*path\s*=\s*(\S+)\s*$", text, re.M)


def check_gitlinks(entries: list[dict], submodule_paths: list[str],
                   gitlinks: dict[str, str]) -> list[str]:
    by_path = {e.get("path"): e for e in entries if e.get("path")}
    problems = []
    for path in submodule_paths:
        entry = by_path.get(path)
        if entry is None:
            problems.append(f"{path}: a submodule with no manifest entry")
            continue
        if gitlinks.get(path) != entry.get("commit"):
            problems.append(f"{entry['name']}: index gitlink {gitlinks.get(path)} "
                            f"differs from the recorded commit {entry.get('commit')}")
    return problems


def _pin(spec) -> str | None:
    version = spec.get("version") if isinstance(spec, dict) else spec
    if not isinstance(version, str) or not version.startswith("=="):
        return None
    return version.lstrip("=")


def check_component_pins(entries: list[dict], yml_texts: dict[str, str]) -> list[str]:
    by_component = {e["component"]: e for e in entries if e.get("component")}
    problems = []
    for path, text in sorted(yml_texts.items()):
        deps = (yaml.safe_load(text) or {}).get("dependencies") or {}
        for component, spec in deps.items():
            pin = _pin(spec)
            entry = by_component.get(component)
            if entry is None:
                if pin is not None:
                    problems.append(f"{path}: {component} is pinned to {pin} "
                                    "and has no manifest entry")
                continue
            if pin != str(entry.get("version")):
                problems.append(f"{path}: {component} pin {pin} differs from the "
                                f"manifest version {entry.get('version')}")
    return problems


def check_no_tracked_files(entries: list[dict], tracked: list[str]) -> list[str]:
    problems = []
    for entry in entries:
        path = entry.get("path")
        if entry.get("class") != "A" or entry.get("patches") != "none" or not path:
            continue
        inside = [f for f in tracked if f.startswith(path + "/")]
        if inside:
            problems.append(f"{entry['name']}: {len(inside)} tracked file(s) under "
                            f"{path} (first: {inside[0]}) although patches is none")
    return problems


def check_owned(entries: list[dict], read) -> list[str]:
    """`read(path)` returns the text of a tracked file, or None."""
    problems = []
    for entry in entries:
        if entry.get("patches") != "owned":
            continue
        readme = f"{entry.get('path')}/README.md"
        text = read(readme)
        if text is None:
            problems.append(f"{entry['name']}: owned entry has no {readme}")
            continue
        if not entry.get("commit") or entry["commit"] not in text:
            problems.append(f"{readme}: does not name the upstream commit {entry.get('commit')}")
        if "ALTERED" not in text:
            problems.append(f"{readme}: does not say ALTERED")
    return problems


def check_licenses(entries: list[dict], tracked: list[str]) -> list[str]:
    have = set(tracked)
    problems = []
    for entry in entries:
        license_id = entry.get("license")
        if f"{LICENSES_DIR}/{license_id}.txt" not in have:
            problems.append(f"{entry['name']}: no {LICENSES_DIR}/{license_id}.txt")
    return problems


def check_index(entries: list[dict], *, submodule_paths, gitlinks, yml_texts, tracked,
                read) -> list[str]:
    return (check_fields(entries)
            + check_gitlinks(entries, submodule_paths, gitlinks)
            + check_component_pins(entries, yml_texts)
            + check_no_tracked_files(entries, tracked)
            + check_owned(entries, read)
            + check_licenses(entries, tracked))


def parse_adapter_version(header_text: str) -> str | None:
    match = re.search(r"#define\s+ESP_WIFI_OS_ADAPTER_VERSION\s+(0x[0-9A-Fa-f]+)", header_text)
    return match.group(1) if match else None


def _same_hex(a: str, b: str) -> bool:
    try:
        return int(a, 16) == int(b, 16)
    except ValueError:
        return False


def check_idf(entries: list[dict], *, sdk_commit: str | None, gitlink_of,
              header_text: str | None) -> list[str]:
    """`gitlink_of(sdk_path)` is the commit the SDK tree records at that path, or None
    when the path is a plain directory of the SDK."""
    problems = []
    sdk = next((e for e in entries if e.get("name") == SDK_NAME), None)
    if sdk is not None and sdk_commit != sdk.get("commit"):
        problems.append(f"{SDK_NAME}: the ESP-IDF tree is at {sdk_commit}, "
                        f"the manifest records {sdk.get('commit')}")
    for entry in entries:
        sdk_path = entry.get("sdk_path")
        if not sdk_path:
            continue
        found = gitlink_of(sdk_path)
        expect = entry.get("commit")
        if found is None:
            if expect != (sdk.get("commit") if sdk else None):
                problems.append(f"{entry['name']}: {sdk_path} is not a submodule of the "
                                "ESP-IDF tree and its recorded commit is not the SDK's")
        elif found != expect:
            problems.append(f"{entry['name']}: the ESP-IDF tree records {found} at "
                            f"{sdk_path}, the manifest records {expect}")
        adapter = entry.get("adapter_version")
        if adapter:
            actual = parse_adapter_version(header_text or "")
            if actual is None or not _same_hex(actual, str(adapter)):
                problems.append(f"{entry['name']}: ESP_WIFI_OS_ADAPTER_VERSION is "
                                f"{actual}, the manifest records {adapter}")
    return problems


def _git(root: Path, *args: str) -> str | None:
    proc = subprocess.run(["git", "-C", str(root), *args], capture_output=True)
    if proc.returncode != 0:
        return None
    return proc.stdout.decode(errors="replace").strip()


def idf_commit(root: Path) -> str | None:
    return _git(root, "rev-parse", "HEAD")


def idf_gitlink(root: Path, sdk_path: str) -> str | None:
    out = _git(root, "ls-tree", "HEAD", "--", sdk_path)
    if not out:
        return None
    mode, _kind, sha = out.split()[:3]
    return sha if mode == "160000" else None


def check_idf_tree(entries: list[dict], root: Path) -> list[str]:
    header = root / ADAPTER_HEADER
    return check_idf(
        entries,
        sdk_commit=idf_commit(root),
        gitlink_of=lambda p: idf_gitlink(root, p),
        header_text=header.read_text(errors="replace") if header.is_file() else None,
    )


# --- dbt deps report ---------------------------------------------------------

REGIONS = ("flash", "dram", "iram")
REPORT_ARCHIVES = ("libesp_wifi.a", "libesp_event.a", "libnvs_flash.a", "libesp_netif.a",
                   "libesp_phy.a", "libesp_coex.a", "libwpa_supplicant.a",
                   "libtfpsacrypto.a", "liblwip.a")
BLOB_DIRS = ("esp_wifi/lib/", "esp_phy/lib/", "esp_coex/lib/")
WRAPPER_OBJECTS = ("wifi_init", "esp_adapter", "wifi_default", "wifi_netif")
IMPORT_GROUPS = ("libc/libgcc", "ROM-resolved", "adapter-table", "SDK-source")
ADAPTER_SYMBOLS = frozenset({"g_wifi_osi_funcs", "g_osi_funcs_p"})

_INPUT = re.compile(r"^\s+(\.\S+)?\s*(0x[0-9a-f]+)\s+(0x[0-9a-f]+)\s+(.+?)\s*$")
_OUTPUT = re.compile(r"^(\.\S+)")
_ARCHIVE_MEMBER = re.compile(r"^(.*\.a)\((.+)\)$")


def _region(output_section: str) -> str | None:
    if output_section.startswith(".iram"):
        return "iram"
    if output_section.startswith(".dram"):
        return "dram"
    if output_section.startswith(".flash"):
        return "flash"
    return None


def parse_map(text: str) -> list[tuple[str, str, str, int]]:
    """(archive path, member, region, size) for each archive input section of a GNU ld map."""
    out = []
    in_map = False
    region = None
    for line in text.splitlines():
        if not in_map:
            in_map = line.startswith("Linker script and memory map")
            continue
        top = _OUTPUT.match(line)
        if top:
            region = _region(top.group(1))
            continue
        match = _INPUT.match(line)
        if not match:
            continue
        size = int(match.group(3), 16)
        origin = match.group(4)
        found = _ARCHIVE_MEMBER.match(origin)
        if region is None or found is None or size == 0:
            continue
        out.append((found.group(1), found.group(2), region, size))
    return out


def per_archive(rows: list[tuple[str, str, str, int]]) -> dict[str, dict[str, int]]:
    """Archive path -> {region: bytes}."""
    totals: dict[str, dict[str, int]] = {}
    for archive, _member, region, size in rows:
        slot = totals.setdefault(archive, dict.fromkeys(REGIONS, 0))
        slot[region] += size
    return totals


def by_basename(totals: dict[str, dict[str, int]]) -> dict[str, dict[str, int]]:
    merged: dict[str, dict[str, int]] = {}
    for path, sizes in totals.items():
        slot = merged.setdefault(Path(path).name, dict.fromkeys(REGIONS, 0))
        for region in REGIONS:
            slot[region] += sizes[region]
    return merged


def is_blob_archive(path: str) -> bool:
    return any(d in path.replace("\\", "/") for d in BLOB_DIRS)


def member_bytes(rows, archive: str, stems) -> dict[str, dict[str, int]]:
    """{object stem: {region: bytes}} for the named members of one archive."""
    out: dict[str, dict[str, int]] = {}
    for path, member, region, size in rows:
        if Path(path).name != archive:
            continue
        stem = member.split(".")[0]
        if stem in stems:
            out.setdefault(stem, dict.fromkeys(REGIONS, 0))[region] += size
    return out


def classify_imports(undefined, *, libc, rom, adapter=ADAPTER_SYMBOLS) -> dict[str, list[str]]:
    groups: dict[str, list[str]] = {g: [] for g in IMPORT_GROUPS}
    for name in sorted(undefined):
        if name in libc:
            groups["libc/libgcc"].append(name)
        elif name in adapter:
            groups["adapter-table"].append(name)
        elif name in rom:
            groups["ROM-resolved"].append(name)
        else:
            groups["SDK-source"].append(name)
    return groups


def parse_nm_names(text: str, kinds: str) -> set[str]:
    """Names of `nm -g` lines whose type letter is in `kinds` (U for undefined)."""
    names = set()
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[-2] in kinds and not line.endswith(":"):
            names.add(parts[-1])
    return names


def parse_rom_ld(text: str) -> set[str]:
    names = set(re.findall(r"^\s*PROVIDE\s*\(\s*(\w+)\s*=", text, re.M))
    names |= set(re.findall(r"^\s*(\w+)\s*=\s*0x[0-9a-fA-F]+\s*;", text, re.M))
    return names


def count_adapter_members(header_text: str) -> int:
    body = re.search(r"typedef struct\s+wifi_osi_funcs_t\s*\{(.*?)\}\s*wifi_osi_funcs_t\s*;", header_text, re.S)
    if body is None:
        return 0
    return len(re.findall(r"\(\s*\*\s*_?\w+\s*\)\s*\(", body.group(1)))


def format_sizes(table: dict[str, dict[str, int]], names) -> list[str]:
    lines = [f"  {'archive':<28}{'flash':>9}{'DRAM':>9}{'IRAM':>9}"]
    for name in names:
        sizes = table.get(name, dict.fromkeys(REGIONS, 0))
        lines.append(f"  {name:<28}{sizes['flash']:>9}{sizes['dram']:>9}{sizes['iram']:>9}")
    return lines


def format_imports(groups: dict[str, list[str]], adapter_members: int) -> list[str]:
    lines = []
    for group in IMPORT_GROUPS:
        names = groups.get(group, [])
        suffix = f", {adapter_members} members in wifi_osi_funcs_t" if group == "adapter-table" else ""
        lines.append(f"  {group}: {len(names)}{suffix}")
        for i in range(0, len(names), 6):
            lines.append("    " + " ".join(names[i:i + 6]))
    return lines
