"""
release — `dbt release`: a merged flash image, an ESP Web Tools manifest and a
`.dap` catalogue for one release profile.

Everything that decides something is a pure function over injected values, so
the tests never touch a toolchain, a build tree or a gitignored file. The
build steps (kernel, apps, sysbin) sit behind `Steps` and are replaced in tests.

The only place the version literal is written is `DUNEOS_VERSION_STRING` in
abi.h; it is read from there, never copied (RELEASE-01).
"""

import hashlib
import json
import io
import re
import shutil
import struct
import sys
import tempfile
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from .builddir import kernel_build_dir
from . import firmware, profile_groups
from .constants import DUNEOS_ROOT, MANIFEST_SECTION

ABI_HEADER = DUNEOS_ROOT / "kernel" / "duneos_kernel" / "include" / "duneos" / "abi.h"
CHANGELOG = DUNEOS_ROOT / "CHANGELOG.md"
DEFAULT_OUT = DUNEOS_ROOT / "build" / "release"

# ESP Web Tools' chipFamily spellings, keyed by IDF_TARGET.
CHIP_FAMILIES = {
    "esp32":   "ESP32",
    "esp32s2": "ESP32-S2",
    "esp32s3": "ESP32-S3",
    "esp32c3": "ESP32-C3",
    "esp32c6": "ESP32-C6",
    "esp32p4": "ESP32-P4",
}

OUT_MARKER = ".dbt-release"

# Never catalogued: bench and hardware-check apps.
EXCLUDED_PREFIXES = ("test_", "qemu_")


class ReleaseError(Exception):
    """A refusal with a message naming what is wrong."""


class DuplicateReleaseBoard(ReleaseError):
    """Two release profiles target one board: the matrix would build it twice."""


class ChangelogSectionError(ReleaseError):
    """CHANGELOG.md has no section for the version being released."""


class ImageOverlapsUserdata(ReleaseError):
    """The merged image would write into `userdata` (`/data`)."""


class NoUserdataPartition(ReleaseError):
    """A partition table with no `userdata` row: the guard cannot judge."""


# ---------------------------------------------------------------------------
# Version
# ---------------------------------------------------------------------------

_VERSION_RE = re.compile(r'^\s*#\s*define\s+DUNEOS_VERSION_STRING\s+"(\d+)\.(\d+)\.(\d+)"',
                         re.MULTILINE)
_ABI_RE = re.compile(r"^\s*#\s*define\s+DUNEOS_ABI_VERSION\s+(\d+)\b", re.MULTILINE)


def read_version(abi_text: str) -> str:
    m = _VERSION_RE.search(abi_text)
    if not m:
        raise ReleaseError('abi.h defines no DUNEOS_VERSION_STRING "MAJOR.MINOR.PATCH"')
    return ".".join(m.groups())


def read_abi_version(abi_text: str) -> int:
    m = _ABI_RE.search(abi_text)
    if not m:
        raise ReleaseError("abi.h defines no numeric DUNEOS_ABI_VERSION")
    return int(m.group(1))


def check_version_rule(version: str, abi_version: int) -> None:
    """Minor number = ABI version; the patch counts releases with no ABI change."""
    minor = int(version.split(".")[1])
    if minor != abi_version:
        raise ReleaseError(
            f"version {version} has minor {minor} but DUNEOS_ABI_VERSION is "
            f"{abi_version} — bump DUNEOS_VERSION_STRING with the ABI "
            f"(docs/dev/release.md)")


def changelog_has_version(text: str, version: str) -> bool:
    return re.search(r"^##\s*\[" + re.escape(version) + r"\]", text, re.MULTILINE) is not None


def decide_tag(tag: str | None, version: str, changelog_text: str) -> str:
    """The tag to release, or a refusal naming both values. Runs before any build."""
    expected = f"v{version}"
    if tag is not None and tag != expected:
        raise ReleaseError(
            f"--tag is '{tag}' but DUNEOS_VERSION_STRING gives '{expected}'")
    if not changelog_has_version(changelog_text, version):
        raise ReleaseError(
            f"CHANGELOG.md has no '## [{version}]' heading for '{expected}'")
    return expected


def decide_board(profile_board: str, active_board: str | None) -> None:
    """Same rule as `dbt qemu`: sdkconfig is board-specific, so never switch."""
    if active_board is None:
        raise ReleaseError(".duneos_board not set — run `python tools/dbt.py setup`")
    if profile_board != active_board:
        raise ReleaseError(
            f"profile targets board '{profile_board}' but .duneos_board is "
            f"'{active_board}'.\n"
            f"  the kernel builds in build-<board>/, so switching needs no clean:\n"
            f"    echo {profile_board} > .duneos_board")


