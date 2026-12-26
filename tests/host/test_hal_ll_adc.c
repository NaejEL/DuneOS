/*
 * The shipped hal_adc.c against a small model of the SAR ADC's RTC controller. A sample is right only
 * when every field it depends on is; a register touched without its lock, clock or power is counted.
 */
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#include "hal_adc_under_test.c"

#define TURN_US 40

static struct unit {
    uint32_t atten[10], pad, invert, bits, div, ctrl, dref, code, cct;
    bool     dead, stuck, lost, done, running;
    uint64_t done_at;
} m[2];
static uint32_t code_loaded[2][4];
static uint64_t now_us, off_since, off_longest;
static bool rtc_locked, clock_on;
static int  locked[2], power, bad, cali_live, cali_err, hall_off, amp_off, dac_sync_off, dac_pad_off;
static uint32_t arb;
static int analog_pad;
static bool wifi_has_adc2;
static int  other_reader_ms;
static adc_atten_t want_atten[2][10];
static int  self_cal_hangs;

sens_dev_t SENS;
const int adc_channel_io_map[2][10] = {
    { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, { 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 },
};

static void fresh(void)
{
    memset(m, 0, sizeof m);
    memset(code_loaded, 0, sizeof code_loaded);
    SENS.sar_slave_addr1.meas_status = 0;
    now_us = off_longest = 0;
    rtc_locked = clock_on = wifi_has_adc2 = false;
    locked[0] = locked[1] = power = bad = cali_live = cali_err = 0;
    hall_off = amp_off = dac_sync_off = dac_pad_off = self_cal_hangs = 0;
    arb = 0;
    analog_pad = -1;
    other_reader_ms = 0;
    for (int i = 0; i < 20; i++) want_atten[i / 10][i % 10] = ADC_ATTEN_DB_12;
}

static void touch(adc_unit_t u)
{
    if (!rtc_locked || !locked[u] || power < 1) bad++;
}

static void step(void)
{
    for (int u = 0; u < 2; u++)
        if (m[u].running && !m[u].dead && now_us >= m[u].done_at) {
            m[u].running = false;
            m[u].done = true;
        }
    SENS.sar_slave_addr1.meas_status = m[0].stuck || m[0].running;
}

void esp_rom_delay_us(uint32_t us)
{
    now_us += us;
    if (now_us > 1000000) { fprintf(stderr, "  FAIL a wait with no limit\n"); exit(1); }
    step();
}

void osal_delay_ms(uint32_t ms)
{
    if (rtc_locked) bad++;
    other_reader_ms -= (int)ms;
    esp_rom_delay_us(1000 * ms);
}

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
int  hal_gpio_analog(int gpio) { analog_pad = gpio; return 0; }

void fake_rtc_lock(bool on)
{
    if (on == rtc_locked) bad++;
    rtc_locked = on;
    if (on) off_since = now_us;
    else if (now_us - off_since > off_longest) off_longest = now_us - off_since;
}
bool ll_adc_try_lock(adc_unit_t u)
{
    if (rtc_locked || locked[u]) bad++;
    if (u == ADC_UNIT_2 && wifi_has_adc2) return false;
    if (other_reader_ms > 0) return false;
    locked[u] = 1;
    return true;
}
void ll_adc_unlock(adc_unit_t u) { if (rtc_locked || !locked[u]) bad++; locked[u] = 0; }
void ll_adc_power(bool on)       { power += on ? 1 : -1; }
void ll_adc_analog_clock(bool on) { if (on == clock_on || !rtc_locked) bad++; clock_on = on; }

static uint32_t true_code(adc_unit_t u, adc_atten_t a) { return 100u + 10u * u + a; }
void ll_adc_init_code_load(adc_unit_t u, adc_atten_t a)
{
    if (m[u].dead || m[u].stuck) self_cal_hangs++;
    code_loaded[u][a] = true_code(u, a);
}
void ll_adc_init_code_apply(adc_unit_t u, adc_atten_t a) { touch(u); if (!clock_on) bad++; m[u].code = code_loaded[u][a]; }
void adc_ll_calibration_init(adc_unit_t u) { touch(u); if (!clock_on) bad++; m[u].dref = 4; }

struct fake_cali { adc_unit_t u; adc_channel_t ch; adc_atten_t a; };
esp_err_t ll_adc_cali_create(adc_unit_t u, adc_channel_t ch, adc_atten_t a, adc_bitwidth_t b, adc_cali_handle_t *out)
{
    CHECK_INT(b, 12);
    if (cali_err) return cali_err;
    *out = malloc(sizeof **out);
    **out = (struct fake_cali){ u, ch, a };
    cali_live++;
    return ESP_OK;
}
void ll_adc_cali_delete(adc_cali_handle_t c) { free(c); cali_live--; }
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t c, int raw, int *mv) { *mv = raw / 2 + (int)c->a; return ESP_OK; }

