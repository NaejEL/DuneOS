"""
flashimg — DuneOS sysbin LittleFS image builder and flasher
============================================================

Creates the LittleFS image for the board's 'sysbin' partition, then optionally
flashes it to the device. Always driven by a profile: `dbt system flash` and
`dbt qemu` are the two entry points.

Port is resolved once per command by serial_ports.resolve (--port, then
.duneos_port, then DUNEOS_PORT; a stale or non-flashable choice is replaced by
the attached Espressif device).

Requires:
  pip install littlefs-python
"""

import os
import shutil
import sys
from pathlib import Path
from typing import Callable

from .capabilities import (board_declares_uart_console, board_get,
                           board_has_usb_cdc, board_has_usb_serial_jtag,
                           board_owns_usb_with_tinyusb, load_board_yaml,
                           unavailable)
from .builddir import kernel_build_dir
from .constants import DUNEOS_ROOT
from . import board_facts, board_reset, icons, serial_ports
from .manifest import (PLACE_SYSBIN, DataError, data_placement, find_apps, resolve_data,
                       stage_data)
from .toolchain import drive_plugin, get_board_plugin
from .builder import build_single
from .deploy import deploy_single
from . import board_record, firmware, profile_groups, requires

_LFS_BLOCK_SIZE = 4096
_LFS_READ_SIZE  = 256
_LFS_PROG_SIZE  = 256


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def _sysbin_row(board_name: str | None) -> tuple[int, int]:
    """(offset, size) of the board's sysbin partition, from partitions.csv."""
    if not board_name:
        sys.exit("ERROR: no board selected — write one to .duneos_board "
                 "(`dbt system use <profile>`).")
    csv_path = DUNEOS_ROOT / "boards" / board_name / "partitions.csv"
    row = None
    if csv_path.exists():
        for line in csv_path.read_text().splitlines():
            parts = [x.strip() for x in line.strip().split(",")]
            if len(parts) >= 5 and parts[0] == "sysbin":
                row = parts
                break
    if row is None:
        sys.exit(
            f"ERROR: board '{board_name}' declares no 'sysbin' partition.\n"
            f"  Looked in {csv_path}.\n"
            f"  Run `python tools/duneos-bspgen.py boards/{board_name}/board.yaml`."
        )
    from .system import parse_csv_int, parse_partition_sizes
    size = parse_partition_sizes(board_name).get("sysbin", 0)
    if size <= 0:
        sys.exit(f"ERROR: board '{board_name}': unreadable sysbin size "
                 f"{row[4]!r} in {csv_path}.")
    offset = parse_csv_int(row[3])
    if offset is None:
        sys.exit(f"ERROR: board '{board_name}': unreadable sysbin offset "
                 f"{row[3]!r} in {csv_path}.")
    return offset, size


def _get_sysbin_offset(board_name: str | None) -> int:
    return _sysbin_row(board_name)[0]


def _get_sysbin_size(board_name: str | None) -> int:
    return _sysbin_row(board_name)[1]


def _app_offset(board_name: str | None) -> int | None:
    """Flash offset of the board's app partition, or None if it has none.

    The app descriptor lives at a fixed offset inside it, which is how the
    kernel on the device can be identified without asking the device anything
    it might lie about.

    Offset only. This used to return `(offset, 0x100)` with a docstring calling
    the second element the partition size — it was neither the size nor derived
    from the CSV, nothing consumed it, and a test had pinned the wrong number.
    """
    if not board_name:
        return None
    csv_path = DUNEOS_ROOT / "boards" / board_name / "partitions.csv"
    if not csv_path.exists():
        return None
    from .system import parse_csv_int
    for line in csv_path.read_text().splitlines():
        parts = [x.strip() for x in line.strip().split(",")]
        # type=app, any subtype: factory, ota_0, …
        if len(parts) >= 5 and parts[1] == "app":
            return parse_csv_int(parts[3])
    return None


def _local_kernel_version(board_name: str | None) -> str | None:
    """The version of the board's built kernel image, if there is one."""
    if not board_name:
        return None
    img = kernel_build_dir(board_name) / "duneos.bin"
    return get_board_plugin()[0].image_kernel_version(img)


def _device_kernel_version(port: str, baud: int, board_name: str | None,
                           reset: list[str]) -> str | None:
    """The version of the kernel currently on the device, read from flash."""
    off = _app_offset(board_name)
    if off is None:
        return None
    return get_board_plugin()[0].read_kernel_version(port, baud, off, reset)


def warn_if_kernel_is_stale(port: str, baud: int, board_name: str | None,
                            reset: list[str]) -> None:
    """Say so when the kernel on the device is not the one the board last built.

    `system flash` writes the sysbin image and nothing else, which is correct —
    but it means a tree whose kernel has moved on can be flashed over and over
    with no sign that half the fix is not on the device. That cost a full
    debugging session: a launcher drawing into a freed SPI bus, where the
    kernel-side guard for it had been merged but never flashed, and the only
    hint was one stale log line nobody was looking for.

    A warning, not a refusal: flashing only the image is a legitimate thing to
    do, and a gate that blocks it would be worked around within a day. For the
    same reason an unreadable device never stops the write: one line, then on.

    `reset` must not reset after the read: on the ROM USB-OTG port the chip
    would leave download mode and the write that follows could not connect.
    """
    local = _local_kernel_version(board_name)
    if not local:
        return                      # nothing built locally to compare against
    device = _device_kernel_version(port, baud, board_name, reset)
    if not device or device == local:
        return
    print()
    print("  ! The kernel on the device is not the one in the board's build directory:")
    print(f"      device: {device}")
    print(f"      built:  {local}")
    print("    Only the sysbin image is being flashed. If this image expects")
    print("    kernel changes, run `python tools/dbt.py flash kernel` too.")
    print()