def check_release(tag: str | None, abi_text: str, changelog_text: str) -> str:
    """Every refusal that needs no build; returns the version."""
    version = read_version(abi_text)
    check_version_rule(version, read_abi_version(abi_text))
    decide_tag(tag, version, changelog_text)
    return version


def is_prerelease(version: str) -> bool:
    """SemVer 4: 0.y.z is "anything may change"; the label holds until 1.0."""
    return int(version.split(".")[0]) == 0


def release_notes(changelog_text: str, version: str) -> str:
    """The body of `## [<version>]`, up to the next `## [` heading."""
    heading = re.search(r"^##\s*\[" + re.escape(version) + r"\][^\n]*\n",
                        changelog_text, re.MULTILINE)
    if heading is None:
        raise ChangelogSectionError(
            f"CHANGELOG.md has no '## [{version}]' heading")
    rest = changelog_text[heading.end():]
    nxt = re.search(r"^##\s*\[", rest, re.MULTILINE)
    return (rest[:nxt.start()] if nxt else rest).strip("\n") + "\n"


def release_profiles(profiles_root: Path) -> list[tuple[str, str]]:
    """`(profile, board)` for every `*-release` profile, one per board."""
    import yaml
    pairs: list[tuple[str, str]] = []
    for path in sorted(profiles_root.glob("*-release/profile.yaml")):
        board = (yaml.safe_load(path.read_text(encoding="utf-8")) or {}).get("board")
        if not isinstance(board, str) or not board:
            raise ReleaseError(f"{path}: profile declares no board")
        pairs.append((path.parent.name, board))
    seen: dict[str, str] = {}
    for profile, board in pairs:
        if board in seen:
            raise DuplicateReleaseBoard(
                f"release profiles '{seen[board]}' and '{profile}' both target "
                f"board '{board}'")
        seen[board] = profile
    return pairs


# ---------------------------------------------------------------------------
# Merged flash image
# ---------------------------------------------------------------------------

def merged_image(flash_args_text: str, read_blob: Callable[[str], bytes],
                 sysbin_offset: int, sysbin: bytes) -> bytes:
    """Bootloader, partition table, app and sysbin from offset 0, ending at the
    end of the last part (`userdata` is not covered)."""
    from .qemu import compose_flash_image, flash_size_from_opts, parse_flash_args
    opts, entries = parse_flash_args(flash_args_text)
    try:
        size = flash_size_from_opts(opts)
    except ValueError as exc:
        raise ReleaseError(f"flash_args: {exc}") from None
    parts = [(offset, read_blob(rel)) for offset, rel in entries]
    parts.append((sysbin_offset, sysbin))
    try:
        image = compose_flash_image(parts, size)
    except ValueError as exc:
        raise ReleaseError(str(exc)) from None
    return image[:max(offset + len(data) for offset, data in parts)]


def check_image_fits(partitions_csv: str, image_len: int) -> int:
    """The merged image must end at or before `userdata`, which an update keeps.
    Returns the `userdata` offset."""
    from .system import parse_csv_int
    for line in partitions_csv.splitlines():
        cells = [c.strip() for c in line.split(",")]
        if len(cells) < 5 or cells[0].startswith("#") or cells[0] != "userdata":
            continue
        offset = parse_csv_int(cells[3])
        if offset is None:
            raise NoUserdataPartition(f"unreadable userdata offset {cells[3]!r}")
        if image_len > offset:
            raise ImageOverlapsUserdata(
                f"the merged image is {image_len:#x} bytes but userdata starts "
                f"at {offset:#x}: it would overwrite /data")
        return offset
    raise NoUserdataPartition("the partition table has no 'userdata' partition")


# ---------------------------------------------------------------------------
# Web Tools manifest
# ---------------------------------------------------------------------------

def image_name(board: str, version: str) -> str:
    return f"duneos-{board}-v{version}.bin"


def release_asset_names(board: str, version: str) -> dict[str, str]:
    """Flat names of one board's GitHub Release assets, by role."""
    stem = f"duneos-{board}-v{version}"
    return {
        "image": f"{stem}.bin",
        "manifest": f"{stem}-manifest.json",
        "manifest_update": f"{stem}-manifest-update.json",
        "sd": f"{stem}-sd.zip",
        "sums": f"{stem}-SHA256SUMS",
        "elf": f"{stem}.elf",
    }


