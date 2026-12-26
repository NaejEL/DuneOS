/* AC19: the scheduler's own shared state, alone on its pages, so that explore_guard.c can protect it.
 * Needs the core compiled with -fdata-sections. Added with -Wl,-T: GNU ld keeps its default script. */
SECTIONS
{
    .dsched_guard (NOLOAD) : ALIGN(4096)
    {
        __dsched_guard_start = .;
        *(.bss.dsched_g)
        *(.bss.s_service_wq)
        *(.bss.s_chain)
        . = ALIGN(4096);
        __dsched_guard_end = .;
    }
}
INSERT AFTER .bss;