def _get_board_name() -> str | None:
    board_file = DUNEOS_ROOT / ".duneos_board"
    if board_file.exists():
        return board_file.read_text().strip() or None
    return None


def group_fit_hint(profile: dict, staging_dir: Path) -> str:
    """One line per group the profile's apps_flash names: how many members were
    staged and what they weigh. The image is refused whole, never trimmed."""
    ex = profile_groups.expand_profile(profile)
    by_group: dict[str, list[str]] = {}
    for member, group in ex.flash.origin.items():
        by_group.setdefault(group, []).append(member)
    lines = []
    for group, members in sorted(by_group.items()):
        sizes = [f.stat().st_size for m in members
                 if (f := staging_dir / "bin" / f"{m}.dap").is_file()]
        blocks = sum(-(-s // _LFS_BLOCK_SIZE) for s in sizes)
        lines.append(f"  group:     '{group}' — {len(sizes)} of {len(members)} member(s) "
                     f"staged from apps_flash, {sum(sizes)} bytes, {blocks} block(s); "
                     f"members are never dropped: add `exclude:` to the reference, "
                     f"move the group to apps_sd, or grow the sysbin")
    return "\n".join(lines)


_MIB = 1024 * 1024
_NO_FIT = "ERROR: the image needs "
_ARM_TAIL = 0x1000


def sysbin_kb_limit(board_name: str) -> int | None:
    """The largest `sysbin_size_kb` the generator accepts for the board (a multiple of
    4 that leaves 1 MiB for /data), or None when the board's flash is not known."""
    try:
        cfg = load_board_yaml(DUNEOS_ROOT, board_name)
        board = cfg.get("board", cfg)
        flash = int(board["flash_size_mb"]) * _MIB
        offset = _get_sysbin_offset(board_name)
    except (SystemExit, KeyError, TypeError, ValueError):
        return None
    tail = _ARM_TAIL if board.get("cpu") == "rp2350" else 0
    return max((flash - offset - tail - _MIB) // 1024 // 4 * 4, 0)


def needed_kb_for(staging_dir: Path, capacity: int) -> int:
    """KiB of LittleFS blocks the staged tree takes, metadata included: it is packed into
    a capacity doubled until the pack succeeds, so the figure holds when `capacity` is too small."""
    raw = _staged_bytes(staging_dir)
    cap = max(capacity, _LFS_BLOCK_SIZE * 8)
    while True:
        usage = pack_usage(staging_dir, cap)
        if usage is not None:
            return usage[0] * _LFS_BLOCK_SIZE // 1024
        if cap > 8 * raw + 64 * _MIB:
            return -(-raw // 1024)
        cap *= 2


def sysbin_kb_for(staging_dir: Path, capacity: int, limit_kb: int) -> tuple[int | None, int | None]:
    """(needed KiB, the smallest whole-MiB `sysbin_size_kb` above `capacity` that holds the
    image with the margin, else `limit_kb` when the image fits there, else None)."""
    from .system import margin_blocks
    needed_kb = needed_kb_for(staging_dir, limit_kb * 1024)
    if pack_usage(staging_dir, limit_kb * 1024) is None:
        return needed_kb, None
    mib = max(-(-needed_kb // 1024), capacity // _MIB + 1)
    while mib * 1024 <= limit_kb:
        usage = pack_usage(staging_dir, mib * _MIB)
        if usage is not None and usage[1] - usage[0] >= margin_blocks(usage[1]):
            return needed_kb, mib * 1024
        mib += 1
    if limit_kb * 1024 > capacity and pack_usage(staging_dir, limit_kb * 1024) is not None:
        return needed_kb, limit_kb
    return needed_kb, None


def no_fit_message(board_name: str, profile_name: str, staging_dir: Path, capacity: int,
                   groups: str = "") -> str:
    """Why the staged tree does not fit the sysbin partition, and the one change that fixes it."""
    cfg = load_board_yaml(DUNEOS_ROOT, board_name) if (
        DUNEOS_ROOT / "boards" / board_name / "board.yaml").is_file() else {}
    declared = cfg.get("board", cfg).get("sysbin_size_kb")
    limit = sysbin_kb_limit(board_name)
    want_kb = None
    if limit:
        needed_kb, want_kb = sysbin_kb_for(staging_dir, capacity, limit)
    else:
        needed_kb = needed_kb_for(staging_dir, capacity)
    yaml_path = f"boards/{board_name}/board.yaml"
    lines = [f"ERROR: the image needs {needed_kb} KiB, the sysbin partition of {board_name} "
             f"has {capacity // 1024} KiB"]
    if limit is not None:
        lines.append(f"flash left: {max(limit - capacity // 1024, 0)} KiB (1 MiB stays for /data)")
    save = "flash the kernel, then the system image; /data is lost, save it first"
    if isinstance(declared, int) and declared * 1024 > capacity:
        lines.append(f"{yaml_path} declares `sysbin_size_kb: {declared}` but partitions.csv "
                     f"is older: run `python3 tools/duneos-bspgen.py {yaml_path}`, {save}")
    elif want_kb is not None:
        lines.append(f"set `sysbin_size_kb: {want_kb}` in {yaml_path}, {save}")
    elif limit is None:
        lines.append(f"raise `sysbin_size_kb` in {yaml_path}, {save}")
    else:
        lines.append(f"no `sysbin_size_kb` the generator accepts is enough: drop apps from "
                     f"profiles/{profile_name}/profile.yaml (`dbt system size --profile "
                     f"{profile_name}` lists the biggest)")
    if groups:
        lines.append(groups)
    return "\n".join(lines)


_XT_PROP_SECTIONS = frozenset({".xt.prop", ".rela.xt.prop"})


def strip_xt_prop(blob: bytes) -> bytes:
    """Drop the .xt.prop / .rela.xt.prop sections of an ET_REL ELF32 LE.

    They are Xtensa linker-relaxation metadata, about a third of a small app,
    and the loader ignores every .xt.* section (elf_parse.c SEC_IGNORE), so
    they only cost sysbin blocks. Returns `blob` unchanged when it is not a
    plain relocatable ELF32 LE, has none of them, or a non-section symbol
    points into one (the section symbols of the dropped sections become ABS).
    """
    import struct
    if len(blob) < 52 or blob[:4] != b"\x7fELF" or blob[4] != 1 or blob[5] != 1:
        return blob
    (e_type,) = struct.unpack_from("<H", blob, 16)
    (e_shoff,) = struct.unpack_from("<I", blob, 32)
    e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<4H", blob, 44)
    if (e_type != 1 or e_phnum or e_shentsize != 40 or not e_shnum
            or e_shoff + e_shnum * 40 > len(blob)):
        return blob
    shdrs = [list(struct.unpack_from("<10I", blob, e_shoff + i * 40))
             for i in range(e_shnum)]
    if e_shstrndx >= e_shnum:
        return blob
    stroff = shdrs[e_shstrndx][4]

    def name(sh) -> str:
        end = blob.index(b"\0", stroff + sh[0])
        return blob[stroff + sh[0]:end].decode("ascii", "replace")

    drop = {i for i, sh in enumerate(shdrs) if name(sh) in _XT_PROP_SECTIONS}
    if not drop:
        return blob
    remap, kept = {}, []
    for i in range(e_shnum):
        if i not in drop:
            remap[i] = len(kept)
            kept.append(i)

    bodies: dict[int, bytes] = {}
    for i in kept:
        sh = shdrs[i]
        body = b"" if sh[1] == 8 else blob[sh[4]:sh[4] + sh[5]]   # SHT_NOBITS
        if sh[1] == 2:                                            # SHT_SYMTAB
            out = bytearray(body)
            for off in range(0, len(out) - 15, 16):
                (shndx,) = struct.unpack_from("<H", out, off + 14)
                if shndx in drop:
                    if out[off + 12] & 0xf != 3:                   # STT_SECTION
                        return blob
                    struct.pack_into("<H", out, off + 14, 0xfff1)  # SHN_ABS
                elif 0 < shndx < 0xff00:
                    struct.pack_into("<H", out, off + 14, remap[shndx])
            body = bytes(out)
        elif sh[1] == 17:                                         # SHT_GROUP
            words = list(struct.unpack_from(f"<{len(body) // 4}I", body))
            if any(w in drop for w in words[1:]):
                return blob
            words[1:] = [remap[w] for w in words[1:]]
            body = struct.pack(f"<{len(words)}I", *words)
        bodies[i] = body

    out = bytearray(blob[:52])
    new_hdrs = []
    for i in kept:
        sh = list(shdrs[i])
        align = max(sh[8], 1)
        out.extend(b"\0" * (-len(out) % align))
        if sh[1] != 0:
            sh[4] = len(out) if sh[1] != 8 else sh[4]
            sh[5] = len(bodies[i]) if sh[1] != 8 else sh[5]
            out.extend(bodies[i])
        if sh[1] in (4, 9):                                       # REL / RELA
            if sh[7] in drop:
                return blob
            sh[7] = remap[sh[7]] if sh[7] else 0
        if sh[6] in drop:
            return blob
        if sh[1] in (2, 3, 4, 9, 11, 17, 18) and sh[6]:
            sh[6] = remap[sh[6]]
        new_hdrs.append(sh)
    out.extend(b"\0" * (-len(out) % 4))
    shoff = len(out)
    for sh in new_hdrs:
        out.extend(struct.pack("<10I", *sh))
    struct.pack_into("<I", out, 32, shoff)
    struct.pack_into("<2H", out, 48, len(new_hdrs), remap[e_shstrndx])
    return bytes(out)


def _staged_bytes(staging_dir: Path) -> int:
    return sum(p.stat().st_size for p in staging_dir.rglob("*") if p.is_file())


def _littlefs():
    try:
        import littlefs  # type: ignore
    except ImportError:
        sys.exit(
            "ERROR: littlefs-python is not installed.\n"
            "  pip install -c tools/constraints.txt littlefs-python\n"
            "Then re-run:  python dbt.py system flash"
        )
    return littlefs


def _pack(staging_dir: Path, capacity: int):
    """Pack staging_dir into an in-memory LittleFS of `capacity` bytes and return
    it. Raises LittleFSError (LFS_ERR_NOSPC when the tree does not fit)."""
    littlefs = _littlefs()
    LittleFSError = littlefs.LittleFSError

    lfs = littlefs.LittleFS(
        block_size=_LFS_BLOCK_SIZE,
        block_count=capacity // _LFS_BLOCK_SIZE,
        read_size=_LFS_READ_SIZE,
        prog_size=_LFS_PROG_SIZE,
    )

    for root, dirs, files in os.walk(staging_dir):
        dirs.sort()
        rel_root = Path(root).relative_to(staging_dir)
        lfs_dir = "/" + str(rel_root).replace("\\", "/") if str(rel_root) != "." else ""
        if lfs_dir:
            try:
                lfs.mkdir(lfs_dir)
            except LittleFSError as exc:
                if exc.code != LittleFSError.Error.LFS_ERR_EXIST:
                    raise
        for fname in sorted(files):
            src = Path(root) / fname
            lfs_path = (lfs_dir + "/" + fname) if lfs_dir else ("/" + fname)
            data = src.read_bytes()
            with lfs.open(lfs_path, "wb") as lf:
                lf.write(data)
    return lfs


def pack_usage(staging_dir: Path, capacity: int) -> tuple[int, int] | None:
    """(used blocks, total blocks) of staging_dir packed exactly as
    `_create_image` packs it, or None when it does not fit."""
    LittleFSError = _littlefs().LittleFSError
    try:
        lfs = _pack(staging_dir, capacity)
    except LittleFSError as exc:
        if exc.code != LittleFSError.Error.LFS_ERR_NOSPC:
            raise
        return None
    return lfs.used_block_count, capacity // _LFS_BLOCK_SIZE


def _create_image(staging_dir: Path, out_path: Path, capacity: int,
                  board_name: str, profile_name: str) -> None:
    """Pack staging_dir into a LittleFS image of `capacity` bytes at out_path."""
    LittleFSError = _littlefs().LittleFSError
    try:
        lfs = _pack(staging_dir, capacity)
    except LittleFSError as exc:
        if exc.code != LittleFSError.Error.LFS_ERR_NOSPC:
            raise
        sys.exit(no_fit_message(board_name, profile_name, staging_dir, capacity))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(lfs.context.buffer))


# ---------------------------------------------------------------------------
# Stage: collect .dap files + write a default init.yaml
# ---------------------------------------------------------------------------

# Order is precedence: a board with TinyUSB CDC has no USB-Serial-JTAG (TinyUSB
# owns the PHY), and an explicit UART console is the last resort because on
# most boards UART0 has no USB path at all.
_SAFE_SHELLS = (
    ("usb_shell",  board_has_usb_cdc),
    ("jtag_shell", board_has_usb_serial_jtag),
    ("uart_shell", board_declares_uart_console),
)


def safe_init_app(board_cfg: dict) -> str | None:
    """The console shell /init.yaml.safe starts on this board, or None."""
    for app, has_transport in _SAFE_SHELLS:
        if has_transport(board_cfg):
            return app
    return None


def board_has_recovery_pin(board_cfg: dict) -> bool:
    return board_get(board_cfg, ["recovery_pin"]) is not None


def no_transport_message(board_name: str) -> str:
    return (
        f"ERROR: board '{board_name}' declares recovery_pin but no console "
        f"transport its recovery image could start.\n"
        f"  /init.yaml.safe is derived from board.yaml: usb.cdc.enabled → "
        f"usb_shell, console: usb_jtag (or usb.mode: jtag) → jtag_shell, "
        f"console: uart → uart_shell.\n"
        f"  Declare one of those in boards/{board_name}/board.yaml, or drop "
        f"recovery_pin.")


def _safe_init_yaml(app: str) -> str:
    return (
        "# DuneOS /init.yaml.safe — SAFE MODE recovery image.\n"
        "#\n"
        f"# Boots only {app}, the console shell `dbt system flash` derived from\n"
        "# board.yaml, so the device always comes back to a usable console no\n"
        "# matter how broken the regular init.yaml is. The kernel consults this\n"
        "# file at boot only when the board's recovery_pin is held (Phase 24.7)\n"
        "# — otherwise the normal /init.yaml + /sd/init.yaml chain is used.\n"
        "#\n"
        "# To boot this set permanently, flash a recovery profile instead:\n"
        "# `dbt system flash --profile <board>-recovery`.\n"
        "services:\n"
        f"  - path: /bin/{app}.dap\n"
        "    restart: always\n"
    )


def _manifests_by_name() -> dict[str, tuple[Path, dict]]:
    from .manifest import load_manifest
    out: dict[str, tuple[Path, dict]] = {}
    for app_dir, _is_bin in find_apps():
        try:
            manifest = load_manifest(app_dir)
        except SystemExit:
            continue
        if manifest and manifest.get("name"):
            out[manifest["name"]] = (app_dir, manifest)
    return out


def _refuse_if_unusable(app_name: str, manifest: dict, board_name: str,
                        board_cfg: dict, role: str) -> None:
    why = unavailable(manifest.get("capabilities"), board_cfg,
                      manifest.get("optional_capabilities"))
    if why:
        sys.exit(f"ERROR: {role} '{app_name}' cannot run on board "
                 f"'{board_name}': {why}.")


def _stage_safe_init(staging_dir: Path, board_name: str, board_cfg: dict,
                     manifests: dict[str, tuple[Path, dict]]) -> int:
    """Stage /init.yaml.safe; returns 1 when its shell had to be added to /bin."""
    app = safe_init_app(board_cfg)
    if app is None:
        if board_has_recovery_pin(board_cfg):
            sys.exit(no_transport_message(board_name))
        print(f"  [info] board '{board_name}' has no recovery_pin and no console "
              f"transport — no /init.yaml.safe staged")
        return 0

    added = 0
    dest = staging_dir / "bin" / f"{app}.dap"
    if not dest.exists():
        # Q2 of SPEC-safe-01: the recovery image must not depend on the profile
        # author remembering to list the shell.
        if app not in manifests:
            sys.exit(f"ERROR: init.yaml.safe needs '{app}' for board "
                     f"'{board_name}', but no app of that name exists in apps/.")
        app_dir, manifest = manifests[app]
        _refuse_if_unusable(app, manifest, board_name, board_cfg,
                            "init.yaml.safe app")
        elf = app_dir / "build" / "app.elf"
        if not elf.exists():
            sys.exit(f"ERROR: init.yaml.safe needs '{app}' for board "
                     f"'{board_name}', but it is not built ({elf}).\n"
                     f"  Build it: python tools/dbt.py build "
                     f"(from {app_dir}).")
        found = board_record.mismatches([(app, app_dir)], board_name)
        if found:
            sys.exit(board_record.refusal(
                found, board_name, f"dbt build, from {app_dir}"))
        shutil.copy2(elf, dest)
        print(f"  staged → /bin/{app}.dap  (added for /init.yaml.safe)")
        added = 1

    (staging_dir / "init.yaml.safe").write_text(_safe_init_yaml(app))
    print(f"  staged → /init.yaml.safe  (starts {app} when recovery_pin is held)")
    return added


def stage_companion_tree(dest_root: Path, board_name: str | None, where: str) -> int:
    """The companion catalogue and images of the board (`<dest>/lib/firmware/`): written to the
    flash image and to the SD tree alike, so `companion` finds them on either. A board with no
    companion gets nothing; an image that is not the catalogue's stops the build."""
    if not board_name:
        return 0
    try:
        board = load_board_yaml(DUNEOS_ROOT, board_name)
    except (OSError, SystemExit):
        return 0
    notes: list = []
    try:
        files = firmware.stage_companion_files(board, DUNEOS_ROOT, notes)
    except (firmware.StageError, firmware.CatalogueError) as exc:
        sys.exit(f"ERROR: {exc}")
    for note in notes:
        print(f"  [warn] {note}")
    for rel, data in files.items():
        dest = dest_root / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        print(f"  {where} -> /{rel}  ({len(data)} bytes)")
    return len(files)


def os_release_text(profile_name: str) -> str:
    """The /etc/os-release of an image: the `os-release(5)` keys, the profile as VARIANT_ID."""
    from . import release
    version = release.read_version(release.ABI_HEADER.read_text(encoding="utf-8"))
    return (f'NAME="DuneOS"\nID=duneos\nVERSION_ID="{version}"\n'
            f'PRETTY_NAME="DuneOS {version} ({profile_name})"\nVARIANT_ID={profile_name}\n')


def _stage(staging_dir: Path, board_name: str, profile: dict,
           no_init: bool = False) -> int:
    """Copy the profile's built .dap files to staging_dir/bin/, render init.yaml.

    /init.yaml.safe starts the console shell derived from board.yaml
    (safe_init_app); that shell is added to /bin when the profile omits it.
    Returns the number of .dap files staged into /bin, that shell included.
    """
    if profile is None:
        raise ValueError(
            "_stage requires a profile — `dbt system flash --profile <name>` "
            "supplies one; there is no stage-everything mode.")

    board_cfg = load_board_yaml(DUNEOS_ROOT, board_name)

    bin_dir = staging_dir / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)

    manifests = _manifests_by_name()
    staged: list[str] = []

    flash_set = set(profile_groups.apps_flash(profile))
    board_cfg = requires.load_board_cfg(board_name, DUNEOS_ROOT) if board_name else {}
    found = board_record.mismatches(
        [(n, manifests[n][0]) for n in sorted(flash_set) if n in manifests],
        board_name)
    if found:
        sys.exit(board_record.refusal(
            found, board_name, f"dbt system build --profile {profile['name']}"))

    for app_name, (app_dir, manifest) in manifests.items():
        if app_name in flash_set:
            # Before the elf check: builder.py skips an unusable app and deletes
            # its app.elf, so after it the refusal would never be reached.
            _refuse_if_unusable(app_name, manifest, board_name, board_cfg, "app")
        elf = app_dir / "build" / "app.elf"
        if app_name not in flash_set:
            continue
        if not elf.exists():
            print(f"  [skip] {app_name} — not built")
            continue
        dest = bin_dir / f"{app_name}.dap"
        dest.write_bytes(strip_xt_prop(elf.read_bytes()))
        print(f"  staged → /bin/{app_name}.dap")
        staged.append(app_name)
        requires.warn_unmet(manifest, board_name, board_cfg)
        if data_placement(profile, app_name) == PLACE_SYSBIN:
            n_data = _stage_app_data(staging_dir, app_name, app_dir, manifest)
            if n_data:
                print(f"  staged → /share/{app_name}/  ({n_data} data file(s))")

    dest_init = staging_dir / "init.yaml"
    if no_init:
        # Leaving the flash root without an init.yaml is what makes the kernel take the
        # legacy autoboot path (scan /bin → select → launch). The QEMU smoke
        # bench needs exactly that path, since it is the one that exercises the
        # loader's scan of /bin.
        print("  [no-init] /init.yaml omitted — kernel will autoboot from /bin")
        if board_owns_usb_with_tinyusb(board_cfg):
            print("  [warn] no usb_shell is started: this TinyUSB board then has "
                  "no software path to ROM download mode (BRICK-01)")
    else:
        lines = [
            f"# DuneOS /init.yaml — generated by `dbt system flash` from",
            f"# profile '{profile['name']}' (board: {profile['board']}).",
            f"# Edit profiles/{profile['name']}/profile.yaml and re-run.",
            "services:",
        ]
        # Phase 25.4: `after:` is propagated so the kernel observer sees the
        # dependency; without it the editor-set value silently dropped.
        from .system import init_service_lines
        lines += init_service_lines(profile.get("init_flash", []))
        dest_init.write_text("\n".join(lines) + "\n")
        print(f"  staged → /init.yaml  (from profile '{profile['name']}')")

    staged_safe = 0
    if no_init:
        # The autoboot bench ships exactly one app on purpose (qemu.py
        # _build_sysbin); adding the safe shell to /bin would make which app
        # boots depend on directory order.
        print("  [no-init] /init.yaml.safe omitted too")
    else:
        staged_safe = _stage_safe_init(staging_dir, board_name, board_cfg,
                                       manifests)

    # Phase 25.5: per-board /etc tree. Text files are copied verbatim to the
    # LittleFS root so apps can read /etc/<app>/config.yaml at runtime. Images
    # (PNG, .dr) are not: they ship to the SD card (stage_sd_assets), because
    # flash holds only what the board needs to boot (ASSETS-01).
    src_etc = DUNEOS_ROOT / "boards" / board_name / "etc"
    if src_etc.is_dir():
        dst_etc = staging_dir / "etc"
        def _ignore(_src, names):
            return [n for n in names
                    if n.lower().endswith(_ETC_NOT_STAGED_SUFFIXES + _IMAGE_SUFFIXES)]
        shutil.copytree(src_etc, dst_etc, dirs_exist_ok=True, ignore=_ignore)
        etc_files = sum(1 for _ in dst_etc.rglob("*") if _.is_file())
        print(f"  staged → /etc/  ({etc_files} file(s) from boards/{board_name}/etc/)")
    else:
        print(f"  [info] no boards/{board_name}/etc/ — /etc/ left empty")

    (staging_dir / "etc").mkdir(exist_ok=True)
    (staging_dir / "etc" / "os-release").write_text(os_release_text(profile["name"]),
                                                    encoding="utf-8")

    if board_facts.has_sd(board_cfg.get("board", board_cfg)):
        flash_icons = icons.render_flash_icons(staging_dir, board_name, DUNEOS_ROOT)
    else:
        # No card will ever bring the other icons: they are part of the image.
        in_flash = [pair for name, pair in manifests.items() if name in flash_set]
        flash_icons = icons.render_cache(staging_dir, board_name, in_flash, DUNEOS_ROOT)
        if flash_icons:
            print(f"  staged → /share/icons/  ({len(flash_icons)} icons: no card slot)")
            flash_icons = []
    if flash_icons:
        sizes = ", ".join(str(s) for s in icons.board_icon_sizes(board_name, DUNEOS_ROOT))
        print(f"  staged → /share/icons/{icons.DEFAULT_THEME}/<size>/"
              f"{icons.GENERIC_ICON}.dr  ({sizes} px)")
    if icons.render_themes_file(staging_dir, board_name, DUNEOS_ROOT):
        print(f"  staged → /{icons.THEMES_FILE.as_posix()}")

    stage_companion_tree(staging_dir, board_name, "staged")

    return len(staged) + staged_safe


# *.example/*.template are git-only docs, never runtime files. Images go to the
# SD tree, not to flash.
_ETC_NOT_STAGED_SUFFIXES = (".example", ".template")
_IMAGE_SUFFIXES = (".png", ".dr")


def stage_sd_assets(sd_root: Path, board_name: str, profile: dict) -> int:
    """Write the images the profile leaves out of sysbin onto the SD tree: the
    icon cache (every theme x displayed size x category, generic and declared app
    icon of a profile app or of any .dap already staged in <sd>/apps, rendered on
    the PC by the device's own renderer) to
    <sd>/share/icons/<theme>/<size>/<name>.dr plus one <sd>/share/icons/<theme>/icons.pack
    per theme holding the same images, and the board's etc/ images (PNG
    converted to a panel-sized .dr) to <sd>/etc/ at the same relative path, and
    assets/wallpapers/*.png to <sd>/share/wallpapers/ (_stage_wallpapers).
    Returns the number of files written."""
    written = 0
    in_profile = set(profile_groups.apps_flash(profile)) | set(profile_groups.apps_sd(profile))
    # A release ships the whole catalogue on the SD with apps_sd empty: the apps
    # already staged under <sd>/apps are on the card, so they get their icons too.
    apps_dir = sd_root / "apps"
    if apps_dir.is_dir():
        in_profile |= {p.stem for p in apps_dir.iterdir()
                       if p.is_file() and p.suffix.lower() == ".dap"}
    apps =[pair for name, pair in _manifests_by_name().items() if name in in_profile]
    cache = icons.render_cache(sd_root, board_name, apps, root=DUNEOS_ROOT)
    cache += icons.render_packs(sd_root, board_name, root=DUNEOS_ROOT)
    if cache:
        print(f"  ->  {sd_root / 'share' / 'icons'}  ({len(cache)} icon image(s))")
        written += len(cache)

    src_etc = DUNEOS_ROOT / "boards" / board_name / "etc"
    if src_etc.is_dir():
        dst_etc = sd_root / "etc"
        expected = []
        pngs = []
        for src in sorted(src_etc.rglob("*")):
            suffix = src.suffix.lower()
            if (not src.is_file() or suffix not in _IMAGE_SUFFIXES
                    or src.name.lower().endswith(_ETC_NOT_STAGED_SUFFIXES)):
                continue
            dest = dst_etc / src.relative_to(src_etc)
            dest.parent.mkdir(parents=True, exist_ok=True)
            if suffix == ".png":
                pngs.append((src, dest.with_suffix(".dr")))
                expected.append(dest.with_suffix(".dr"))
            else:
                shutil.copy2(src, dest)
                expected.append(dest)
        _convert_etc_pngs(pngs, _board_display_size(board_name))
        for dest in expected:
            if dest.is_file():
                print(f"  ->  {dest}")
                written += 1
    written += _stage_wallpapers(sd_root, board_name)
    written += stage_companion_tree(sd_root, board_name, "staged")
    return written


def _stage_app_data(root: Path, app_name: str, app_dir: Path, manifest: dict) -> int:
    try:
        files = resolve_data(app_dir, manifest)
    except DataError as exc:
        sys.exit(f"ERROR: {exc}")
    return stage_data(root, app_name, files)


def stage_sd_data(sd_root: Path, profile: dict) -> int:
    """<sd>/share/<app>/ for the apps whose data belongs on the card: the profile's
    `data_on_sd` flash apps and every app staged under <sd>/apps or <sd>/bin (the
    deployed `apps_sd` ones, a release catalogue). An `apps_sd` app the deploy could
    not stage has no .dap there and gets no data. Returns the number of files written."""
    names = list(profile.get("data_on_sd", []))
    for sub in ("apps", "bin"):
        d = sd_root / sub
        if d.is_dir():
            names += [p.stem for p in sorted(d.iterdir())
                      if p.is_file() and p.suffix.lower() == ".dap"]
    manifests = _manifests_by_name()
    written = 0
    for name in dict.fromkeys(names):
        if name in manifests:
            written += _stage_app_data(sd_root, name, *manifests[name])
    if written:
        print(f"  ->  {sd_root / 'share'}  ({written} app data file(s))")
    return written


def stage_sd_tree(profile: dict, stage: Path,
                  stage_apps: Callable[[Path], None]) -> int:
    """The SD tree of a profile in `stage`: the apps `stage_apps` puts there, their
    data, then the icons and etc/ art. `dbt system deploy` copies it to the card and
    `dbt release` zips it, so the two cannot drift apart. Returns the asset count."""
    stage.mkdir(parents=True, exist_ok=True)
    stage_apps(stage)
    stage_sd_data(stage, profile)
    return stage_sd_assets(stage, profile["board"], profile)


def _board_display_size(board_name: str | None) -> tuple[int, int]:
    """The board's panel resolution from board_config.h, for sizing /etc art.
    Falls back to a generous default if the macros aren't found."""
    if board_name:
        cfg = DUNEOS_ROOT / "boards" / board_name / "board_config.h"
        if cfg.exists():
            import re
            txt = cfg.read_text(encoding="utf-8", errors="ignore")
            mw = re.search(r"DUNEOS_DISPLAY_WIDTH\s+(\d+)", txt)
            mh = re.search(r"DUNEOS_DISPLAY_HEIGHT\s+(\d+)", txt)
            if mw and mh:
                return (int(mw.group(1)), int(mh.group(1)))
    return (320, 240)


def _stage_wallpapers(sd_root: Path, board_name: str | None) -> int:
    """assets/wallpapers/*.png -> <sd>/share/wallpapers/<stem>.dr at exactly the
    panel's size (scaled to cover, centre-cropped), the file the launcher streams
    row by row (SETTINGS-08). Returns the number of files written; none when
    Pillow is absent."""
    src_dir = DUNEOS_ROOT / "assets" / "wallpapers"
    pngs = ([p for p in sorted(src_dir.iterdir())
             if p.is_file() and p.suffix.lower() == ".png"]
            if src_dir.is_dir() else [])
    if not pngs:
        return 0
    try:
        from PIL import Image, ImageOps
    except ImportError:
        print("  [warn] Pillow missing — wallpapers not converted to .dr")
        return 0
    from . import img
    size = _board_display_size(board_name)
    dst_dir = sd_root / "share" / "wallpapers"
    dst_dir.mkdir(parents=True, exist_ok=True)
    for png in pngs:
        dr = dst_dir / (png.stem + ".dr")
        cropped = dst_dir / (png.stem + ".crop.png")
        ImageOps.fit(Image.open(png).convert("RGB"), size, Image.LANCZOS).save(cropped)
        img.convert(cropped, dr)
        cropped.unlink()
        print(f"  ->  {dr}")
    return len(pngs)


def _convert_etc_pngs(pairs: list[tuple[Path, Path]], max_wh: tuple[int, int]) -> None:
    """Render each (source PNG, destination .dr) pair on the PC, in the staging
    directory, so a non-developer can swap e.g. the splash logo
    (etc/splash/logo.png) without running `dbt img convert` and no PNG ever
    reaches the card. Aspect-preserving downscale so it fits the board's panel
    (max_wh); a full-screen logo is streamed by the splash, not heap-loaded.
    Non-fatal if Pillow is absent."""
    if not pairs:
        return
    try:
        from PIL import Image
    except ImportError:
        print("  [warn] Pillow missing — /etc PNGs not converted to .dr")
        return
    from . import img
    for png, dr in pairs:
        w, h = Image.open(png).size
        scale = min(max_wh[0] / w, max_wh[1] / h, 1.0)
        size = (round(w * scale), round(h * scale)) if scale < 1.0 else None
        img.convert(png, dr, resize=size)
        print(f"  etc: {png.name} -> {dr.name}")


# ---------------------------------------------------------------------------
# Public command
# ---------------------------------------------------------------------------

def _rom_write_failed(plugin, port: str, baud: int, rc: int, resolved) -> str:
    """The message after a sysbin write failed on a ROM download port.

    One read-only attempt with the same reset flags, never a loop and never a
    default (DTR/RTS) reset: the ROM USB-OTG port answers that with Errno 71 and
    each further session is another chance to wedge it."""
    head = (f"ERROR: writing the sysbin to {port} failed (exit {rc}); the "
            f"board was in ROM download mode.")
    recover = getattr(plugin, "recover_rom_download", None)
    got = recover(port, baud, resolved.reset_args()) if recover is not None else None
    if got == 0:
        return (f"{head}\n  The loader still answered and reset the board out of "
                f"download mode; the sysbin may be incomplete: flash it again.")
    if got == 127:
        answer = ("The flasher was not found, so no read-only attempt was made (the "
                  "install hint is printed above).")
    else:
        answer = "The loader did not answer a read-only attempt either."
    return (f"{head}\n  {answer} Reset the "
            f"board by hand or power-cycle it.\n  The sysbin may be incomplete and must "
            f"be flashed again once the board is back.\n  Do not retry with a default "
            f"(DTR/RTS) reset on this port: it is refused (Errno 71) and does not "
            f"reset the chip.")


def cmd_flashimg(args) -> None:
    """Build (and optionally flash) the sysbin image for `args.profile`.

    Reached through `dbt system flash` and `dbt qemu` only; both supply a
    profile.
    """
    board_name = getattr(args, "board", None) or _get_board_name()
    profile = getattr(args, "profile", None)
    if profile is None:
        sys.exit("ERROR: the sysbin image is built from a profile. "
                 "Run `dbt system flash --profile <name>`.")
    capacity = _get_sysbin_size(board_name)

    if getattr(args, "build", False):
        print("Building system apps…")
        plugin, arch, cpu, board_cfg = get_board_plugin()
        tc = plugin.find_compiler(arch, cpu)
        apps = find_apps()
        for app_dir, is_bin in apps:
            if not is_bin:
                continue
            if build_single(app_dir, plugin, arch, cpu, board_cfg, tc).failed:
                print(f"  [FAIL] {app_dir.name}")
        print()

    out_dir = Path(getattr(args, "out_dir", None) or kernel_build_dir(board_name))
    staging_dir = out_dir / "sysbin_staging"
    if staging_dir.exists():
        shutil.rmtree(staging_dir)

    print("Staging apps…")
    print(f"  Profile-driven staging: '{profile['name']}'")
    n = _stage(staging_dir, board_name, profile,
               no_init=getattr(args, "no_init", False))
    print(f"  {n} app(s) staged\n")

    staged = _staged_bytes(staging_dir)
    if staged > capacity:
        sys.exit(no_fit_message(board_name, profile["name"], staging_dir, capacity,
                                groups=group_fit_hint(profile, staging_dir)))

    out_path = out_dir / "sysbin.bin"
    print(f"Creating LittleFS image → {out_path}")
    try:
        _create_image(staging_dir, out_path, capacity, board_name, profile["name"])
    except SystemExit as exc:
        hint = group_fit_hint(profile, staging_dir)
        if hint and isinstance(exc.code, str) and exc.code.startswith(_NO_FIT):
            raise SystemExit(exc.code + "\n" + hint) from None
        raise
    size_kb = out_path.stat().st_size // 1024
    print(f"  {size_kb} KB  ({capacity // 1024} KB partition)\n")

    # image_only stops before any serial resolution: `dbt qemu` must never
    # read .duneos_port, let alone touch a physical device.
    if getattr(args, "image_only", False):
        return

    plugin = drive_plugin(board_name)
    if plugin:
        rc = plugin.flash_partition(out_path, _get_sysbin_offset(board_name), "sysbin", getattr(args, "port", None) or "",
                                    0, [], usb=getattr(args, "usb", None))
        if rc != 0:
            sys.exit(f"flashing the sysbin failed (exit {rc})")
        print("\nFlash complete.")
        return

    resolved = serial_ports.resolve(getattr(args, "port", None), getattr(args, "usb", None))
    if resolved.refusal:
        sys.exit(resolved.refusal)
    resolved = board_reset.ensure_flashable(resolved)
    port = resolved.device

    if not port:
        print("Image ready. To flash:")
        print(f"  echo <PORT> > .duneos_port   # save for future use")
        print(f"  python dbt.py system flash --port <PORT>")
        return

    offset = _get_sysbin_offset(board_name)
    baud   = getattr(args, "baud", 460800)

    for note in resolved.notes:
        print(f"  {note}")
    rom = resolved.cls == serial_ports.CLASS_ROM
    if rom:
        # A ROM USB-OTG chip cannot be reset by software: a second flashing session
        # (the staleness read) re-enumerates it and the write that follows can find
        # the loader silent. One session, for the write.
        print("  [info] kernel staleness check skipped on a ROM download port "
              "(one flashing session only); flashing anyway")
    else:
        try:
            warn_if_kernel_is_stale(port, baud, board_name,
                                    resolved.reset_args(after="no-reset"))
        except Exception as exc:
            print(f"  [info] staleness check skipped ({exc}); flashing anyway")

    plugin = get_board_plugin()[0]
    rc = plugin.flash_partition(out_path, offset, "sysbin", port, baud,
                                resolved.reset_args())
    if rc != 0:
        if rom:
            sys.exit(_rom_write_failed(plugin, port, baud, rc, resolved))
        sys.exit(f"flashing the sysbin failed (exit {rc})")
    print("\nFlash complete.")
