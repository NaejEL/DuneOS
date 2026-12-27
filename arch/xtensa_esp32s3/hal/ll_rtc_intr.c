/*
 * ll_rtc_intr.c — the interrupt the RTC block's events share, and the lock of its registers (ADR 085). The
 * link sends here ESP-IDF's names for them (ll_names.cmake); the brown-out detector is the one user in a
 * shipped image. The ESP32-P4's low-power peripherals have a line each: it takes the lock alone.
 */
#include "duneos/osal.h"
#include "esp_attr.h"
#include "ll_idf.h"
#include "soc/soc_caps.h"

/* ESP-IDF's clock, sleep and RTC pad code takes it by this name. */
osal_spinlock_t rtc_spinlock = OSAL_SPINLOCK_INIT;

#if SOC_LP_PERIPH_SHARE_INTERRUPT

#include "esp_private/rtc_ctrl.h"
#include "soc/interrupts.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"

typedef struct user {
    struct user   *next;
    uint32_t       mask;
    intr_handler_t fn;
    void          *arg;
    bool           iram;
} user_t;

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static user_t         *s_users;
static user_t         *s_running;       /* its handler runs, with no lock held */
static intr_handle_t   s_line;
static int             s_core = -1;     /* whose line it is */
static uint32_t        s_keep;          /* the events that stay on while the flash is written */
static uint32_t        s_cut;

static void IRAM_ATTR on_rtc(void *arg)
{
    (void)arg;
    uint32_t status = REG_READ(RTC_CNTL_INT_ST_REG);
    osal_critical_enter_isr(&s_lock);
    for (user_t *u = s_users; u; u = u->next) {
        if (!(u->mask & status))
            continue;
        s_running = u;
        osal_critical_exit_isr(&s_lock);
        u->fn(u->arg);
        osal_critical_enter_isr(&s_lock);
        s_running = NULL;
    }
    osal_critical_exit_isr(&s_lock);
    REG_WRITE(RTC_CNTL_INT_CLR_REG, status);
}

/* Under s_lock. */
static esp_err_t line_open(void)
{
    if (s_line)
        return ESP_OK;
    REG_WRITE(RTC_CNTL_INT_ENA_REG, 0);
    REG_WRITE(RTC_CNTL_INT_CLR_REG, UINT32_MAX);
    esp_err_t err = ll_intr_alloc(ETS_RTC_CORE_INTR_SOURCE, ESP_INTR_FLAG_IRAM, on_rtc, NULL, &s_line);
    if (err == ESP_OK)
        s_core = osal_core_id();
    return err;
}

/* The caller enables its events in the block afterwards, and its handler does not have to clear them. */
esp_err_t __wrap_rtc_isr_register(intr_handler_t fn, void *arg, uint32_t mask, uint32_t flags)
{
    user_t *u = osal_mem_alloc(sizeof(*u), OSAL_MEM_INTERNAL);
    if (!u)
        return ESP_ERR_NO_MEM;
    *u = (user_t){ .mask = mask, .fn = fn, .arg = arg, .iram = flags & RTC_INTR_FLAG_IRAM };
    osal_critical_enter(&s_lock);
    esp_err_t err = line_open();
    if (err == ESP_OK) {
        s_keep = u->iram ? s_keep | mask : s_keep & ~mask;
        u->next = s_users;
        s_users = u;
    }
    osal_critical_exit(&s_lock);
    if (err != ESP_OK)
        osal_mem_free(u);
    return err;
}

/* From a task. The handler does not run any more when this returns: a record leaves the list only while its
 * handler is not running, so the walk of on_rtc() never holds one that was freed. */
esp_err_t __wrap_rtc_isr_deregister(intr_handler_t fn, void *arg)
{
    for (;;) {
        osal_critical_enter(&s_lock);
        user_t **at = &s_users;
        while (*at && ((*at)->fn != fn || (*at)->arg != arg))
            at = &(*at)->next;
        user_t *u = *at;
        bool busy = u && u == s_running;
        if (u && !busy) {
            *at = u->next;
            if (u->iram)
                s_keep &= ~u->mask;
        }
        osal_critical_exit(&s_lock);
        if (!busy) {
            osal_mem_free(u);
            return u ? ESP_OK : ESP_ERR_INVALID_STATE;
        }
    }
}

/* Around a flash write, on each core (ll_intr.c): the line stays on, the events whose handlers are in the
 * flash go off. */
void IRAM_ATTR __wrap_rtc_isr_noniram_disable(uint32_t core)
{
    if ((int)core != s_core)
        return;
    s_cut |= REG_READ(RTC_CNTL_INT_ENA_REG);
    REG_WRITE(RTC_CNTL_INT_ENA_REG, REG_READ(RTC_CNTL_INT_ENA_REG) & s_keep);
}

void IRAM_ATTR __wrap_rtc_isr_noniram_enable(uint32_t core)
{
    if ((int)core != s_core)
        return;
    REG_WRITE(RTC_CNTL_INT_ENA_REG, s_cut);
    s_cut = 0;
}

#else

void IRAM_ATTR __wrap_rtc_isr_noniram_disable(uint32_t core) { (void)core; }
void IRAM_ATTR __wrap_rtc_isr_noniram_enable(uint32_t core)  { (void)core; }

#endif