void adc_ll_hall_disable(void) { hall_off++; }
void adc_ll_amp_disable(void)  { amp_off++; }
#if defined(FAKE_ESP32)
void dac_ll_sync_by_adc(bool on) { dac_sync_off += !on; }
void dac_ll_pad_power_down(dac_channel_t c) { dac_pad_off |= 1 << c; }
#endif
void adc_ll_set_sar_clk_div(adc_unit_t u, uint32_t d) { touch(u); m[u].div = d; }
void adc_ll_pwdet_set_cct(uint32_t c) { touch(ADC_UNIT_2); m[1].cct = c; }
void adc_ll_set_controller(adc_unit_t u, adc_ll_controller_t c) { touch(u); m[u].ctrl = c; }
void adc_oneshot_ll_output_invert(adc_unit_t u, bool i) { touch(u); m[u].invert = i; }
void adc_oneshot_ll_set_atten(adc_unit_t u, adc_channel_t ch, adc_atten_t a) { touch(u); m[u].atten[ch] = a; }
void adc_oneshot_ll_set_output_bits(adc_unit_t u, adc_bitwidth_t b) { touch(u); m[u].bits = b; }
void adc_oneshot_ll_set_channel(adc_unit_t u, adc_channel_t ch) { touch(u); m[u].pad = 1u << ch; }
#if !defined(FAKE_ESP32)
void adc_ll_set_arbiter_work_mode(adc_arbiter_mode_t mode) { arb = (arb & 0xfff) | (uint32_t)mode << 12; }
void adc_ll_set_arbiter_priority(uint8_t r, uint8_t d, uint8_t p) { arb = (arb & ~0xfffu) | r << 8 | d << 4 | p; }
#define ARB_WANT ((uint32_t)ADC_ARB_MODE_FIX << 12 | 0x102)
#define CTRL2    ADC_LL_CTRL_ARB
#else
#define ARB_WANT 0u
#define CTRL2    ADC_LL_CTRL_RTC
#endif

void adc_oneshot_ll_start(adc_unit_t u, bool en)
{
    touch(u);
    if (!en) return;
    step();
    if (u == ADC_UNIT_1 && SENS.sar_slave_addr1.meas_status) { fprintf(stderr, "  FAIL started while busy: waits for ever\n"); exit(1); }
    m[u].done = false;
    m[u].running = true;
    m[u].done_at = now_us + TURN_US;
    step();
}
bool adc_oneshot_ll_get_event(uint32_t ev) { step(); return m[ev == ADC_LL_EVENT_ADC1_ONESHOT_DONE ? 0 : 1].done; }

static uint32_t sample(adc_unit_t u, unsigned ch) { return 1000u + 500u * u + 100u * ch; }
uint32_t adc_oneshot_ll_get_raw_result(adc_unit_t u)
{
    touch(u);
    if (!m[u].done) bad++;
    unsigned ch = 0;
    while (ch < 9 && !(m[u].pad >> ch & 1)) ch++;
    uint32_t raw = sample(u, ch);
    if (m[u].pad != 1u << ch) raw += 1;
    if (m[u].div != 1) raw += 2;
    if (m[u].invert != (uint32_t)ADC_LL_DATA_INVERT_DEFAULT(u)) raw ^= 0xfff;
    if (m[u].ctrl != (u ? CTRL2 : ADC_LL_CTRL_RTC)) raw += 4;
    if (m[u].atten[ch] != want_atten[u][ch]) raw += 8;
    if (u && (m[u].cct != ADC_LL_PWDET_CCT_DEFAULT)) raw += 16;
    if (arb != ARB_WANT) raw += 32;
#if !defined(FAKE_ESP32)
    if (m[u].code != true_code(u, want_atten[u][ch]) || m[u].dref != 4) raw += 64;
#else
    if (!hall_off || !amp_off) raw += 64;
#endif
    raw >>= 12 - m[u].bits;
    return m[u].lost ? raw | 1u << 14 : raw;
}
bool adc_oneshot_ll_raw_check_valid(adc_unit_t u, uint32_t raw) { return u == ADC_UNIT_1 || !(raw >> 14); }

static duneos_hal_adc_config_t conf(unsigned unit, unsigned ch)
{
    return (duneos_hal_adc_config_t){ .unit_id = unit, .channel = ch, .atten = DUNEOS_ADC_ATTEN_12DB };
}
static duneos_hal_adc_t *open_ok(unsigned unit, unsigned ch)
{
    duneos_hal_adc_config_t c = conf(unit, ch);
    duneos_hal_adc_t *a = duneos_hal_adc_init(&c);
    CHECK(a != NULL);
    if (!a) exit(1);
    return a;
}
static void all_given_back(void)
{
    CHECK(!rtc_locked && !clock_on);
    CHECK_INT(locked[0] + locked[1], 0);
    CHECK_INT(bad, 0);
}

