/*
 * The shipped ll_ldo.c over a log of what it writes to each output: the memories' outputs above all, which a
 * wrong level would destroy. Its writes were compared one by one with ESP-IDF 6.1.1's driver over the same
 * registers (project/hal-ll-ledger.md); the orders expected here are those.
 */
#include <stdio.h>
#include <string.h>

#include "tassert.h"
#include "ll_ldo.c"

static int  g_locked, g_waited;
static char g_wrote[512];

static void wrote(int unit, const char *what, int value)
{
    CHECK(g_locked || what[0] == 'v');
    size_t n = strlen(g_wrote);
    snprintf(g_wrote + n, sizeof(g_wrote) - n, "%d%s%d ", unit + 1, what, value);
}
#define WROTE(text) do { if (strcmp(g_wrote, text)) printf("wrote: %s\n", g_wrote); CHECK(!strcmp(g_wrote, text)); g_wrote[0] = 0; } while (0)

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; CHECK(!g_locked); }
void osal_critical_enter(osal_spinlock_t *l) { CHECK(l == &s_lock && !g_locked); g_locked = 1; }
void osal_critical_exit(osal_spinlock_t *l)  { CHECK(l == &s_lock && g_locked); g_locked = 0; }
void esp_rom_delay_us(uint32_t us) { CHECK(!g_locked); g_waited += (int)us; }
void ldo_ll_voltage_to_dref_mul(int unit, int mv, uint8_t *dref, uint8_t *mul, bool *rail)
{
    (void)unit; *dref = (uint8_t)(mv / 100); *mul = 1; *rail = mv == LDO_LL_RAIL_VOLTAGE_MV;
}
void ldo_ll_adjust_voltage(int unit, uint8_t dref, uint8_t mul, bool rail) { CHECK(mul == 1 && rail == (dref == 33)); wrote(unit, "v", dref); }
void ldo_ll_enable(int unit, bool on) { wrote(unit, "on", on); }
void ldo_ll_enable_current_limit(int unit, bool on) { wrote(unit, "limit", on); }
void ldo_ll_set_owner(int unit, int owner) { wrote(unit, "owner", owner); }
void ldo_ll_enable_ripple_suppression(int unit, bool on) { wrote(unit, "ripple", on); }

static esp_err_t take(int id, int mv, bool adjustable, esp_ldo_channel_handle_t *h)
{
    const esp_ldo_channel_config_t c = { .chan_id = id, .voltage_mv = mv, .voltage_stable_delay_us = 50,
                                         .flags = { .adjustable = adjustable, .owned_by_hw = id == 1 } };
    return __wrap_esp_ldo_acquire_channel(&c, h);
}

/* Set once as ESP-IDF sets them, then out of reach. */
static void test_a_memorys_output(int id, int mv, const char *as_esp_idf)
{
    esp_ldo_channel_handle_t a, b;
    const int waited = g_waited;
    for (int other = -100; other < 6000; other++)
        if (other != mv) CHECK_INT(take(id, other, false, NULL), ESP_ERR_INVALID_ARG);
    CHECK_INT(take(id, mv, true, NULL), ESP_ERR_INVALID_ARG);
    WROTE("");
    CHECK_INT(take(id, mv, false, &a), ESP_OK);
    WROTE(as_esp_idf);
    CHECK_INT(g_waited, waited + 50);
    CHECK_INT(take(id, mv, false, &b), ESP_OK);
    CHECK_INT(take(id, 2500, false, NULL), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, 2500), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(__wrap_esp_ldo_release_channel(a), ESP_OK);
    CHECK_INT(__wrap_esp_ldo_release_channel(b), ESP_OK);
    CHECK_INT(__wrap_esp_ldo_release_channel(b), ESP_ERR_INVALID_STATE);
    CHECK_INT(take(id, mv, false, &a), ESP_OK);             /* it stayed on, at its voltage */
    WROTE("");
    CHECK_INT(g_waited, waited + 50);
}

static void test_the_boards_outputs(void)
{
    esp_ldo_channel_handle_t a, b, c;
    CHECK_INT(take(3, 2500, false, &a), ESP_OK);
    WROTE("3limit1 3v25 3owner1 3ripple1 3on1 3limit0 ");
    CHECK_INT(take(3, 2500, false, &b), ESP_OK);
    CHECK_INT(take(3, 1800, false, &c), ESP_ERR_INVALID_ARG);
    CHECK_INT(take(3, 2500, true, &c), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, 1800), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, 2500), ESP_OK);
    CHECK_INT(__wrap_esp_ldo_release_channel(a), ESP_OK);
    WROTE("");
    CHECK_INT(__wrap_esp_ldo_release_channel(b), ESP_OK);
    WROTE("3on0 ");
    CHECK_INT(__wrap_esp_ldo_release_channel(b), ESP_ERR_INVALID_STATE);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(b, 2500), ESP_ERR_INVALID_ARG);
    /* The SD card's: 3300 mV, then 1800, one user. */
    CHECK_INT(take(4, 3300, true, &a), ESP_OK);
    WROTE("4limit1 4v33 4owner1 4ripple1 4on1 4limit0 ");
    CHECK_INT(take(4, 3300, true, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(take(4, 3300, false, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, 1800), ESP_OK);
    WROTE("4v18 ");
    for (int mv = -100; mv < 6000; mv++)
        if (mv != 3300 && (mv < 500 || mv > 2700)) CHECK_INT(__wrap_esp_ldo_channel_adjust_voltage(a, mv), ESP_ERR_INVALID_ARG);
    WROTE("");
    CHECK_INT(__wrap_esp_ldo_release_channel(a), ESP_OK);
    WROTE("4on0 ");
    for (int id = -1; id < 7; id++)
        for (int mv = -100; mv < 6000; mv++)
            if (id < 1 || id > 4 || (mv != 3300 && (mv < 500 || mv > 2700))) CHECK_INT(take(id, mv, false, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_acquire_channel(NULL, &b), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_ldo_release_channel(NULL), ESP_ERR_INVALID_ARG);
    WROTE("");
}

int main(void)
{
    test_a_memorys_output(1, 3300, "1limit1 1v33 1owner0 1ripple1 1on1 1limit0 ");
    test_a_memorys_output(2, 1800, "2limit1 2v18 2owner1 2ripple1 2on1 2limit0 ");
    test_the_boards_outputs();
    CHECK_INT(g_locked, 0);
    return t_report("test_hal_ll_ldo");
}
