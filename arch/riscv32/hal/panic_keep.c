/*
 * panic_keep.c — where a panic was, into the dmesg ring, before ESP-IDF's handler prints its own text
 * on a port that may have no reader and resets the chip. RISC-V keeps no chain of frames: the last line
 * is every word at the top of the stack that points into the kernel's code, callers among them.
 */
#include "duneos/osal.h"

#include "esp_memory_utils.h"
#include "esp_private/panic_internal.h"
#include "riscv/rvruntime-frames.h"

#include <stdbool.h>
#include <stdint.h>

#define STACK_WORDS 256
#define CALLS_MAX   24

extern const char _iram_text_start[], _iram_text_end[], _text_start[], _text_end[];

static bool is_kernel_code(uint32_t a)
{
    return (a >= (uintptr_t)_iram_text_start && a < (uintptr_t)_iram_text_end) ||
           (a >= (uintptr_t)_text_start && a < (uintptr_t)_text_end);
}

void __real_esp_panic_handler(panic_info_t *info);

void __wrap_esp_panic_handler(panic_info_t *info)
{
    const RvExcFrame *f = info->frame;
    const char *why = g_panic_abort && g_panic_abort_details ? g_panic_abort_details : info->reason;
    osal_panic_print("[KERN] panic: %s, task=%s core=%d\n", why ? why : "?", osal_task_name(osal_task_current()),
                     info->core);
    if (f) {
        osal_panic_print("[KERN] cause=%d pc=0x%08x ra=0x%08x sp=0x%08x vaddr=0x%08x\n", (int)f->mcause,
                         (unsigned)f->mepc, (unsigned)f->ra, (unsigned)f->sp, (unsigned)f->mtval);
        osal_panic_print("[KERN] on the stack:");
        const uint32_t *sp = (const uint32_t *)(f->sp & ~3);
        for (int i = 0, n = 0; i < STACK_WORDS && n < CALLS_MAX && esp_ptr_in_dram(sp + i); i++) {
            if (!is_kernel_code(sp[i])) continue;
            osal_panic_print(" 0x%08x", (unsigned)sp[i]);
            n++;
        }
        osal_panic_print("\n");
    }
    __real_esp_panic_handler(info);
}
