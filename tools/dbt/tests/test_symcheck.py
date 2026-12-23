"""LOADER-01 - the build gate that refuses an app importing an unexported name.

The ELF under test is assembled byte by byte here; the export list is read
from the git index. Nothing comes from a build directory (LEG-38).
"""

import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import symcheck  # noqa: E402

STB_GLOBAL, STB_WEAK = 1, 2


def make_rel(symbols):
    """A minimal ET_REL: symbols is [(name, bind, defined)]."""
    strtab = b"\0"
    entries = [struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)]
    for name, bind, defined in symbols:
        entries.append(struct.pack("<IIIBBH", len(strtab), 0, 0, bind << 4, 0,
                                   1 if defined else 0))
        strtab += name.encode() + b"\0"
    symtab = b"".join(entries)

    ehsize = 52
    sym_off = ehsize
    str_off = sym_off + len(symtab)
    shoff = str_off + len(strtab)
    null_sh = bytes(40)
    sym_sh = struct.pack("<IIIIIIIIII", 0, 2, 0, 0, sym_off,
                         len(symtab), 2, 0, 4, 16)
    str_sh = struct.pack("<IIIIIIIIII", 0, 3, 0, 0, str_off, len(strtab), 0, 0,
                         1, 0)
    ehdr = (b"\x7fELF" + bytes([1, 1, 1]) + bytes(9)
            + struct.pack("<HHIIIIIHHHHHH", 1, 94, 1, 0, 0, shoff, 0, ehsize,
                          0, 0, 40, 3, 0))
    return ehdr + symtab + strtab + null_sh + sym_sh + str_sh


def symbols_c():
    return subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", f":{symcheck.SYMBOLS_C}"],
        capture_output=True, check=True).stdout.decode()


def test_exported_names_come_from_the_symbols_table():
    names = symcheck.exported_names(symbols_c())
    assert {"strchr", "memcpy", "strlen"} <= names
    assert "strpbrk" not in names


def test_exported_names_reads_plain_and_permissioned_rows():
    text = '    SYM("a_plain", f),\n    SYM_P("a_gated", g, PERM),\n'
    assert symcheck.exported_names(text) == {"a_plain", "a_gated"}


def test_missing_export_is_reported_by_name():
    elf = make_rel([("strchr", STB_GLOBAL, False),
                    ("strpbrk", STB_GLOBAL, False),
                    ("app_main", STB_GLOBAL, True)])
    assert symcheck.missing_exports(elf, {"strchr"}) == ["strpbrk"]


def test_every_import_exported_passes():
    elf = make_rel([("strchr", STB_GLOBAL, False),
                    ("app_main", STB_GLOBAL, True)])
    assert symcheck.missing_exports(elf, {"strchr"}) == []


def test_defined_symbols_are_not_imports():
    elf = make_rel([("helper", STB_GLOBAL, True)])
    assert symcheck.undefined_symbols(elf) == []


def test_weak_undefined_symbol_is_not_a_miss():
    elf = make_rel([("maybe", STB_WEAK, False)])
    assert symcheck.missing_exports(elf, set()) == []


def test_check_elf_reads_the_files(tmp_path):
    elf = tmp_path / "app.elf"
    elf.write_bytes(make_rel([("gone", STB_GLOBAL, False)]))
    table = tmp_path / "symbols.c"
    table.write_text('SYM("here", x),\n')
    assert symcheck.check_elf(elf, table) == ["gone"]


@pytest.mark.parametrize("blob", [b"", b"not an elf at all" * 8,
                                  b"\x7fELF\x02\x01\x01" + bytes(60)])
def test_a_non_elf32_input_is_an_error_not_a_pass(blob):
    with pytest.raises(symcheck.ElfFormatError):
        symcheck.undefined_symbols(blob)


def test_a_name_past_the_string_table_is_an_error():
    elf = bytearray(make_rel([("x", STB_GLOBAL, False)]))
    sym_off = 52 + 16
    struct.pack_into("<I", elf, sym_off, 0x7fff)
    with pytest.raises(symcheck.ElfFormatError):
        symcheck.undefined_symbols(bytes(elf))