static void test_a_read_gives_the_calibrated_pin_voltage(void)
{
    for (unsigned unit = 1; unit <= 2; unit++)
        for (unsigned ch = 0; ch < (unsigned)SOC_ADC_CHANNEL_NUM(unit - 1); ch++) {
            fresh();
            duneos_hal_adc_t *a = open_ok(unit, ch);
            CHECK_INT(analog_pad, adc_channel_io_map[unit - 1][ch]);
            int raw = 0, mv = 0;
            CHECK_INT(duneos_hal_adc_read(a, &raw), 0);
            CHECK_INT(raw, sample((adc_unit_t)(unit - 1), ch));
            CHECK_INT(duneos_hal_adc_read_mv(a, &mv), 0);
            CHECK_INT(mv, raw / 2 + ADC_ATTEN_DB_12);
            CHECK(off_longest <= 2 * TURN_US);
#if defined(FAKE_ESP32)
            CHECK_INT(dac_sync_off > 0, unit == 1);
            CHECK_INT(dac_pad_off, unit == 2 && ch >= 8 ? 1 << (ch - 8) : 0);
#endif
            all_given_back();
            CHECK_INT(power, 1);
            duneos_hal_adc_deinit(a);
            CHECK_INT(power, 0);
            CHECK_INT(cali_live, 0);
        }
}

static void test_a_read_does_not_trust_what_another_owner_left(void)
{
    fresh();
    duneos_hal_adc_t *a = open_ok(2, 3);
    int first = 0, raw = 0;
    CHECK_INT(duneos_hal_adc_read(a, &first), 0);
    memset(&m[1], 0x5a, offsetof(struct unit, dead));
    arb = 0x5a5a & (ARB_WANT ? ~0u : 0u);
    CHECK_INT(duneos_hal_adc_read(a, &raw), 0);
    CHECK_INT(raw, first);
    all_given_back();
    duneos_hal_adc_deinit(a);
}

static void test_a_conversion_that_never_completes_is_given_up(void)
{
    for (int stuck = 0; stuck < 2; stuck++)
        for (unsigned unit = 1; unit <= 2; unit++) {
            if (stuck && unit == 2) continue;
            fresh();
            duneos_hal_adc_t *a = open_ok(unit, 2);
            int mv = -7, raw = -7;
            off_longest = 0;
            *(stuck ? &m[unit - 1].stuck : &m[unit - 1].dead) = true;
            step();
            CHECK_INT(duneos_hal_adc_read_mv(a, &mv), -ETIMEDOUT);
            CHECK_INT(duneos_hal_adc_read_mv(a, &mv), -ETIMEDOUT);
            CHECK_INT(duneos_hal_adc_read(a, &raw), -ETIMEDOUT);
            CHECK(mv == -7 && raw == -7);
            CHECK(off_longest <= 1000);
            CHECK(off_longest >= 10 * TURN_US);
            all_given_back();
            m[unit - 1].stuck = m[unit - 1].dead = false;
            esp_rom_delay_us(1);
            CHECK_INT(duneos_hal_adc_read_mv(a, &mv), 0);
            duneos_hal_adc_deinit(a);
        }
}

static void test_a_dead_adc_fails_init_before_the_calibration_that_would_hang(void)
{
    fresh();
    m[0].dead = true;
    duneos_hal_adc_config_t c = conf(1, 0);
    CHECK(duneos_hal_adc_init(&c) == NULL);
    CHECK_INT(self_cal_hangs, 0);
    CHECK_INT(power, 0);
    CHECK_INT(cali_live, 0);
    all_given_back();
}

static void test_adc2_in_wifi_hands_is_an_error_after_a_bounded_wait(void)
{
    fresh();
    wifi_has_adc2 = true;
    duneos_hal_adc_t *a = open_ok(2, 0);
    int mv = 0;
    uint64_t t0 = now_us;
    CHECK_INT(duneos_hal_adc_read_mv(a, &mv), -EIO);
    CHECK(now_us - t0 <= 10000);
    all_given_back();
    wifi_has_adc2 = false;
    CHECK_INT(duneos_hal_adc_read_mv(a, &mv), 0);
    duneos_hal_adc_deinit(a);

    fresh();
    wifi_has_adc2 = true;
    a = open_ok(1, 0);
    CHECK_INT(duneos_hal_adc_read_mv(a, &mv), 0);
    duneos_hal_adc_deinit(a);
}

