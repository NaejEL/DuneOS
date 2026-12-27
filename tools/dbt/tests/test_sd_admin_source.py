"""SETTINGS-05: the SD card administration must never take the SPI bus away.

On the T-Embed the display and the CC1101 are on the card's bus; freeing it on an
eject would black the screen out. Reads
`vfs.c`, the Settings manifest, `abi.h` and `symbols.c` from the git index
(LEG-38), strips comments, and asks that:

- the eject, remount and format paths contain no `duneos_sd_slot_bus_down`;
- the file still holds exactly its two calls, each under `#if !DUNEOS_SD_BUS_SHARED`;
- Settings declares FS_WRITE, which `/dev/sdctl` asks for at call time;
- the ABI did not move, and no export row was added for the node.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
VFS_C = "kernel/duneos_kernel/src/vfs.c"
ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"
SYMBOLS_C = "kernel/duneos_kernel/src/symbols.c"
SETTINGS_YAML = "apps/user/settings/duneos.yaml"

FS_WRITE = 64
ADMIN_FUNCTIONS = (
    "duneos_vfs_sd_eject",
    "duneos_vfs_sd_remount",
    "duneos_vfs_sd_format",
    "sd_unmount_locked",
    "sd_forget_card",
    "sd_mount_card",
    "sd_fs_mount",
    "sd_fs_mount_errno",
    "sd_remember_card",
    "sd_adopt_card",
    "sd_write_label",
    "sd_fmt_bring_up",
    "sd_fmt_mkfs",
    "sd_fmt_write_label",
    "sd_fmt_mount",
    "sd_fmt_release",
)

FS_READ = 32
SD_BIN_DIR = "apps/system/bin/mount"


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text,
                  flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def function_body(src, name):
    m = re.search(r"^[A-Za-z_][\w \*]*\b" + re.escape(name) + r"\([^)]*\)\n\{\n(.*?)\n\}\n",
                  src, flags=re.S | re.M)
    assert m, f"{name}() not found in {VFS_C}"
    return m.group(1)


def test_admin_paths_do_not_free_the_bus():
    src = strip_comments(blob(VFS_C))
    for name in ADMIN_FUNCTIONS:
        assert "duneos_sd_slot_bus_down" not in function_body(src, name), name


def test_gate_is_red_on_a_freeing_path():
    src = strip_comments(blob(VFS_C)).replace(
        "int duneos_vfs_sd_eject(void)\n{\n",
        "int duneos_vfs_sd_eject(void)\n{\n    duneos_sd_slot_bus_down();\n", 1)
    assert "duneos_sd_slot_bus_down" in function_body(src, "duneos_vfs_sd_eject")


def test_vfs_keeps_exactly_its_two_bus_frees():
    src = strip_comments(blob(VFS_C))
    lines = src.split("\n")
    calls = [i for i, line in enumerate(lines) if "duneos_sd_slot_bus_down(" in line]
    assert len(calls) == 2, calls
    for i in calls:
        guard = next(line.strip() for line in reversed(lines[:i])
                     if line.lstrip().startswith(("#if", "#else", "#endif")))
        assert guard == "#if !DUNEOS_SD_BUS_SHARED", (i, guard)


def test_remount_does_not_redo_the_sibling_chip_selects():
    src = strip_comments(blob(VFS_C))
    body = function_body(src, "sd_mount_sequence")
    start = body.index("DUNEOS_SD_SIBLING_CS_PINS")
    assert "if (boot)" in body[:start]


def test_settings_manifest_declares_fs_write():
    text = blob(SETTINGS_YAML)
    m = re.search(r"^permissions:\s*(\d+)", text, flags=re.M)
    assert m, "no permissions: in the Settings manifest"
    assert int(m.group(1)) & FS_WRITE


def test_the_abi_did_not_move():
    abi = blob(ABI_H)
    abi_version = int(re.search(r"#define\s+DUNEOS_ABI_VERSION\s+(\d+)\b", abi).group(1))
    assert abi_version >= 6
    assert re.search(r'DUNEOS_VERSION_STRING\s+"0\.%d\.\d+"' % abi_version, abi)


def test_the_node_adds_no_export():
    symbols = blob(SYMBOLS_C)
    assert not re.search(r'SYM(_P)?\(\s*"[^"]*sd(ctl|_admin|_eject)', symbols)
    assert "sdctl" not in symbols


# --- SDTOOL-01 -------------------------------------------------------------


def _sd_bin_sources():
    names = [p for p in git("ls-files", "--", SD_BIN_DIR).splitlines()
             if p.endswith(".c")]
    return {n: strip_comments(blob(n)) for n in names}


def _static_objects(src):
    """Non-const `static` data at file or block scope. A `static` function has a
    `(` before any `;`, `=` or `[`; a `const` object is read-only."""
    bad = []
    for m in re.finditer(r"^[ \t]*static\b([^;{()=\[]*)[;=\[]", src, flags=re.M):
        if re.search(r"\bconst\b", m.group(1)):
            continue
        bad.append(m.group(0).strip())
    return bad


def test_mount_manifest_reads_and_writes():
    text = blob(f"{SD_BIN_DIR}/duneos.yaml")
    assert re.search(r"^name:\s*mount\s*$", text, flags=re.M)
    m = re.search(r"^permissions:\s*(\d+)", text, flags=re.M)
    assert m and int(m.group(1)) == FS_READ | FS_WRITE == 96
    assert not re.search(r"^heap_size\s*:", text, flags=re.M)


def test_sd_bin_reads_its_args_through_the_shared_helper():
    assert "duneos_bin_args(" in strip_comments(blob(f"{SD_BIN_DIR}/mount.c"))


def test_sd_bin_honours_the_captured_contract():
    sources = _sd_bin_sources()
    assert f"{SD_BIN_DIR}/mount.c" in sources
    for name, src in sources.items():
        assert "pthread_create" not in src, name
        assert _static_objects(src) == [], name


def test_static_gate_is_red_on_an_injected_buffer():
    src = strip_comments(blob(f"{SD_BIN_DIR}/mount.c")) + "\nstatic char buf[64];\n"
    assert _static_objects(src) == ["static char buf["]
    assert _static_objects("    static int counter = 0;\n")
    assert _static_objects('static const char k[] = "x";\n') == []
    assert _static_objects("static int helper(int a)\n{\n") == []


SLOT_SPI = "kernel/duneos_kernel/src/drivers/storage/sd_slot_spi.c"
SLOT_SDMMC = "kernel/duneos_kernel/src/drivers/storage/sd_slot_sdmmc.c"


def _host_names(src):
    return re.findall(r"\bsdmmc_host_t\s+(\w+)\s*=", src)


def _all_guarded(src):
    return all(re.search(rf"\b{n}\.do_transaction\s*=\s*transaction_guarded\s*;", src)
               for n in _host_names(src))


def test_every_host_is_the_guarded_one():
    src = strip_comments(blob(SLOT_SDMMC))
    assert _host_names(src), "no sdmmc_host_t is initialised"
    assert _all_guarded(src)
    assert "duneos_vfs_sd_enter(" in function_body(src, "transaction_inner")


def test_host_gate_is_red_on_an_unguarded_host():
    src = strip_comments(blob(SLOT_SDMMC)).replace(
        "host.do_transaction = transaction_guarded;", "", 1)
    assert not _all_guarded(src)


def test_an_operation_of_the_spi_card_takes_the_command_lock_and_gives_it_back():
    src = strip_comments(blob(SLOT_SPI))
    begin = function_body(src, "host_begin")
    assert begin.index("duneos_vfs_sd_enter(") < begin.index("duneos_hal_spi_acquire(")
    end = function_body(src, "host_end")
    assert end.index("duneos_hal_spi_release(") < end.index("duneos_vfs_sd_leave(")
    assert ".begin = host_begin, .end = host_end, .command = host_command" in src


VFS_FAT_C = "kernel/duneos_kernel/src/vfs/vfs_fat.c"
MOUNT_PATH_FUNCTIONS = ("duneos_vfs_mount_sd", "sd_mount_sequence", "sd_mount_card",
                        "sd_fs_mount", "duneos_vfs_sd_remount")


def _formats(body):
    return re.findall(r"\b(duneos_fat_format|duneos_fat_mkfs_card|f_mkfs|mkfs_drive)\(", body)


def test_no_mount_ever_formats_by_itself():
    """A card is erased by an explicit FORMAT only: no function of the boot or
    remount path formats, and the FAT mount itself has no mkfs in it."""
    src = strip_comments(blob(VFS_C))
    for name in MOUNT_PATH_FUNCTIONS:
        assert _formats(function_body(src, name)) == [], name
    assert _formats(function_body(strip_comments(blob(VFS_FAT_C)), "duneos_fat_mount")) == []
    for path in (SLOT_SPI, SLOT_SDMMC):
        assert _formats(strip_comments(blob(path))) == [], path
        assert "duneos_sd_card_erase" not in blob(path), path


def test_format_gate_is_red_on_an_auto_format():
    src = strip_comments(blob(VFS_C)).replace(
        "    return duneos_fat_mount(s_fat, card);",
        "    duneos_fat_format(s_fat);\n    return duneos_fat_mount(s_fat, card);", 1)
    assert _formats(function_body(src, "sd_fs_mount")) == ["duneos_fat_format"]


def test_the_format_path_functions_exist_and_never_free_the_bus():
    src = strip_comments(blob(VFS_C))
    for name in ADMIN_FUNCTIONS:
        assert "duneos_sd_slot_bus_down" not in function_body(src, name), name


def _brings_bus_up_before_the_card(src, name):
    body = function_body(src, name)
    bus = body.find("duneos_sd_slot_bus_up(")
    card = body.find("duneos_sd_slot_open(")
    return 0 <= bus < card


def test_unmounted_format_brings_the_bus_up_before_the_card():
    src = strip_comments(blob(VFS_C))
    assert _brings_bus_up_before_the_card(src, "sd_fmt_bring_up")
    assert "duneos_sd_slot_bus_up(" in function_body(src, "sd_mount_sequence")


def test_bus_bring_up_gate_is_red_when_the_call_is_removed():
    src = strip_comments(blob(VFS_C)).replace(
        "int rc = duneos_sd_slot_bus_up();\n    if (rc == 0) rc = duneos_sd_slot_open",
        "int rc = 0;\n    if (rc == 0) rc = duneos_sd_slot_open", 1)
    assert not _brings_bus_up_before_the_card(src, "sd_fmt_bring_up")


def test_the_format_path_gate_is_red_on_a_freeing_function():
    src = strip_comments(blob(VFS_C)).replace(
        "static void sd_forget_card(void)\n{\n",
        "static void sd_forget_card(void)\n{\n    duneos_sd_slot_bus_down();\n", 1)
    assert "duneos_sd_slot_bus_down" in function_body(src, "sd_forget_card")
