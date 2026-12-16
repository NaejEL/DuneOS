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
import subprocess
import sys
from pathlib import Path
from typing import Callable

from .capabilities import (board_declares_uart_console, board_get,
                           board_has_usb_cdc, board_has_usb_serial_jtag,
                           board_owns_usb_with_tinyusb, load_board_yaml,
                           unavailable)
from .builddir import kernel_build_dir
from .constants import DUNEOS_ROOT
from . import board_reset, icons, serial_ports
from .manifest import find_apps
from .toolchain import get_board_plugin
from .builder import build_single
from .deploy import deploy_single
from . import requires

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


# esp_app_desc_t: magic word, then secure_version, reserv1[2], version[32],
# project_name[32]. It sits at offset 0x20 of an app image, right after the
# 24-byte image header plus the 8-byte segment header.
_APP_DESC_OFFSET = 0x20
_APP_DESC_MAGIC  = b"\x32\x54\xcd\xab"


def _app_version_from_bytes(blob: bytes) -> str | None:
    """Pull the version string out of an esp_app_desc_t at the start of blob."""
    if len(blob) < 0x30 or blob[:4] != _APP_DESC_MAGIC:
        return None
    raw = blob[0x10:0x30]
    return raw.split(b"\x00", 1)[0].decode("utf-8", "replace") or None


def _local_kernel_version(board_name: str | None) -> str | None:
    """The version of the board's built kernel image, if there is one."""
    if not board_name:
        return None
    img = kernel_build_dir(board_name) / "duneos.bin"
    if not img.exists():
        return None
    data = img.read_bytes()
    return _app_version_from_bytes(data[_APP_DESC_OFFSET:_APP_DESC_OFFSET + 0x40])


def _device_kernel_version(esptool: str, port: str, baud: int,
                           board_name: str | None,
                           reset: list[str]) -> str | None:
    """The version of the kernel currently on the device, read from flash."""
    off = _app_offset(board_name)
    if off is None:
        return None
    import tempfile
    with tempfile.TemporaryDirectory() as td:
        dump = Path(td) / "appdesc.bin"
        cmd = [esptool, "--port", port, "--baud", str(baud), *reset,
               "read_flash", hex(off + _APP_DESC_OFFSET), "0x40", str(dump)]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        except (OSError, subprocess.TimeoutExpired):
            print("  [info] kernel version on the device could not be read; "
                  "flashing anyway")
            return None
        if r.returncode != 0 or not dump.exists():
            print("  [info] kernel version on the device could not be read "
                  f"(esptool exit {r.returncode}); flashing anyway")
            return None
        return _app_version_from_bytes(dump.read_bytes())


