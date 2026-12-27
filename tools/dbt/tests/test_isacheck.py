"""A C library built for another chip's core is found, and does not get another chip's cache key."""

import sys

import pytest

from dbt import applibc, isacheck

# `objdump -d` of the ESP32's own tool: it has no name for SALTU and prints another one.
ARCHIVE = """In archive libc.a:

vfprintf.c.obj:     file format elf32-xtensa-le

Disassembly of section .text.vfprintf:

00000000 <vfprintf>:
   0:\t006136        \tentry\ta1, 48
{extra}   6:\t9fc9b2        \taddi\ta11, a9, -97
   9:\taa0b      \taddi.n\ta10, a10, -1
   b:\t63aab0        \tminu\ta10, a10, a11
"""


@pytest.mark.parametrize("extra, found", [
    ("", {}),
    ("   3:\t62aab0        \tlsi\tf11, a10, 0x188\n", {"vfprintf.c.obj": 1}),
    ("   3:\t72aab0        \tlsi\tf11, a10, 0x1c8\n", {"vfprintf.c.obj": 1}),
])
def test_the_word_is_found_whatever_its_name(extra, found):
    assert isacheck.salt_members(ARCHIVE.format(extra=extra)) == found


def test_which_cores_lack_it():
    line = "#define __XTENSA_MARCH_EARLIEST {}\n"
    assert isacheck.lacks_salt(line.format(260003))
    assert not isacheck.lacks_salt(line.format(270012))
    assert not isacheck.lacks_salt("#define __riscv 1\n")


def test_arch_tags_of_a_riscv_and_an_arm_object():
    riscv = '  Tag_RISCV_arch: "rv32i2p1_m2p0"\n  Tag_RISCV_stack_align: 16-bytes\n'
    assert isacheck.arch_tags(riscv * 2) == {"rv32i2p1_m2p0"}
    assert isacheck.arch_tags('  Tag_CPU_name: "8-M.MAIN"\n  Tag_CPU_arch: v8-M.mainline\n') == {
        "8-M.MAIN", "v8-M.mainline"}


def test_two_chips_of_one_toolchain_get_two_keys(tmp_path):
    ids = []
    for chip, march in (("esp32", 260003), ("esp32s3", 270012)):
        cc = tmp_path / f"xtensa-{chip}-elf-gcc"
        cc.write_text(f"#!{sys.executable}\nimport sys\n"
                      "print('xtensa-esp-elf-gcc 15.2.0' if '--version' in sys.argv else "
                      f"'#define __XTENSA_MARCH_EARLIEST {march}')\n")
        cc.chmod(0o755)
        ids.append(applibc._compiler_id(cc))
    assert ids[0] != ids[1]
    assert applibc.cache_key("1.8.10", ids[0], []) != applibc.cache_key("1.8.10", ids[1], [])


def test_loop_and_vector_instructions_of_a_riscv_library_are_seen():
    text = ("   0:\t00c5a02b          \tesp.lp.setup\tx0,a1,18 <f+0x18>\n"
            "   4:\t0141                \tcm.nop\n   6:\t00052783          \tlw\ta5,0(a0) # esp.x\n")
    assert isacheck._ESP.findall(text) == ["esp.lp.setup"]