KERNEL_ELF = "duneos.elf"       # in the build directory

# What `package_release` writes for a role, and what Pages serves it as.
PACKAGE_FILES = {"manifest": "manifest.json", "manifest_update": "manifest-update.json",
                 "sums": "SHA256SUMS"}
PAGES_FILES = {"manifest": "manifest.json", "manifest_update": "manifest-update.json",
               "sd": "sd.zip", "sums": "SHA256SUMS"}


def sd_zip_name(board: str, version: str) -> str:
    return release_asset_names(board, version)["sd"]


def web_tools_manifest(board: str, version: str, idf_target: str,
                       update: bool = False) -> dict:
    """`update=False`: a full install, which ESP Web Tools erases without asking.
    `update=True`: it offers the "Erase device" checkbox, unticked."""
    chip = CHIP_FAMILIES.get(idf_target)
    if chip is None:
        raise ReleaseError(
            f"IDF target '{idf_target}' has no ESP Web Tools chipFamily "
            f"(known: {', '.join(sorted(CHIP_FAMILIES))})")
    return {
        "name": f"DuneOS for {board}",
        "version": version,
        "new_install_prompt_erase": update,
        "new_install_improv_wait_time": 0,
        "builds": [{
            "chipFamily": chip,
            "parts": [{"path": image_name(board, version), "offset": 0}],
        }],
    }


# ---------------------------------------------------------------------------
# Catalogue
# ---------------------------------------------------------------------------

def read_embedded_manifest(elf: bytes) -> dict:
    """The JSON manifest in the `.duneos_manifest` section of a built app."""
    if elf[:4] != b"\x7fELF" or elf[4:6] != b"\x01\x01":
        raise ReleaseError("not a little-endian ELF32 file")
    try:
        shoff = struct.unpack_from("<I", elf, 0x20)[0]
        shentsize, shnum, shstrndx = struct.unpack_from("<HHH", elf, 0x2E)
        headers = [struct.unpack_from("<10I", elf, shoff + i * shentsize)
                   for i in range(shnum)]
        str_off, str_size = headers[shstrndx][4], headers[shstrndx][5]
        names = elf[str_off:str_off + str_size]
        for sh in headers:
            end = names.index(b"\0", sh[0])
            if names[sh[0]:end].decode() == MANIFEST_SECTION:
                raw = elf[sh[4]:sh[4] + sh[5]].split(b"\0", 1)[0]
                return json.loads(raw.decode("utf-8"))
    except (struct.error, IndexError, ValueError) as exc:
        raise ReleaseError(f"malformed ELF: {exc}") from None
    raise ReleaseError(f"no {MANIFEST_SECTION} section")


@dataclass
class AppCandidate:
    name: str
    rel_dir: str            # posix, relative to the repo root
    manifest: dict          # duneos.yaml (carries `description`)
    dap: Path | None        # built app.elf, None when not built for this board


def select_catalogue(candidates: list[AppCandidate], flash_apps) -> list[AppCandidate]:
    flash = set(flash_apps)
    return sorted(
        (c for c in candidates
         if c.dap is not None
         and c.rel_dir.startswith("apps/user/")
         and c.name not in flash
         and not c.name.startswith(EXCLUDED_PREFIXES)),
        key=lambda c: c.name)


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def catalogue_entry(app: AppCandidate, board: str, data: bytes) -> dict:
    embedded = read_embedded_manifest(data)
    entry = {
        "name": app.name,
        "version": embedded.get("version"),
        "description": app.manifest.get("description", ""),
        "category": embedded.get("category"),
        "required_abi_version": embedded.get("required_abi_version"),
        "arch": embedded.get("arch"),
        "board": board,
    }
    if "requires" in embedded:
        entry["requires"] = embedded["requires"]
    entry.update({"file": f"{app.name}.dap", "size": len(data),
                  "sha256": sha256_hex(data)})
    return entry


def companion_entries(board: dict, root: Path | None = None) -> list[dict]:
    """The companion images a board's release carries, for its catalogue: what each is, its
    hash and licence and the host components it pairs with. [] for a board with none."""
    from . import board_facts
    if not board_facts.has_companions(board):
        return []
    catalogue = firmware.load_catalogue(root)
    return [{"id": e["id"], "chip": e["chip"], "version": e["version"], "sha256": e["sha256"],
             "size": e["size"], "licence": e["licence"],
             "host_components": dict(e.get("host_components") or {}),
             "file": f"lib/firmware/{firmware.image_name(e)}"}
            for e in firmware.board_images(board, catalogue)]