def warn_if_kernel_is_stale(esptool: str, port: str, baud: int,
                            board_name: str | None,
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
    device = _device_kernel_version(esptool, port, baud, board_name, reset)
    if not device or device == local:
        return
    print()
    print("  ! The kernel on the device is not the one in the board's build directory:")
    print(f"      device: {device}")
    print(f"      built:  {local}")
    print("    Only the sysbin image is being flashed. If this image expects")
    print("    kernel changes, run `python tools/dbt.py flash kernel` too.")
    print()


def _write_flash_cmd(esptool: str, port: str, baud: int, offset: int,
                     image: Path, reset: list[str]) -> list[str]:
    return [esptool, "--port", port, "--baud", str(baud), *reset,
            "write_flash", hex(offset), str(image)]


def _get_board_name() -> str | None:
    board_file = DUNEOS_ROOT / ".duneos_board"
    if board_file.exists():
        return board_file.read_text().strip() or None
    return None


def _find_esptool() -> str | None:
    """Locate esptool via DUNEOS_ESPTOOL, the current venv, or PATH."""
    override = os.environ.get("DUNEOS_ESPTOOL")
    if override:
        return override
    # When running inside the dbt venv, esptool lives next to the Python binary.
    bin_dir = Path(sys.executable).parent
    for name in ("esptool.exe", "esptool.py", "esptool"):
        candidate = bin_dir / name
        if candidate.exists():
            return str(candidate)
    for name in ("esptool.py", "esptool"):
        found = shutil.which(name)
        if found:
            return found
    return None


def _no_fit_message(board_name: str, profile_name: str, staged: int,
                    capacity: int, metadata: bool = False) -> str:
    why = ("the raw bytes fit but the filesystem metadata did not"
           if metadata else "the staged bytes exceed the partition")
    return (
        f"ERROR: the image does not fit the sysbin partition — {why}.\n"
        f"  partition: {capacity} bytes ({capacity / 1024:.1f} KiB)\n"
        f"  staged:    {staged} bytes ({staged / 1024:.1f} KiB)\n"
        f"  profile:   {profile_name}\n"
        f"  board:     {board_name}\n"
        f"  Drop apps from profiles/{profile_name}/profile.yaml — "
        f"`dbt system size --profile {profile_name}` lists the biggest — or "
        f"grow _SYSBIN_SIZE in tools/duneos-bspgen.py and re-run "
        f"`python tools/duneos-bspgen.py boards/{board_name}/board.yaml`.\n"
        f"  (board.yaml has no sysbin knob, and partitions.csv is generated — "
        f"editing it by hand is reverted by the next bspgen run.)"
    )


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

    for root, _dirs, files in os.walk(staging_dir):
        rel_root = Path(root).relative_to(staging_dir)
        lfs_dir = "/" + str(rel_root).replace("\\", "/") if str(rel_root) != "." else ""
        if lfs_dir:
            try:
                lfs.mkdir(lfs_dir)
            except LittleFSError as exc:
                if exc.code != LittleFSError.Error.LFS_ERR_EXIST:
                    raise
        for fname in files:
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
        sys.exit(_no_fit_message(board_name, profile_name,
                                 _staged_bytes(staging_dir), capacity,
                                 metadata=True))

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
        shutil.copy2(elf, dest)
        print(f"  staged → /bin/{app}.dap  (added for /init.yaml.safe)")
        added = 1

    (staging_dir / "init.yaml.safe").write_text(_safe_init_yaml(app))
    print(f"  staged → /init.yaml.safe  (starts {app} when recovery_pin is held)")
    return added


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

    flash_set = set(profile.get("apps_flash", []))
    board_cfg = requires.load_board_cfg(board_name, DUNEOS_ROOT) if board_name else {}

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
        for entry in profile.get("init_flash", []):
            lines.append(f"  - path: {entry.get('path','')}")
            lines.append(f"    restart: {entry.get('restart','no')}")
            # Phase 25.4: propagate `after:` so the kernel observer sees the
            # dependency. Without this the editor-set value silently dropped.
            after = entry.get("after")
            if after:
                lines.append(f"    after: {after}")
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

    flash_icons = icons.render_flash_icons(staging_dir, board_name, DUNEOS_ROOT)
    if flash_icons:
        sizes = ", ".join(str(s) for s in icons.board_icon_sizes(board_name, DUNEOS_ROOT))
        print(f"  staged → /share/icons/{icons.DEFAULT_THEME}/<size>/"
              f"{icons.GENERIC_ICON}.dr  ({sizes} px)")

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
    <sd>/share/icons/<theme>/<size>/<name>.dr, and the board's etc/ images (PNG
    converted to a panel-sized .dr) to <sd>/etc/ at the same relative path, and
    assets/wallpapers/*.png to <sd>/share/wallpapers/ (_stage_wallpapers).
    Returns the number of files written."""
    written = 0
    in_profile = set(profile.get("apps_flash", [])) | set(profile.get("apps_sd", []))
    # A release ships the whole catalogue on the SD with apps_sd empty: the apps
    # already staged under <sd>/apps are on the card, so they get their icons too.
    apps_dir = sd_root / "apps"
    if apps_dir.is_dir():
        in_profile |= {p.stem for p in apps_dir.iterdir()
                       if p.is_file() and p.suffix.lower() == ".dap"}
    apps =[pair for name, pair in _manifests_by_name().items() if name in in_profile]
    cache = icons.render_cache(sd_root, board_name, apps, root=DUNEOS_ROOT)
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
    return written


def stage_sd_tree(profile: dict, stage: Path,
                  stage_apps: Callable[[Path], None]) -> int:
    """The SD tree of a profile in `stage`: the apps `stage_apps` puts there, then
    the icons and etc/ art. `dbt system deploy` copies it to the card and
    `dbt release` zips it, so the two cannot drift apart. Returns the asset count."""
    stage.mkdir(parents=True, exist_ok=True)
    stage_apps(stage)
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
        sys.exit(_no_fit_message(board_name, profile["name"], staged, capacity))

    out_path = out_dir / "sysbin.bin"
    print(f"Creating LittleFS image → {out_path}")
    _create_image(staging_dir, out_path, capacity, board_name, profile["name"])
    size_kb = out_path.stat().st_size // 1024
    print(f"  {size_kb} KB  ({capacity // 1024} KB partition)\n")

    # image_only stops before any serial resolution: `dbt qemu` must never
    # read .duneos_port, let alone touch a physical device.
    if getattr(args, "image_only", False):
        return

    resolved = serial_ports.resolve(getattr(args, "port", None))
    if resolved.refusal:
        sys.exit(resolved.refusal)
    resolved = board_reset.ensure_flashable(resolved)
    port = resolved.device

    if not port:
        print("Image ready. To flash:")
        print(f"  echo <PORT> > .duneos_port   # save for future use")
        print(f"  python dbt.py system flash --port <PORT>")
        return

    esptool = _find_esptool()
    if not esptool:
        print(f"Image ready at {out_path}")
        print("ERROR: esptool not found in PATH.")
        print("  Set DUNEOS_ESPTOOL=/path/to/esptool.py  or install it:")
        print("  pip install esptool")
        sys.exit(1)

    offset = _get_sysbin_offset(board_name)
    baud   = getattr(args, "baud", 460800)

    for note in resolved.notes:
        print(f"  {note}")
    try:
        warn_if_kernel_is_stale(esptool, port, baud, board_name,
                                resolved.reset_args(after="no-reset"))
    except Exception as exc:
        print(f"  [info] staleness check skipped ({exc}); flashing anyway")

    if resolved.cls == serial_ports.CLASS_ROM and not serial_ports.wait_for_port(port):
        sys.exit(f"ERROR: {port} did not come back after the staleness read "
                 f"(waited {serial_ports.REENUM_TIMEOUT_S:g} s); nothing was "
                 f"written. Retry, or pass --port with the current device.")

    cmd = _write_flash_cmd(esptool, port, baud, offset, out_path,
                           resolved.reset_args())
    print(f"Flashing sysbin @ {hex(offset)} via {port}…")
    print("  " + " ".join(cmd))
    result = subprocess.run(cmd)
    if result.returncode != 0:
        sys.exit(f"esptool exited with code {result.returncode}")
    print("\nFlash complete.")
