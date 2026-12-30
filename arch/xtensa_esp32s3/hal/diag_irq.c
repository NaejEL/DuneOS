/*
 * diag_irq.c — an interrupt that software raises on this core, for the conformance build (src/diag/osal_timing.c). On
 * the ESP32-S3 it is the fourth inter-core interrupt, which nothing else uses; the other chips have none here.
 */
#include "duneos/diag_irq.h"

#include "ll_idf.h"

#if CONFIG_IDF_TARGET_ESP32S3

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

bool duneos_diag_irq_level3_refused(void)
{
    intr_handle_t h = NULL;
    return ll_intr_alloc(ETS_FROM_CPU_INTR3_SOURCE, ESP_INTR_FLAG_LEVEL3, on_irq, NULL, &h) == ESP_ERR_NOT_SUPPORTED &&
           h == NULL;
}

#else

bool duneos_diag_irq_start(void (*fn)(void *), void *arg)
{
    (void)fn;
    (void)arg;
    return false;
}

void duneos_diag_irq_raise(void) {}
void duneos_diag_irq_stop(void) {}
bool duneos_diag_irq_level3_refused(void) { return false; }

#endif