def index_markdown(entries: list[dict], board: str, version: str) -> str:
    lines = [f"# DuneOS {version} apps for {board}", "",
             "| App | Version | Category | Description | File |",
             "| --- | --- | --- | --- | --- |"]
    for e in entries:
        lines.append(f"| {e['name']} | {e['version']} | {e['category'] or ''} | "
                     f"{e['description']} | {e['file']} |")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# Packaging
# ---------------------------------------------------------------------------

def sd_zip(stage: Path) -> bytes:
    """Every file of the staged SD tree, members at the root of the card."""
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as zf:
        for path in sorted(p for p in stage.rglob("*") if p.is_file()):
            info = zipfile.ZipInfo(path.relative_to(stage).as_posix(),
                                   date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, path.read_bytes())
    return buf.getvalue()


def stage_assets(artifacts: Path, dest: Path, boards: list[str],
                 version: str) -> list[Path]:
    """Copy each board's `release-<board>` artefact to the flat release names."""
    dest.mkdir(parents=True, exist_ok=True)
    staged: list[Path] = []
    for board in boards:
        src = artifacts / f"release-{board}"
        names = release_asset_names(board, version)
        mapping = {names["image"]: image_name(board, version),
                   names["sd"]: sd_zip_name(board, version),
                   names["elf"]: names["elf"]}
        mapping.update({names[role]: file for role, file in PACKAGE_FILES.items()})
        for flat, original in mapping.items():
            if not (src / original).is_file():
                raise ReleaseError(f"{src / original} is missing: board '{board}' "
                                   f"did not build its '{flat}'")
            shutil.copyfile(src / original, dest / flat)
            staged.append(dest / flat)
    return staged


def package_release(out_board_dir: Path, board: str, version: str,
                    idf_target: str, image: bytes,
                    catalogue: list[AppCandidate],
                    stage_sd: Callable[[Path, Callable[[Path], None]], None] | None = None,
                    companions: list[dict] | None = None,
                    elf: Path | None = None) -> list[Path]:
    """Write the release files under out_board_dir; returns them, SHA256SUMS last.
    `stage_sd(stage, stage_apps)` builds the SD tree the zip carries."""
    manifest = web_tools_manifest(board, version, idf_target)
    manifest_update = web_tools_manifest(board, version, idf_target, update=True)
    if out_board_dir.exists():
        if not (out_board_dir.parent / OUT_MARKER).exists():
            raise ReleaseError(
                f"{out_board_dir} exists and was not written by `dbt release` "
                f"(no {OUT_MARKER} in {out_board_dir.parent}); refusing to delete it — choose another --out")
        shutil.rmtree(out_board_dir)
    apps_dir = out_board_dir / "apps"
    apps_dir.mkdir(parents=True)
    (out_board_dir.parent / OUT_MARKER).write_text("written by dbt release\n")

    written: list[Path] = []

    def put(path: Path, data: bytes) -> None:
        path.write_bytes(data)
        written.append(path)

    put(out_board_dir / image_name(board, version), image)
    if elf is not None:
        put(out_board_dir / release_asset_names(board, version)["elf"], elf.read_bytes())
    put(out_board_dir / "manifest.json",
        (json.dumps(manifest, indent=2) + "\n").encode())
    put(out_board_dir / "manifest-update.json",
        (json.dumps(manifest_update, indent=2) + "\n").encode())

    entries = []
    for app in catalogue:
        data = app.dap.read_bytes()
        entries.append(catalogue_entry(app, board, data))
        put(apps_dir / f"{app.name}.dap", data)
    index = {"version": version, "board": board, "apps": entries}
    if companions:
        index["companions"] = companions
    put(apps_dir / "index.json", (json.dumps(index, indent=2) + "\n").encode())
    put(apps_dir / "index.md", index_markdown(entries, board, version).encode())
    if companions:
        put(out_board_dir / "NOTICE", (DUNEOS_ROOT / "NOTICE").read_bytes())

    def stage_apps(stage: Path) -> None:
        shutil.copytree(apps_dir, stage / "apps", dirs_exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="dbt-sd-") as tmp:
        stage = Path(tmp)
        if stage_sd is None:
            stage_apps(stage)
        else:
            stage_sd(stage, stage_apps)
        put(out_board_dir / sd_zip_name(board, version), sd_zip(stage))

    sums = "".join(f"{sha256_hex(p.read_bytes())}  {p.relative_to(out_board_dir).as_posix()}\n"
                   for p in written)
    put(out_board_dir / "SHA256SUMS", sums.encode())
    return written


