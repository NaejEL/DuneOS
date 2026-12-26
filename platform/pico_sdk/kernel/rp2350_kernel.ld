/* The kernel of the RP2350, run from flash (XIP). The boot ROM finds IMAGE_DEF in the first 4 kB and enters
 * the vectors at the start.
 *
 *   FLASH  0x10000000  the kernel's zone (boards/<board>/partitions.csv, factory)
 *   RAM    0x20000000  vectors, the code that runs while the flash is being written, data, then the heap
 *   KEPT   0x2007D000  survives a reset: the fault record, the count of failed starts, the log ring
 *   STACKn             interrupt stack of each core, in a bank of its own
 */
MEMORY
{
    FLASH  (rx)  : ORIGIN = 0x10000000, LENGTH = 2M
    RAM    (rwx) : ORIGIN = 0x20000000, LENGTH = 0x7d000
    KEPT   (rw)  : ORIGIN = 0x2007d000, LENGTH = 0x3000
    STACK0 (rw)  : ORIGIN = 0x20080000, LENGTH = 0x1000
    STACK1 (rw)  : ORIGIN = 0x20081000, LENGTH = 0x1000
}

ENTRY(Reset_Handler)

SECTIONS
{
    .boot : {
        KEEP(*(.flash_vectors))
        KEEP(*(.imagedef))
    } > FLASH

    /* Before .text, so that these files' code is placed here: the scheduler, its port and the fault path. */
    .data : ALIGN(512) {
        __data_start = .;
        KEEP(*(.vectors))
        *(.ramtext .ramtext.*)
        */dsched.o(.text .text.*)
        */dsched_class.o(.text .text.*)
        */dsched_sync.o(.text .text.*)
        */dsched_timer.o(.text .text.*)
        */dsched_rp2350.o(.text .text.*)
        */dsched_ticket_lock.o(.text .text.*)
        */dsched_port_armv8m.o(.text .text.*)
        *(.data .data.*)
        . = ALIGN(4);
        __data_end = .;
    } > RAM AT> FLASH
    __data_load = LOADADDR(.data);

    .text : {
        . = ALIGN(8);
        *(.text .text.* .time_critical.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } > FLASH

    .bss (NOLOAD) : ALIGN(16) {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM

    .vectors1 (NOLOAD) : ALIGN(512) {
        *(.vectors1)
        . = ALIGN(16);
        __heap_start = .;
    } > RAM
    __heap_end = ORIGIN(RAM) + LENGTH(RAM);

    .kept (NOLOAD) : {
        __kept_start = .;
        *(.kept)
        *(.noinit)
        __kept_end = .;
    } > KEPT

    .stack0 (NOLOAD) : { . += LENGTH(STACK0); } > STACK0
    .stack1 (NOLOAD) : { . += LENGTH(STACK1); } > STACK1

    __stack_top_core0 = ORIGIN(STACK0) + LENGTH(STACK0);
    __stack_top_core1 = ORIGIN(STACK1) + LENGTH(STACK1);

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