GUARDED_C = (
    'SYM("always", a),\n'
    '#ifdef CONFIG_DUNEOS_DRV_WIFI\n'
    'SYM("wifi_only", b),\n'
    '#else\n'
    'SYM("no_wifi_only", c),\n'
    '#endif\n'
    '#ifdef CONFIG_DUNEOS_DRV_USB_CDC\n'
    'SYM("cdc_only", d),\n'
    '#endif\n'
    '#ifdef CONFIG_SOMETHING_ELSE\n'
    'SYM("unknown_cond", e),\n'
    '#endif\n'
    'SYM("tail", f),\n')


def test_rows_under_a_disabled_driver_are_not_exported():
    names = symcheck.exported_names(GUARDED_C, set())
    assert names == {"always", "no_wifi_only", "unknown_cond", "tail"}


def test_rows_under_an_enabled_driver_are_exported():
    names = symcheck.exported_names(
        GUARDED_C, {"CONFIG_DUNEOS_DRV_WIFI", "CONFIG_DUNEOS_DRV_USB_CDC"})
    assert names == {"always", "wifi_only", "cdc_only", "unknown_cond", "tail"}


def test_no_config_set_keeps_every_row():
    assert len(symcheck.exported_names(GUARDED_C)) == 6


def test_board_configs_follow_bspgen():
    assert symcheck.board_configs({}) == set()
    assert symcheck.board_configs({"wifi": True}) == {"CONFIG_DUNEOS_DRV_WIFI", "CONFIG_DUNEOS_NET"}
    assert symcheck.board_configs({"network": [{"interface": "rmii"}]}) == {"CONFIG_DUNEOS_NET"}
    assert symcheck.board_configs({"wifi": False, "network": []}) == set()
    otg_cdc = {"usb": {"mode": "otg", "cdc": {"enabled": True}}}
    assert symcheck.board_configs(otg_cdc) == {"CONFIG_DUNEOS_DRV_USB_CDC"}
    assert symcheck.board_configs(
        {"usb": {"mode": "jtag", "cdc": {"enabled": True}}}) == set()


def _fixture(tmp_path, monkeypatch, imports):
    from dbt import builder
    sym_dir = tmp_path / Path(symcheck.SYMBOLS_C).parent
    sym_dir.mkdir(parents=True)
    (tmp_path / symcheck.SYMBOLS_C).write_text(
        'SYM("strchr", x),\nSYM_P("unlink", (void *)u, DUNEOS_PERM_FS_WRITE),\n')
    abi = tmp_path / symcheck.ABI_H
    abi.parent.mkdir(parents=True)
    abi.write_text("#define DUNEOS_PERM_FS_WRITE    (1u << 6)\n")
    monkeypatch.setattr(builder, "DUNEOS_ROOT", tmp_path)
    elf = tmp_path / "app.elf"
    elf.write_bytes(make_rel(imports))
    return builder, elf


def test_post_link_check_refuses_and_removes_the_elf(tmp_path, monkeypatch):
    builder, elf = _fixture(tmp_path, monkeypatch,
                            [("strchr", STB_GLOBAL, False),
                             ("strpbrk", STB_GLOBAL, False)])
    assert builder.check_app_imports(elf, {}) is False
    assert not elf.exists()


def test_post_link_check_keeps_a_clean_elf(tmp_path, monkeypatch):
    builder, elf = _fixture(tmp_path, monkeypatch,
                            [("strchr", STB_GLOBAL, False)])
    assert builder.check_app_imports(elf, {}) is True
    assert elf.exists()


def test_post_link_check_fails_on_an_unreadable_elf(tmp_path, monkeypatch):
    builder, elf = _fixture(tmp_path, monkeypatch, [])
    elf.write_bytes(b"junk")
    assert builder.check_app_imports(elf, {}) is False


def test_build_single_calls_the_post_link_check():
    src = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", ":tools/dbt/builder.py"],
        capture_output=True, check=True).stdout.decode()
    assert src.index("if not check_app_imports(elf") > src.index("LD  {elf.name}")


def test_exported_perms_reads_the_permission_token():
    text = ('SYM("a", f),\n'
            'SYM_P("b", (void *)g, DUNEOS_PERM_NET),\n')
    assert symcheck.exported_perms(text) == {"a": None,
                                             "b": "DUNEOS_PERM_NET"}


