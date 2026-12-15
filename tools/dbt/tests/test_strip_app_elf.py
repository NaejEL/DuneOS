"""A .dap is stripped of every section the loader never reads (sysbin size).

The ET_REL is built here with the host compiler (-m32 gives the same ELF32
container the loader parses); nothing is read from a build directory (LEG-38).
"""

import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import symcheck  # noqa: E402
from dbt.builder import STRIP_SECTIONS, strip_app_elf, strip_cmd  # noqa: E402

SOURCE = r'''
extern int duneos_import(int);
int duneos_exported_data = 3;
__attribute__((section(".duneos_manifest"), used))
const char manifest[] = "{}";
__attribute__((section(".xt.prop"), used)) const char prop[64] = "p";
__attribute__((section(".xt.lit"), used)) const char lit[16] = "l";
__attribute__((section(".xtensa.info"), used)) const char info[16] = "i";
static int local_helper(int v) { return v + duneos_exported_data; }
int (*volatile local_ref)(int) = local_helper;
int app_main(int v) { return duneos_import(local_ref(v)); }
'''


def tool(name):
    path = shutil.which(name)
    assert path, f"binutils `{name}` is needed by this test"
    return path


def build(tmp_path) -> Path:
    src = tmp_path / "t.c"
    src.write_text(SOURCE)
    obj, elf = tmp_path / "t.o", tmp_path / "app.elf"
    subprocess.run(["gcc", "-m32", "-c", "-O0", "-ffreestanding", "-fno-pic", str(src),
                    "-o", str(obj)], check=True)
    subprocess.run(["gcc", "-m32", "-r", "-nostdlib", str(obj), "-o", str(elf)],
                   check=True)
    return elf


def sections(elf):
    out = subprocess.run([tool("readelf"), "-S", "--wide", str(elf)],
                         capture_output=True, text=True, check=True).stdout
    return {tok.split("]")[-1].strip().split()[0]
            for tok in out.splitlines() if "] ." in tok
            for tok in [tok[tok.index("]"):]]}


def symbols(elf):
    out = subprocess.run([tool("nm"), str(elf)], capture_output=True,
                         text=True, check=True).stdout
    return {line.split()[-1]: line.split()[-2] for line in out.splitlines()
            if len(line.split()) >= 2}


def test_the_command_removes_each_named_section_and_unneeded_symbols():
    cmd = strip_cmd("objcopy", Path("a.elf"))
    assert "--strip-unneeded" in cmd and cmd[-1] == "a.elf"
    for name in STRIP_SECTIONS:
        assert cmd[cmd.index(name) - 1] == "-R"


def test_stripping_drops_only_what_the_loader_ignores(tmp_path):
    elf = build(tmp_path)
    before = sections(elf)
    assert {".xt.prop", ".xt.lit", ".xtensa.info", ".comment"} <= before
    assert strip_app_elf(elf, tool("objcopy"))
    after = sections(elf)
    for gone in STRIP_SECTIONS:
        assert gone not in after
    for kept in (".text", ".data", ".duneos_manifest", ".symtab", ".strtab"):
        assert kept in after, kept
    assert any(n in after for n in (".rela.text", ".rel.text"))
    assert not any(n.endswith("xt.prop") or n.endswith("xt.lit") for n in after)


def test_stripping_keeps_every_symbol_the_loader_resolves(tmp_path):
    elf = build(tmp_path)
    before_imports = symcheck.undefined_symbols(elf.read_bytes())
    before = symbols(elf)
    assert strip_app_elf(elf, tool("objcopy"))
    after = symbols(elf)
    assert symcheck.undefined_symbols(elf.read_bytes()) == before_imports
    assert before_imports == ["duneos_import"]
    for name in ("app_main", "duneos_exported_data", "duneos_import"):
        assert after[name] == before[name]


def test_a_local_symbol_a_relocation_names_survives(tmp_path):
    elf = build(tmp_path)
    assert strip_app_elf(elf, tool("objcopy"))
    relocs = subprocess.run([tool("readelf"), "-r", "--wide", str(elf)],
                            capture_output=True, text=True, check=True).stdout
    assert "duneos_import" in relocs
    assert ".text" in relocs
