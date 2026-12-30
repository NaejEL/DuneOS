"""The two checks an image on DuneOS's own scheduler passes at each build: what an interrupt reaches during a flash write
stays in internal RAM (dbt.iramcheck), and nothing new calls FreeRTOS (dbt.rtos_ledger)."""

from dbt import iramcheck, rtos_ledger

RAM = """
40380000 <isr>:
40380000:	004136        	entry	a1, 32
40380003:	f2de81        	l32r	a8, 40378000 <_iram_text_start> (3fc93000 <g_state>)
40380006:	001816        	beqz	a8, 40380010 <isr+0x10>
40380009:	0005a5        	call8	40380100 <helper>
4038000c:	f01d      	retw.n
4038000e:	000000        	ill
40380010:	f01d      	retw.n
40380100 <helper>:
40380100:	004136        	entry	a1, 32
40380103:	f2de81        	l32r	a8, 40378004 <_iram_text_start+0x4> ({target})
40380106:	0008e0        	{call}
40380109:	f01d      	retw.n
4038010c <unreached>:
4038010c:	f2de81        	l32r	a8, 40378004 <_iram_text_start+0x4> (42000000 <never>)
"""


def found(target, call="callx8	a8"):
    code = iramcheck.Code(lambda start: "" if start else RAM.format(target=target, call=call))
    return iramcheck.problems(code, roots=("isr",), required=("isr",))


def test_a_path_that_stays_in_ram_and_rom_passes():
    assert found("40001b0c <ets_printf>") == []
    assert found("600c0030 <SYSTEM+0x30>", "memw") == []


def test_a_call_into_flash_is_named_with_the_way_to_it():
    assert found("42012340 <vListInsert>") == ["isr -> helper calls vListInsert, in flash at 0x42012340"]


def test_a_table_or_a_string_in_flash_is_found_too():
    assert found("3c0a1000 <nice_table>", "l32i	a8, a8, 0") == ["isr -> helper reads nice_table, in flash at 0x3c0a1000"]


def test_an_address_that_only_ends_in_a_panic_is_accepted():
    assert found("3c0a1000", "call8	40380200 <esp_system_abort>") == []


def test_a_root_that_moved_to_flash_is_found():
    code = iramcheck.Code(lambda start: "" if start else RAM.format(target="40001b0c <ets_printf>", call="callx8	a8"))
    assert iramcheck.problems(code, roots=("isr", "gone"), required=("isr", "gone")) == [
        "gone: not found in internal RAM (moved to flash, renamed, or no longer linked)"]


def test_a_root_linked_in_the_flash_is_found_even_when_an_image_may_lack_it():
    table = ("42096ae0 l     F .flash.text\t00000010 is_from_isr\n"
             "40376d7c g     F .iram0.text\t00000020 wb_queue_send_from_isr\n")
    assert iramcheck.moved(table, ("is_from_isr", "wb_queue_send_from_isr", "gone")) == ["is_from_isr: in the flash"]


def test_the_hook_table_of_the_scheduler_in_the_flash_is_refused():
    planted = "3c0a1000 l     O .flash.rodata\t0000000c s_hooks\n"
    assert iramcheck.moved(planted) == ["s_hooks: a table read by the timer interrupt is in the flash"]
    assert iramcheck.moved("3fc90000 l     O .dram0.data\t0000000c s_hooks\n") == []


def test_a_branch_target_that_the_disassembler_read_over_is_read_again():
    """Padding before a loop: the linear listing decodes it with the first bytes of the target, and misses a call."""
    whole = """
40380000 <isr>:
40380000:	004136        	entry	a1, 32
40380003:	000146        	j	4038000c <isr+0xc>
40380006:	20a200        	or	a10, a2, a0
4038000a:	40ffe500      	garbage
4038000e:	f01d      	retw.n
"""
    again = "4038000c:	0005a5        	call8	42000100 <in_flash>\n4038000f:	f01d      	retw.n\n"
    code = iramcheck.Code(lambda start: again if start == 0x4038000c else whole)
    assert iramcheck.problems(code, roots=("isr",), required=("isr",)) == [
        "isr calls in_flash, in flash at 0x42000100"]


MAP = """
Linker script and memory map

 .text.used     0x0000000042000000       0x10 esp-idf/lib/liblib.a(one.c.obj)
 .text.dropped  0x0000000000000000       0x10 esp-idf/lib/liblib.a(one.c.obj)
"""
RELOCS = """
one.c.obj:     file format elf32-xtensa-le

RELOCATION RECORDS FOR [.literal.used]:
OFFSET   TYPE              VALUE
00000000 R_XTENSA_32       xQueueReceive
00000004 R_XTENSA_32       other

RELOCATION RECORDS FOR [.text.dropped]:
OFFSET   TYPE              VALUE
00000000 R_XTENSA_SLOT0_OP  vTaskDelay
"""


def test_only_the_sections_kept_in_the_image_count():
    kept = rtos_ledger.kept_sections(MAP)["esp-idf/lib/liblib.a"]
    assert rtos_ledger.relocated_names(RELOCS, kept, {"xQueueReceive", "vTaskDelay"}) == {"xQueueReceive"}


def test_a_new_call_is_refused_and_a_call_that_went_away_is_not():
    ledger = {"a.a": {"vTaskDelay", "xQueueReceive"}}
    assert rtos_ledger.compare({"a.a": {"vTaskDelay"}}, ledger) == []
    assert rtos_ledger.compare({"a.a": {"vTaskDelete"}, "b.a": {"vTaskDelay"}}, ledger) == [
        "a.a calls vTaskDelete", "b.a calls vTaskDelay"]
