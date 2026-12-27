/* The shipped ll_ldo.c over a flag per output: who may share one, and who turns it off. */
#include "tassert.h"
#include "ll_ldo.c"

static int g_locked, g_on[SOC_GP_LDO_NUM_UNITS], g_mv[SOC_GP_LDO_NUM_UNITS], g_moves, g_limit, g_waited, g_logs;
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; CHECK(!g_locked); g_logs++; }
void osal_critical_enter(osal_spinlock_t *l) { CHECK(l == &s_lock && !g_locked); g_locked = 1; }
void osal_critical_exit(osal_spinlock_t *l)  { CHECK(l == &s_lock && g_locked); g_locked = 0; }
void esp_rom_delay_us(uint32_t us) { CHECK(!g_locked); g_waited += (int)us; }
void ldo_ll_voltage_to_dref_mul(int unit, int mv, uint8_t *dref, uint8_t *mul, bool *rail)
{
    (void)unit; *dref = (uint8_t)(mv / 100); *mul = 1; *rail = mv == LDO_LL_RAIL_VOLTAGE_MV;
}
void ldo_ll_adjust_voltage(int unit, uint8_t dref, uint8_t mul, bool rail) { CHECK_INT(mul, 1); g_mv[unit] = rail ? 3300 : dref * 100; g_moves++; }
void ldo_ll_enable(int unit, bool on) { CHECK(g_locked && (!on || (g_mv[unit] && g_limit))); g_on[unit] = on; }
void ldo_ll_enable_current_limit(int unit, bool on) { (void)unit; g_limit = on; }

static esp_err_t take(int id, int mv, bool adjustable, esp_ldo_channel_handle_t *h)
{
    const esp_ldo_channel_config_t c = { .chan_id = id, .voltage_mv = mv, .voltage_stable_delay_us = 50, .flags.adjustable = adjustable };
    return __wrap_esp_ldo_acquire_channel(&c, h);
}

int main(void)
{
    esp_ldo_channel_handle_t a, b, c;
    CHECK_INT(take(3, 2500, false, &a), ESP_OK);
    CHECK(g_on[2] && g_mv[2] == 2500 && !g_limit && g_waited == 50);
    CHECK_INT(take(3, 2500, false, &b), ESP_OK);            /* the same supply, already up */
    CHECK(a == b && g_moves == 1 && g_waited == 50);
    CHECK_INT(take(3, 1800, false, &c), ESP_ERR_INVALID_ARG);
    CHECK_INT(take(3, 2500, true, &c), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, 1800), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(__wrap_esp_ldo_release_channel(a), ESP_OK);
    CHECK(g_on[2]);
    CHECK_INT(__wrap_esp_ldo_release_channel(b), ESP_OK);
    CHECK(!g_on[2]);
    CHECK_INT(__wrap_esp_ldo_release_channel(b), ESP_ERR_INVALID_STATE);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(b, 2500), ESP_ERR_INVALID_ARG);
    /* The SD card's: 3300 mV, then 1800, one user. */
    CHECK_INT(take(4, 3300, true, &a), ESP_OK);
    CHECK_INT(take(4, 3300, true, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(take(4, 3300, false, &b), ESP_ERR_INVALID_ARG);
    int logs = g_logs;
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, 1800), ESP_OK);
    CHECK(g_mv[3] == 1800 && g_on[3] && g_logs == logs);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, 3000), ESP_OK);
    CHECK_INT(g_logs, logs + 1);                            /* past the recommended range: done, and said */
    CHECK_INT(__wrap_esp_ldo_release_channel(a), ESP_OK);
    CHECK_INT(take(4, 3300, false, &b), ESP_OK);            /* free again, for anyone */
    CHECK_INT(take(0, 1800, false, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(take(5, 1800, false, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_acquire_channel(NULL, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_release_channel(NULL), ESP_ERR_INVALID_ARG);
    CHECK_INT(g_locked, 0);
    return t_report("test_hal_ll_ldo");
}
