/* bare_main.c — the first image to try on a chip: the console, the commands and the way back, on core 0 only. */
#include "duneos/dsched_port.h"
#include "image.h"

const char image_name[] = "bare";

void image_core1_main(void)
{
    for (;;) {
    }
}

void image_main(void)
{
    dsched_port_irq_restore(dsched_port_irq_off() & ~7u);
    image_doing("console");
    image_print("ready: type help\r\n");
    image_finished();
    uint64_t next = 0u;
    for (unsigned n = 0u;;) {
        image_beat(0u);
        image_poll();
        if (image_wall_us() >= next) {
            next = image_wall_us() + 5000000u;
            image_printf("alive %u s\r\n", 5u * n++);
        }
    }
}

/* The scheduler's entry points, which the port calls and this image does not have. */
void *dsched_switch(void *saved)
{
    (void)saved;
    dsched_port_panic("switch");
}
void dsched_stack_fault(void) { dsched_port_panic("stack fault"); }
void dsched_task_exit(void) { dsched_port_panic("task exit"); }
void dsched_on_timer(void) { }
void dsched_on_ipi(void) { }
