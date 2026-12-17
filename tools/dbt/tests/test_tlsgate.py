"""OSAL-03 - an app that carries thread-local storage is refused.

Crafted `readelf` text; the first fixture is what `__thread int x;` compiles to
on Xtensa.
"""

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import tlsgate  # noqa: E402

CLEAN_SECTIONS = """\
  [ 1] .literal          PROGBITS        00000000 000034 000004 00  AX  0   0  4
  [ 3] .text             PROGBITS        00000000 000038 00001f 00  AX  0   0  4
  [ 6] .bss              NOBITS          00000000 000057 000000 00  WA  0   0  1
"""
CLEAN_RELOCS = """\
Relocation section '.rela.text' at offset 0x1ec contains 1 entry:
 Offset     Info    Type                Sym. Value  Symbol's Name + Addend
00000008  00000614 R_XTENSA_SLOT0_OP      00000000   .literal + 0
"""
THREAD_SECTIONS = CLEAN_SECTIONS + """\
  [ 7] .tbss             NOBITS          00000000 000058 000004 00 WAT  0   0  4
"""
THREAD_RELOCS = CLEAN_RELOCS + """\
Relocation section '.rela.literal' at offset 0x1e0 contains 1 entry:
 Offset     Info    Type                Sym. Value  Symbol's Name + Addend
00000000  00000b35 R_XTENSA_TLS_TPOFF     00000000   x + 0
"""
RISCV_RELOCS = """\
00000004  00000e17 R_RISCV_TPREL_HI20     00000000   errno + 0
00000008  00000e18 R_RISCV_TLS_GD_HI20    00000000   other + 0
0000000c  00000a12 R_RISCV_CALL           00000000   f + 0
"""


def test_a_clean_app_passes():
    assert tlsgate.tls_violations(CLEAN_SECTIONS, CLEAN_RELOCS) == []


def test_a_thread_local_variable_is_refused_by_section_and_relocation():
    bad = tlsgate.tls_violations(THREAD_SECTIONS, THREAD_RELOCS)
    assert "section .tbss" in bad
    assert "relocation R_XTENSA_TLS_TPOFF against x" in bad


def test_tdata_sections_are_refused():
    text = "  [ 4] .tdata            PROGBITS        00000000 000058 000004 00 WAT  0   0  4\n"
    assert tlsgate.tls_violations(text, "") == ["section .tdata"]


def test_riscv_tls_relocations_are_refused_and_others_are_not():
    bad = tlsgate.tls_violations("", RISCV_RELOCS)
    assert bad == ["relocation R_RISCV_TPREL_HI20 against errno",
                   "relocation R_RISCV_TLS_GD_HI20 against other"]