# ---------------------------------------------------------------------------
# Build steps and the command
# ---------------------------------------------------------------------------

@dataclass
class Steps:
    check_profile: Callable[[dict], int]
    # → build dir holding flash_args. Goes through cmd_flash_kernel, which runs
    # the stale-sdkconfig guard before building.
    build_firmware: Callable[[], Path]
    build_apps: Callable[[dict], set]                # → names built for this board
    build_sysbin: Callable[[dict], bytes]
    sysbin_offset: Callable[[str], int]
    idf_target: Callable[[str], str]
    active_board: Callable[[], str | None]
    candidates: Callable[[], list]
    partitions_csv: Callable[[str], str]
    stage_sd: Callable[[dict, Path, Callable[[Path], None]], None] | None = None


def make_steps() -> Steps:
    from . import flashimg, system
    from .qemu import _read_board_file

    def check_profile(profile: dict) -> int:
        return system.check_profile(profile)

    def build_firmware() -> Path:
        import argparse
        from .kernel import cmd_flash_kernel
        cmd_flash_kernel(argparse.Namespace(build_only=True, flash_only=False,
                                            monitor=False))
        return kernel_build_dir(_read_board_file())

    def build_apps(profile: dict) -> set:
        from .builder import build_single
        from .manifest import find_apps, load_manifest
        from .toolchain import get_board_plugin
        plugin, arch, cpu, board_cfg = get_board_plugin()
        tc = plugin.find_compiler(arch, cpu)
        if system.build_profile(profile, plugin, arch, cpu, board_cfg, tc) != 0:
            raise ReleaseError("a profile app failed to build")
        flash = set(profile_groups.apps_flash(profile))
        built = set()
        for app_dir, _is_bin in find_apps():
            if app_dir.relative_to(DUNEOS_ROOT).parts[:2] != ("apps", "user"):
                continue
            name = load_manifest(app_dir).get("name", "")
            if name in flash or name.startswith(EXCLUDED_PREFIXES):
                continue
            result = build_single(app_dir, plugin, arch, cpu, board_cfg, tc)
            if result.built:
                built.add(name)
            elif result.failed:
                raise ReleaseError(f"catalogue app '{name}' failed to build")
        return built

    def build_sysbin(profile: dict) -> bytes:
        import argparse
        out_dir = DUNEOS_ROOT / "build" / "release-work"
        args = argparse.Namespace(build=False, port=None, board=profile["board"],
                                  image_only=True, no_init=False, out_dir=out_dir,
                                  profile=profile)
        flashimg.cmd_flashimg(args)
        return (out_dir / "sysbin.bin").read_bytes()

    def idf_target(board: str) -> str:
        return (DUNEOS_ROOT / "boards" / board / "idf_target.txt").read_text().strip()

    def candidates() -> list:
        from .manifest import find_apps, load_manifest
        out = []
        for app_dir, _is_bin in find_apps():
            manifest = load_manifest(app_dir)
            elf = app_dir / "build" / "app.elf"
            out.append(AppCandidate(manifest.get("name", ""),
                                    app_dir.relative_to(DUNEOS_ROOT).as_posix(),
                                    manifest, elf if elf.exists() else None))
        return out

    def partitions_csv(board: str) -> str:
        return (DUNEOS_ROOT / "boards" / board / "partitions.csv").read_text()

    return Steps(check_profile=check_profile, build_firmware=build_firmware,
                 build_apps=build_apps, build_sysbin=build_sysbin,
                 sysbin_offset=flashimg._get_sysbin_offset, idf_target=idf_target,
                 active_board=_read_board_file, candidates=candidates,
                 partitions_csv=partitions_csv, stage_sd=flashimg.stage_sd_tree)


def trace_build_error(cache_text: str) -> str | None:
    match = re.search(r"^DUNEOS_WIFI_BLOB_TRACE_BUILT(?::\w+)?=(\S*)\s*$", cache_text, re.M)
    if match and match.group(1).upper() in ("ON", "1", "TRUE", "YES", "Y"):
        return ("the kernel build is configured with DUNEOS_WIFI_BLOB_TRACE: it wraps the "
                "NVS and esp_event calls and must not ship; reconfigure without the "
                "variable (remove DUNEOS_WIFI_BLOB_TRACE from the environment and "
                "delete the build directory's CMakeCache.txt) and release again")
    return None