static void test_several_channels_are_open_at_once_each_with_its_attenuation(void)
{
    static const struct { unsigned unit, ch; duneos_adc_atten_t a; } want[] = {
        { 1, 0, DUNEOS_ADC_ATTEN_0DB }, { 1, 5, DUNEOS_ADC_ATTEN_12DB },
        { 1, 7, DUNEOS_ADC_ATTEN_6DB }, { 2, 5, DUNEOS_ADC_ATTEN_2DB5 },
    };
    duneos_hal_adc_t *a[4];
    fresh();
    for (int i = 0; i < 4; i++) {
        duneos_hal_adc_config_t c = conf(want[i].unit, want[i].ch);
        c.atten = want[i].a;
        want_atten[want[i].unit - 1][want[i].ch] = (adc_atten_t)want[i].a;
        a[i] = duneos_hal_adc_init(&c);
        CHECK(a[i] != NULL);
        if (!a[i]) exit(1);
    }
    for (int gone = 0; gone < 4; gone++) {
        for (int pass = 0; pass < 2; pass++)
            for (int i = 3; i >= gone; i--) {
                int raw = 0, mv = 0;
                CHECK_INT(duneos_hal_adc_read(a[i], &raw), 0);
                CHECK_INT(raw, sample((adc_unit_t)(want[i].unit - 1), want[i].ch));
                CHECK_INT(duneos_hal_adc_read_mv(a[i], &mv), 0);
                CHECK_INT(mv, raw / 2 + (int)want[i].a);
            }
        duneos_hal_adc_deinit(a[gone]);
        CHECK_INT(power, 3 - gone);
    }
    CHECK_INT(cali_live, 0);
    all_given_back();
}

static void test_a_unit_another_task_is_reading_is_waited_for(void)
{
    fresh();
    duneos_hal_adc_t *a = open_ok(1, 4);
    int mv = 0;
    other_reader_ms = 3;
    CHECK_INT(duneos_hal_adc_read_mv(a, &mv), 0);
    other_reader_ms = 100000;
    CHECK_INT(duneos_hal_adc_read_mv(a, &mv), -EIO);
    all_given_back();
    duneos_hal_adc_deinit(a);
}

static void test_a_sample_the_arbiter_took_away_is_an_error(void)
{
    fresh();
    duneos_hal_adc_t *a = open_ok(2, 1);
    int mv = -7;
    m[1].lost = true;
    CHECK_INT(duneos_hal_adc_read_mv(a, &mv), -EIO);
    CHECK_INT(mv, -7);
    all_given_back();
    duneos_hal_adc_deinit(a);
}

static void test_without_calibration_only_the_raw_value_is_read(void)
{
    fresh();
    cali_err = ESP_ERR_NOT_SUPPORTED;
    duneos_hal_adc_t *a = open_ok(1, 0);
    int v = 0;
    CHECK_INT(duneos_hal_adc_read_mv(a, &v), -ENOTSUP);
    CHECK_INT(duneos_hal_adc_read(a, &v), 0);
    duneos_hal_adc_deinit(a);
}

static void test_bad_arguments(void)
{
    fresh();
    int v;
    duneos_hal_adc_config_t c = conf(0, 0);
    CHECK(duneos_hal_adc_init(NULL) == NULL);
    CHECK(duneos_hal_adc_init(&c) == NULL);
    c = conf(3, 0);
    CHECK(duneos_hal_adc_init(&c) == NULL);
    c = conf(1, SOC_ADC_CHANNEL_NUM(0));
    CHECK(duneos_hal_adc_init(&c) == NULL);
    c = conf(1, 0);
    c.bitwidth = 13;
    CHECK(duneos_hal_adc_init(&c) == NULL);
    c.bitwidth = 8;
    CHECK(duneos_hal_adc_init(&c) == NULL);
    CHECK_INT(power, 0);
    CHECK_INT(duneos_hal_adc_read(NULL, &v), -EINVAL);
    CHECK_INT(duneos_hal_adc_read_mv(NULL, &v), -EINVAL);
    duneos_hal_adc_t *a = open_ok(1, 0);
    CHECK_INT(duneos_hal_adc_read(a, NULL), -EINVAL);
    CHECK_INT(duneos_hal_adc_read_mv(a, NULL), -EINVAL);
    duneos_hal_adc_deinit(a);
    duneos_hal_adc_deinit(NULL);
    all_given_back();
}

int main(void)
{
    test_a_read_gives_the_calibrated_pin_voltage();
    test_a_read_does_not_trust_what_another_owner_left();
    test_a_conversion_that_never_completes_is_given_up();
    test_a_dead_adc_fails_init_before_the_calibration_that_would_hang();
    test_adc2_in_wifi_hands_is_an_error_after_a_bounded_wait();
    test_several_channels_are_open_at_once_each_with_its_attenuation();
    test_a_unit_another_task_is_reading_is_waited_for();
    test_a_sample_the_arbiter_took_away_is_an_error();
    test_without_calibration_only_the_raw_value_is_read();
    test_bad_arguments();
    return t_report("test_hal_ll_adc");
}
