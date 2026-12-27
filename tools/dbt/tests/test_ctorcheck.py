"""A linked kernel that would not run its constructors is refused, on the three architectures. The
listings are from real images: the first is a CardPuter kernel built with PicoLibc's CMake defaults."""

import pytest

from dbt import ctorcheck

NM = """\
{start:08x} A __preinit_array_start
{start:08x} A __preinit_array_end
{start:08x} A __init_array_start
{end:08x} A __init_array_end
42009280 t _drv_ctor_null_register
42009290 t _drv_ctor_i2c_register
420c6f84 T __libc_init_array
"""
DUMP = """
duneos.elf:     file format elf32-xtensa-le

Contents of section .flash.rodata:
 3c10a7e8 44410042 80920042 90920042           DA.B...B...B
"""

XTENSA_BROKEN = """\
420c6f84:	004136        	entry	a1, 32
420c6f87:	f7d771        	l32r	a7, 420c4ee4 <pp_timer_process+0x234> (3c10a7e8 <__XT_EXCEPTION_DESCS_>)
420c6f94:	f7d581        	l32r	a8, 420c4ee8 <pp_timer_process+0x238> (3c10a7e8 <__XT_EXCEPTION_DESCS_>)
420c6fb4:	f7cd81        	l32r	a8, 420c4ee8 <pp_timer_process+0x238> (3c10a7e8 <__XT_EXCEPTION_DESCS_>)
420c6fba:	f01d      	retw.n
"""
XTENSA = """\
420c7677:	f7d271        	l32r	a7, 420c55c0 <pp_timer_process+0x234> (3c10a7e8 <__XT_EXCEPTION_DESCS_>)
420c7684:	f7d081        	l32r	a8, 420c55c4 <pp_timer_process+0x238> (3c10a7f4 <reserved_region_rtc_reserved_data>)
"""
RISCV = """\
4009d4e6:	cdc40413          	addi	s0,s0,-804 # 3c10a7e8 <__bothinit_array_start>
4009d4ea:	d2848493          	addi	s1,s1,-728 # 3c10a7f4 <reserved_region_rtcram_data>
"""
ARM = """\
1001fbc8:	3c10a7e8 	.word	0x3c10a7e8
1001fbcc:	3c10a7f4 	.word	0x3c10a7f4
"""


def problems(listing, end=0x3c10a7f4, dump=DUMP):
    return ctorcheck.problems(ctorcheck.symbols(NM.format(start=0x3c10a7e8, end=end)),
                              ctorcheck.array_words(dump), "__libc_init_array", listing)


@pytest.mark.parametrize("listing", [XTENSA, RISCV, ARM])
def test_a_kernel_that_reads_the_end_of_the_array_passes(listing):
    assert problems(listing) == []


def test_picolibcs_loop_that_ends_where_it_starts_is_refused():
    assert ["never reads __init_array_end" in p for p in problems(XTENSA_BROKEN)] == [True]


def test_an_empty_array_and_a_driver_left_out_of_it_are_refused():
    assert any("never reads" in p for p in problems(XTENSA, end=0x3c10a7e8))
    lost = problems(XTENSA, dump=DUMP.replace("90920042", "00000000"))
    assert lost == ["_drv_ctor_i2c_register is not between __init_array_start and __init_array_end"]


def test_an_image_without_a_driver_is_refused():
    syms = ctorcheck.symbols(NM.format(start=0x3c10a7e8, end=0x3c10a7f4).replace("_drv_ctor_", "other_"))
    assert ctorcheck.problems(syms, set(), "__libc_init_array", XTENSA)