def test_permission_bits_come_from_abi_h():
    text = "#define DUNEOS_PERM_NET (1u << 4)\n#define DUNEOS_PERM_FB (1u << 9)\n"
    assert symcheck.permission_bits(text) == {"DUNEOS_PERM_NET": 16,
                                              "DUNEOS_PERM_FB": 512}


def test_real_symbols_c_gated_rows_resolve_to_known_bits():
    abi = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", f":{symcheck.ABI_H}"],
        capture_output=True, check=True).stdout.decode()
    bits = symcheck.permission_bits(abi)
    gated = {t for t in symcheck.exported_perms(symbols_c()).values() if t}
    assert gated and gated <= set(bits)


def test_import_without_the_permission_bit_is_denied():
    elf = make_rel([("socket", STB_GLOBAL, False),
                    ("strchr", STB_GLOBAL, False)])
    exported = {"socket": "DUNEOS_PERM_NET", "strchr": None}
    bits = {"DUNEOS_PERM_NET": 16}
    assert symcheck.denied_imports(elf, exported, bits, 0) == [
        ("socket", "DUNEOS_PERM_NET")]
    assert symcheck.denied_imports(elf, exported, bits, 16) == []


def test_weak_import_without_the_permission_bit_is_not_denied():
    elf = make_rel([("socket", STB_WEAK, False)])
    assert symcheck.denied_imports(
        elf, {"socket": "DUNEOS_PERM_NET"}, {"DUNEOS_PERM_NET": 16}, 0) == []


def test_post_link_check_refuses_a_permission_denied_import(tmp_path,
                                                            monkeypatch):
    builder, elf = _fixture(tmp_path, monkeypatch,
                            [("unlink", STB_GLOBAL, False)])
    assert builder.check_app_imports(elf, {}, 0) is False
    assert not elf.exists()


def test_post_link_check_accepts_the_import_with_the_bit(tmp_path,
                                                         monkeypatch):
    builder, elf = _fixture(tmp_path, monkeypatch,
                            [("unlink", STB_GLOBAL, False)])
    assert builder.check_app_imports(elf, {}, 1 << 6) is True
    assert elf.exists()


# --- the __atomic_* libcalls of a RISC-V core without the A extension ---------

ATOMIC_IMPORTS = [("__atomic_exchange_4", STB_GLOBAL, False),
                  ("__atomic_fetch_add_4", STB_GLOBAL, False)]


def test_only_a_riscv_cpu_without_the_a_extension_takes_the_atomic_rows():
    assert symcheck.RISCV_NO_ATOMIC in symcheck.board_configs({"cpu": "esp32c3"})
    for cpu in ("esp32p4", "esp32c6", "esp32s3", "esp32"):
        assert symcheck.RISCV_NO_ATOMIC not in symcheck.board_configs({"cpu": cpu}), cpu


def test_the_tracked_table_exports_the_atomic_libcalls_to_the_c3_alone():
    text = symbols_c()
    elf = make_rel(ATOMIC_IMPORTS)
    c3 = symcheck.exported_names(text, symcheck.board_configs({"cpu": "esp32c3"}))
    assert symcheck.missing_exports(elf, c3) == []
    for cpu in ("esp32p4", "esp32s3"):
        names = symcheck.exported_names(text, symcheck.board_configs({"cpu": cpu}))
        assert symcheck.missing_exports(elf, names) == [
            "__atomic_exchange_4", "__atomic_fetch_add_4"], cpu


def test_the_atomic_rows_sit_under_the_isa_guard_and_cover_each_size():
    text = symbols_c()
    start = text.index("    SYM(\"__atomic_exchange_1\"")
    guard = text.rfind("#if", 0, start)
    assert text[guard:text.index("\n", guard)] == symcheck._NO_A_GUARD
    assert text.index("#endif", start) > text.index("SYM(\"__atomic_test_and_set\"")
    for n in (1, 2, 4):
        for op in ("exchange", "compare_exchange", "fetch_add", "fetch_sub", "fetch_and",
                   "fetch_or", "fetch_xor", "fetch_nand", "add_fetch", "nand_fetch"):
            assert f'SYM("__atomic_{op}_{n}",' in text, (op, n)
