/*
 * ll_ldo.c — the one owner of the ESP32-P4's own supply outputs (ADR 085): one feeds the flash, one the PSRAM,
 * the board uses the others for the display's link and the SD card's lines. The link sends here ESP-IDF's
 * names for them (arch.cmake). Usable before the heap and before the scheduler: the flash's start-up asks first.
 */
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "esp_ldo_regulator.h"
#include "esp_rom_sys.h"
#include "hal/ldo_ll.h"
#include "ll_idf.h"
#include "soc/soc_caps.h"

static const char *TAG = "duneos/ldo";

typedef struct ldo_regulator_channel_t {
    int16_t mv;
    uint8_t users;
    bool    adjustable;         /* its one user changes the voltage: nobody else may have it */
} supply_t;

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static supply_t        s_supply[SOC_GP_LDO_NUM_UNITS];

static void voltage_set(int unit, int mv)
{
    uint8_t dref = 0, mul = 0;
    bool rail = false;
    ldo_ll_voltage_to_dref_mul(unit, mv, &dref, &mul, &rail);
    ldo_ll_adjust_voltage(unit, dref, mul, rail);
}

/* The hardware goes past the range ESP-IDF recommends; so may the caller, who is told. */
static void voltage_check(int unit, int mv)
{
    if (mv != LDO_LL_RAIL_VOLTAGE_MV && (mv < LDO_LL_RECOMMEND_MIN_VOLTAGE_MV || mv > LDO_LL_RECOMMEND_MAX_VOLTAGE_MV))
        klog_w(TAG, "output %d at %d mV, outside %d to %d", unit + 1, mv, LDO_LL_RECOMMEND_MIN_VOLTAGE_MV,
               LDO_LL_RECOMMEND_MAX_VOLTAGE_MV);
}

esp_err_t __wrap_esp_ldo_acquire_channel(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *out)
{
    if (!c || !ldo_ll_is_valid_ldo_channel(c->chan_id))
        return ESP_ERR_INVALID_ARG;
    const int unit = LDO_ID2UNIT(c->chan_id);
    supply_t *s = &s_supply[unit];
    voltage_check(unit, c->voltage_mv);

    osal_critical_enter(&s_lock);
    const bool first = s->users == 0;
    const bool ok = first || (!c->flags.adjustable && !s->adjustable && s->mv == c->voltage_mv);
    if (ok && first) {
        ldo_ll_enable_current_limit(unit, true);
        voltage_set(unit, c->voltage_mv);
        ldo_ll_set_owner(unit, c->flags.owned_by_hw ? LDO_LL_UNIT_OWNER_HW : LDO_LL_UNIT_OWNER_SW);
        ldo_ll_enable_ripple_suppression(unit, true);
        ldo_ll_enable(unit, true);
        ldo_ll_enable_current_limit(unit, false);
        s->mv = (int16_t)c->voltage_mv;
        s->adjustable = c->flags.adjustable;
    }
    s->users = (uint8_t)(s->users + ok);
    osal_critical_exit(&s_lock);
    if (!ok) {
        klog_e(TAG, "output %d is taken at %d mV", c->chan_id, s->mv);
        return ESP_ERR_INVALID_ARG;
    }
    if (first && c->voltage_stable_delay_us > 0)
        esp_rom_delay_us(c->voltage_stable_delay_us);
    if (out)
        *out = s;
    return ESP_OK;
}

esp_err_t __wrap_esp_ldo_release_channel(esp_ldo_channel_handle_t s)
{
    if (!s)
        return ESP_ERR_INVALID_ARG;
    osal_critical_enter(&s_lock);
    const bool held = s->users > 0;
    if (held && --s->users == 0)
        ldo_ll_enable((int)(s - s_supply), false);
    osal_critical_exit(&s_lock);
    return held ? ESP_OK : ESP_ERR_INVALID_STATE;
}

/* Its one user calls this, so there is no lock. */
esp_err_t __wrap_esp_ldo_channel_adjust_voltage(esp_ldo_channel_handle_t s, int mv)
{
    if (!s || !s->users)
        return ESP_ERR_INVALID_ARG;
    if (s->mv != mv && !s->adjustable)
        return ESP_ERR_NOT_SUPPORTED;
    const int unit = (int)(s - s_supply);
    voltage_check(unit, mv);
    s->mv = (int16_t)mv;
    voltage_set(unit, mv);
    return ESP_OK;
}
