/*
 * ll_ldo.c — the ESP32-P4's own supply outputs (ADR 085), built only when DUNEOS_HAL_LDO_BACKEND=ll asks for
 * it. A wrong level can destroy what an output feeds, so what each one may do is a table here and not the
 * caller's choice:
 * - the flash's output is never written: the flash runs on it before this code does;
 * - the PSRAM's is turned on once if it is off, at the one voltage of the configuration, in ESP-IDF's order,
 *   and never changed or turned off;
 * - the others are the board's: the display's link, the SD card.
 * A request that does not fit is refused and the output stays as it is. The link sends here ESP-IDF's names
 * (ll_names.cmake); the start-up calls them before the heap and the scheduler.
 */
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "esp_ldo_regulator.h"
#include "esp_rom_sys.h"
#include "hal/ldo_ll.h"
#include "ll_idf.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"

static const char *TAG = "duneos/ldo";

typedef struct ldo_regulator_channel_t {
    int16_t mv;
    uint8_t users;
    bool    adjustable;         /* its one user changes the voltage: nobody else may have it */
} supply_t;

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static supply_t        s_supply[SOC_GP_LDO_NUM_UNITS];

#define FLASH_ID CONFIG_ESP_LDO_CHAN_SPI_NOR_FLASH_DOMAIN
#define FLASH_MV CONFIG_ESP_LDO_VOLTAGE_SPI_NOR_FLASH_DOMAIN
#define PSRAM_ID CONFIG_ESP_LDO_CHAN_PSRAM_DOMAIN
#define PSRAM_MV CONFIG_ESP_LDO_VOLTAGE_PSRAM_DOMAIN

static bool is_a_memorys(int id)
{
    return id == FLASH_ID || id == PSRAM_ID;
}

static bool may_have(int id, int mv, bool adjustable)
{
    if (id == FLASH_ID)
        return mv == FLASH_MV && !adjustable;
    if (id == PSRAM_ID)
        return mv == PSRAM_MV && !adjustable;
    return mv == LDO_LL_RAIL_VOLTAGE_MV || (mv >= LDO_LL_RECOMMEND_MIN_VOLTAGE_MV && mv <= LDO_LL_RECOMMEND_MAX_VOLTAGE_MV);
}

static void voltage_set(int unit, int mv)
{
    uint8_t dref = 0, mul = 0;
    bool rail = false;
    ldo_ll_voltage_to_dref_mul(unit, mv, &dref, &mul, &rail);
    ldo_ll_adjust_voltage(unit, dref, mul, rail);
}

/* ESP-IDF 6.1.1's order (esp_ldo_regulator.c): the current is limited until the output is up. */
static void turn_on(int unit, int mv, bool by_hardware)
{
    ldo_ll_enable_current_limit(unit, true);
    voltage_set(unit, mv);
    ldo_ll_set_owner(unit, by_hardware ? LDO_LL_UNIT_OWNER_HW : LDO_LL_UNIT_OWNER_SW);
    ldo_ll_enable_ripple_suppression(unit, true);
    ldo_ll_enable(unit, true);
    ldo_ll_enable_current_limit(unit, false);
}

static bool is_on(int unit)
{
    static const uint8_t block[SOC_GP_LDO_NUM_UNITS] = { 0, 3, 1, 4 };
    return PMU.ext_ldo[block[unit]].pmu_ext_ldo.xpd;
}

esp_err_t __wrap_esp_ldo_acquire_channel(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *out)
{
    if (!c || !ldo_ll_is_valid_ldo_channel(c->chan_id))
        return ESP_ERR_INVALID_ARG;
    if (!may_have(c->chan_id, c->voltage_mv, c->flags.adjustable)) {
        klog_e(TAG, "output %d is not for %d mV: left as it is", c->chan_id, c->voltage_mv);
        return ESP_ERR_INVALID_ARG;
    }
    const int unit = LDO_ID2UNIT(c->chan_id);
    supply_t *s = &s_supply[unit];

    osal_critical_enter(&s_lock);
    const bool first = s->users == 0;
    const bool ok = first || (!c->flags.adjustable && !s->adjustable && s->mv == c->voltage_mv);
    const bool write = ok && first && c->chan_id != FLASH_ID && !(c->chan_id == PSRAM_ID && is_on(unit));
    if (write)
        turn_on(unit, c->voltage_mv, c->flags.owned_by_hw);
    if (ok && first) {
        s->mv = (int16_t)c->voltage_mv;
        s->adjustable = c->flags.adjustable;
    }
    s->users = (uint8_t)(s->users + ok);
    osal_critical_exit(&s_lock);
    if (!ok) {
        klog_e(TAG, "output %d is taken at %d mV", c->chan_id, s->mv);
        return ESP_ERR_INVALID_ARG;
    }
    if (write && c->voltage_stable_delay_us > 0)
        esp_rom_delay_us(c->voltage_stable_delay_us);
    if (out)
        *out = s;
    return ESP_OK;
}

esp_err_t __wrap_esp_ldo_release_channel(esp_ldo_channel_handle_t s)
{
    if (!s)
        return ESP_ERR_INVALID_ARG;
    const int unit = (int)(s - s_supply);
    osal_critical_enter(&s_lock);
    const bool held = s->users > 0;
    if (held && --s->users == 0 && !is_a_memorys(unit + 1))
        ldo_ll_enable(unit, false);
    osal_critical_exit(&s_lock);
    return held ? ESP_OK : ESP_ERR_INVALID_STATE;
}

/* Its one user calls this, so there is no lock. */
esp_err_t __wrap_esp_ldo_channel_adjust_voltage(esp_ldo_channel_handle_t s, int mv)
{
    if (!s || !s->users)
        return ESP_ERR_INVALID_ARG;
    if (s->mv == mv && !s->adjustable)
        return ESP_OK;
    if (!s->adjustable)
        return ESP_ERR_NOT_SUPPORTED;
    const int unit = (int)(s - s_supply);
    if (!may_have(unit + 1, mv, true)) {
        klog_e(TAG, "output %d is not for %d mV: left at %d", unit + 1, mv, s->mv);
        return ESP_ERR_INVALID_ARG;
    }
    s->mv = (int16_t)mv;
    voltage_set(unit, mv);
    return ESP_OK;
}
