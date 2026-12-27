/*
 * diag_irq.c — an interrupt that software raises on this core, for the timing part of the conformance build
 * (src/diag/osal_timing.c). ESP32-S3 only: the fourth inter-core interrupt, which nothing else uses.
 */
#include "duneos/diag_irq.h"

#include "ll_idf.h"

#include "soc/interrupts.h"
#include "soc/system_reg.h"

static intr_handle_t s_line;
static void        (*s_fn)(void *);

static void on_irq(void *arg)
{
    REG_WRITE(SYSTEM_CPU_INTR_FROM_CPU_3_REG, 0);
    s_fn(arg);
}

bool duneos_diag_irq_start(void (*fn)(void *), void *arg)
{
    s_fn = fn;
    return ll_intr_alloc(ETS_FROM_CPU_INTR3_SOURCE, ESP_INTR_FLAG_LEVEL1, on_irq, arg, &s_line) == ESP_OK;
}

void duneos_diag_irq_raise(void)
{
    REG_WRITE(SYSTEM_CPU_INTR_FROM_CPU_3_REG, SYSTEM_CPU_INTR_FROM_CPU_3);
}

void duneos_diag_irq_stop(void)
{
    (void)ll_intr_free(s_line);
}