def probe_build_error(cache_text: str, sdkconfig_text: str = "") -> str | None:
    """A board-run probe or test hook in the kernel build: neither may ship."""
    match = re.search(r"^DUNEOS_SD_PROBE_BUILT(?::\w+)?=(\S*)\s*$", cache_text, re.M)
    if match and match.group(1).upper() in ("ON", "1", "TRUE", "YES", "Y"):
        return ("the kernel build is configured with DUNEOS_SD_PROBE: it fails one SD write on "
                "purpose and must not ship; reconfigure without the variable and release again")
    if re.search(r"^CONFIG_DUNEOS_LIVENESS_TEST_HOOK=y\s*$", sdkconfig_text, re.M):
        return ("the kernel build has CONFIG_DUNEOS_LIVENESS_TEST_HOOK=y: it blocks boot when "
                "/sd/.liveness_block exists and must not ship; turn it off in the build "
                "directory's sdkconfig and release again")
    return None


def run_release(profile: dict, tag: str | None, out_dir: Path, steps: Steps,
                abi_text: str, changelog_text: str) -> Path:
    version = check_release(tag, abi_text, changelog_text)
    board = profile["board"]
    decide_board(board, steps.active_board())
    if steps.check_profile(profile) != 0:
        raise ReleaseError(f"profile '{profile['name']}' fails `dbt system check`")

    build_dir = steps.build_firmware()
    cache = build_dir / "CMakeCache.txt"
    if cache.is_file():
        error = trace_build_error(cache.read_text(errors="replace"))
        if error:
            raise ReleaseError(error)
    sdkconfig = build_dir / "sdkconfig"
    error = probe_build_error(cache.read_text(errors="replace") if cache.is_file() else "",
                              sdkconfig.read_text(errors="replace") if sdkconfig.is_file() else "")
    if error:
        raise ReleaseError(error)
    built = steps.build_apps(profile)
    sysbin = steps.build_sysbin(profile)

    flash_args = build_dir / "flash_args"
    if not flash_args.exists():
        raise ReleaseError(f"{flash_args} not found — the kernel build produced none")
    image = merged_image(flash_args.read_text(),
                         lambda rel: (build_dir / rel).read_bytes(),
                         steps.sysbin_offset(board), sysbin)
    check_image_fits(steps.partitions_csv(board), len(image))
    elf = build_dir / KERNEL_ELF
    if not elf.is_file():
        raise ReleaseError(f"{elf} not found: a release keeps the kernel's ELF, which reads its addresses")

    candidates = [AppCandidate(c.name, c.rel_dir, c.manifest,
                               c.dap if c.name in built else None)
                  for c in steps.candidates()]
    catalogue = select_catalogue(candidates, profile_groups.apps_flash(profile))
    out_board_dir = out_dir / board
    stage_sd = None
    if steps.stage_sd is not None:
        def stage_sd(stage, stage_apps):
            steps.stage_sd(profile, stage, stage_apps)
    from .capabilities import load_board_yaml
    try:
        companions = companion_entries(load_board_yaml(DUNEOS_ROOT, board))
    except (OSError, SystemExit):
        companions = []
    files = package_release(out_board_dir, board, version,
                            steps.idf_target(board), image, catalogue, stage_sd, companions, elf)
    for path in files:
        print(f"  {path.relative_to(out_dir).as_posix():<60} {path.stat().st_size} B")
    return out_board_dir


def cmd_release(args) -> None:
    from .system import resolve_profile
    abi_text = ABI_HEADER.read_text(encoding="utf-8")
    changelog = CHANGELOG.read_text(encoding="utf-8") if CHANGELOG.exists() else ""
    _, profile = resolve_profile(args.profile)
    if args.check_only:
        try:
            version = check_release(args.tag, abi_text, changelog)
        except ReleaseError as exc:
            sys.exit(f"ERROR: {exc}")
        print(f"release check passed: v{version}")
        return
    out_dir = Path(args.out) if args.out else DEFAULT_OUT
    try:
        out = run_release(profile, args.tag, out_dir, make_steps(), abi_text, changelog)
    except ReleaseError as exc:
        sys.exit(f"ERROR: {exc}")
    print(f"\nRelease written to {out}")
