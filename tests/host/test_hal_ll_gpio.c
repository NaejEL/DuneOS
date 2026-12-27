/*
 * HAL-LL-01 stage LL-7 (AC16, AC22): the SHIPPED hal_gpio.c (staged by the Makefile, so its quoted
 * includes reach the fakes of ll_gpio_fake/) against a fake of the GPIO block that records every
 * LL write in order, once per chip layout (-DFAKE_ESP32, -DFAKE_ESP32S3, -DFAKE_ESP32P4).
 *
 * The expected sequences are the ones ESP-IDF 6.1.1 esp_driver_gpio/src/gpio.c (gpio_config,
 * gpio_set_pull_mode, gpio_reset_pin, gpio_wakeup_enable) and rtc_io.c (rtc_gpio_deinit) make
 * through the same LL functions, written out by hand. The model checks what must never happen on
 * the two pads that hurt: no write drives a pad that was not driven, none releases one held, and
 * no function of the fake touches a hold bit (the shipped code has no such function to call).
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#include "duneos/hal_gpio.h"

#ifndef HAL_GPIO_SRC
#define HAL_GPIO_SRC "gpio_stage/hal_gpio.c"
#endif

/* The shipped file, under test: its includes bring in the fake LL headers, whose functions are
 * defined below. */
#include HAL_GPIO_SRC
#ifdef FAKE_ESP32P4
#define CONFIG_IDF_TARGET_ESP32P4 1
#endif
#ifndef HAL_GPIO_NAMES_SRC
#define HAL_GPIO_NAMES_SRC "gpio_stage/hal_gpio_names.c"
#endif
#include HAL_GPIO_NAMES_SRC

/* --- the recorder --------------------------------------------------------------------------- */

#define MAXEV 256
static char  ev[MAXEV][48];
static int   nev;
static int   lock_depth, rtc_depth;
static int   rmw_unlocked;
static int   fake_rmw_ctx_isr;
static int   fail_alloc;

int fake_conflict_warnings;
int fake_klog_errors;
gpio_dev_t fake_gpio_hw;
io_mux_dev_t fake_io_mux;
osal_spinlock_t rtc_spinlock;

static void EV(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (nev < MAXEV) vsnprintf(ev[nev++], sizeof ev[0], fmt, ap);
    va_end(ap);
}

static void RMW(void)
{
    if (!lock_depth && !fake_rmw_ctx_isr) rmw_unlocked++;
}

/* The ESP32-P4's gpio_ll_func_sel() and gpio_ll_pullup_dis() also write a USB controller's pad bits
 * when the pad is GPIO24 to 27, from the pin number alone: the model counts those writes, and
 * duneos_hal_usb_pin_shared() is true on those pads while the fake has the PHYs swapped. */
static int fake_phys_swapped;
static int usb_bit_writes;
static void usb_bit_write(int g)
{
#if defined(FAKE_ESP32P4)
    if (g >= 24 && g <= 27) usb_bit_writes++;
#else
    (void)g;
#endif
}
bool duneos_hal_usb_pin_shared(int g) { return fake_phys_swapped && g >= 24 && g <= 27; }
bool duneos_hal_usb_pin_bus(int g) { return fake_phys_swapped && (g == 24 || g == 25); }

/* the pad model */
#define PADS 64
static struct {
    int oe, ie, pu, pd, func, intr_type, intr_ena, status, level_latch, outsig, rtc_mux, rtc_pu, rtc_pd;
    int hold;
} pad[PADS];
static int oe_rose;

static void model_reset(void)
{
    memset(pad, 0, sizeof pad);
    nev = 0; lock_depth = rtc_depth = rmw_unlocked = oe_rose = 0;
    fake_conflict_warnings = fake_klog_errors = 0;
    fake_phys_swapped = usb_bit_writes = 0;
    memset(&fake_io_mux, 0, sizeof fake_io_mux);
    for (int i = 0; i < PADS; i++) { pad[i].func = 0; pad[i].hold = 1; pad[i].rtc_mux = 1; }
}

#define SIM(g) pad[g]

void osal_critical_enter(osal_spinlock_t *l)
{
    if (l == &rtc_spinlock) { rtc_depth++; EV("rtc+"); }
    else { lock_depth++; EV("lock"); }
}
void osal_critical_exit(osal_spinlock_t *l)
{
    if (l == &rtc_spinlock) { rtc_depth--; EV("rtc-"); }
    else { lock_depth--; EV("unlock"); }
}
void osal_critical_enter_isr(osal_spinlock_t *l) { (void)l; lock_depth++; EV("lock_isr"); }
void osal_critical_exit_isr(osal_spinlock_t *l)  { (void)l; lock_depth--; EV("unlock_isr"); }
void osal_critical_enter_safe(osal_spinlock_t *l) { osal_critical_enter(l); }
void osal_critical_exit_safe(osal_spinlock_t *l)  { osal_critical_exit(l); }
int  osal_core_id(void) { return 1; }
static int delay_hook;
static uint32_t fake_ms;
uint32_t osal_uptime_ms(void) { return fake_ms; }
void osal_delay_ms(uint32_t ms) { fake_ms += ms; if (delay_hook == 1) s_svc = (svc_t *)calloc(1, sizeof(svc_t)); else if (delay_hook == 2) s_svc = NULL; delay_hook = 0; }
static int mem_live;
void *osal_mem_calloc(size_t n, size_t s, uint32_t f) { (void)f; if (fail_alloc) return NULL; mem_live++; return calloc(n, s); }
void  osal_mem_free(void *p) { if (p) mem_live--; free(p); }

static uint64_t reserved_mask;
uint64_t esp_gpio_reserve(uint64_t m)     { EV("reserve %d", __builtin_ctzll(m)); uint64_t was = reserved_mask & m; reserved_mask |= m; return was; }
uint64_t esp_gpio_revoke(uint64_t m)      { EV("revoke %d", __builtin_ctzll(m)); reserved_mask &= ~m; return 0; }
uint64_t esp_gpio_is_reserved(uint64_t m) { return reserved_mask & m; }
static int lp_in_use;
bool ll_lp_io_in_use(int g)               { (void)g; return lp_in_use; }
void ll_lp_io_clock(int g, bool on)       { EV("lpclk %d %d", g, on); }
void ll_lp_io_clock_force_off(int g)      { EV("lpclk_off %d", g); }

static int       alloc_calls, free_calls, alloc_src, fail_intr;
static void    (*alloc_fn)(void *);
static void     *alloc_arg;
static int       fire_pad = -1, reenter;
static int       reenter_rc, reenter_calls;
esp_err_t ll_intr_alloc(int src, int fl, intr_handler_t fn, void *a, intr_handle_t *h)
{
    (void)fl; alloc_calls++; alloc_src = src; alloc_fn = fn; alloc_arg = a; if (h) *h = (void *)1; EV("intr_alloc");
    if (fire_pad >= 0) { pad[fire_pad].status = 1; fn(a); fire_pad = -1; }
    if (reenter) { reenter = 0; delay_hook = 2; reenter_rc = service_ensure(); reenter_calls = alloc_calls; }
    return fail_intr ? ESP_FAIL : ESP_OK;
}
esp_err_t ll_intr_free(intr_handle_t h) { (void)h; free_calls++; return ESP_OK; }

void esp_rom_gpio_connect_out_signal(uint32_t g, uint32_t s, bool i, bool o)
{
    (void)i; (void)o; RMW(); EV("rom_connect %u %u", g, s); SIM(g).outsig = (int)s;
    if (!SIM(g).oe) oe_rose++;
    SIM(g).oe = 1;
}
esp_err_t esp_sleep_enable_gpio_wakeup(void) { EV("sleep_wake"); return ESP_OK; }

int  gpio_ll_get_level(gpio_dev_t *h, int g) { (void)h; return SIM(g).level_latch; }
void gpio_ll_set_level(gpio_dev_t *h, int g, uint32_t v) { (void)h; EV("set_level %d %u", g, v); SIM(g).level_latch = (int)v; }
void gpio_ll_pullup_en(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("pu+ %d", g); SIM(g).pu = 1; }
void gpio_ll_pullup_dis(gpio_dev_t *h, int g)   { (void)h; RMW(); EV("pu- %d", g); SIM(g).pu = 0; usb_bit_write(g); }
void gpio_ll_pulldown_en(gpio_dev_t *h, int g)  { (void)h; RMW(); EV("pd+ %d", g); SIM(g).pd = 1; }
void gpio_ll_pulldown_dis(gpio_dev_t *h, int g) { (void)h; RMW(); EV("pd- %d", g); SIM(g).pd = 0; }
void gpio_ll_input_enable(gpio_dev_t *h, int g)  { (void)h; RMW(); EV("ie+ %d", g); SIM(g).ie = 1; }
void gpio_ll_input_disable(gpio_dev_t *h, int g) { (void)h; RMW(); EV("ie- %d", g); SIM(g).ie = 0; }
bool gpio_ll_input_is_enabled(gpio_dev_t *h, int g) { (void)h; return SIM(g).ie; }
void gpio_ll_od_disable(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("od- %d", g); }
void gpio_ll_od_enable(gpio_dev_t *h, int g)     { (void)h; RMW(); EV("od+ %d", g); }
void gpio_ll_set_input_signal_from(gpio_dev_t *h, uint32_t sig, bool m) { (void)h; EV("from %u %d", sig, m); }
void gpio_ll_set_input_signal_matrix_source(gpio_dev_t *h, uint32_t sig, uint32_t n, bool i) { (void)h; EV("insig %u %u %d", sig, n, i); }
void gpio_ll_hold_en(gpio_dev_t *h, int g)       { (void)h; RMW(); EV("hold+ %d", g); }
void gpio_ll_hold_dis(gpio_dev_t *h, int g)      { (void)h; RMW(); EV("hold- %d", g); }
void gpio_ll_set_drive_capability(gpio_dev_t *h, int g, gpio_drive_cap_t c) { (void)h; RMW(); EV("drive %d %d", g, (int)c); }
void gpio_ll_sleep_input_enable(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("s.ie+ %d", g); }
void gpio_ll_sleep_input_disable(gpio_dev_t *h, int g)   { (void)h; RMW(); EV("s.ie- %d", g); }
void gpio_ll_sleep_output_enable(gpio_dev_t *h, int g)   { (void)h; RMW(); EV("s.oe+ %d", g); }
void gpio_ll_sleep_output_disable(gpio_dev_t *h, int g)  { (void)h; RMW(); EV("s.oe- %d", g); }
void gpio_ll_sleep_pullup_en(gpio_dev_t *h, int g)       { (void)h; RMW(); EV("s.pu+ %d", g); }
void gpio_ll_sleep_pullup_dis(gpio_dev_t *h, int g)      { (void)h; RMW(); EV("s.pu- %d", g); }
void gpio_ll_sleep_pulldown_en(gpio_dev_t *h, int g)     { (void)h; RMW(); EV("s.pd+ %d", g); }
void gpio_ll_sleep_pulldown_dis(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("s.pd- %d", g); }
const uint32_t GPIO_HOLD_MASK[SOC_GPIO_PIN_COUNT] = { [33] = 1, [35] = 1 };
void gpio_ll_output_enable(gpio_dev_t *h, int g)
{
    (void)h; EV("oe+ %d", g);
    if (!SIM(g).oe) oe_rose++;
    SIM(g).oe = 1;
}
void gpio_ll_output_disable(gpio_dev_t *h, int g) { (void)h; EV("oe- %d", g); SIM(g).oe = 0; }
void gpio_ll_set_output_signal_matrix_source(gpio_dev_t *h, int g, uint32_t s, bool i)
{
    (void)h; (void)i; RMW(); EV("outsig %d %u", g, s); SIM(g).outsig = (int)s;
}
void gpio_ll_set_output_enable_ctrl(gpio_dev_t *h, int g, bool p, bool i)
{
    (void)h; RMW(); EV("oectl %d %d %d", g, p, i);
}
void gpio_ll_func_sel(gpio_dev_t *h, int g, int f) { (void)h; RMW(); EV("func %d %d", g, f); SIM(g).func = f; usb_bit_write(g); }
void gpio_ll_intr_disable(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("int- %d", g); SIM(g).intr_ena = 0; }
void gpio_ll_intr_enable_on_core(gpio_dev_t *h, uint32_t c, int g)
{
    (void)h; RMW(); EV("int+ %d c%u", g, c); SIM(g).intr_ena = 1;
}
void gpio_ll_set_intr_type(gpio_dev_t *h, int g, gpio_int_type_t t)
{
    (void)h; RMW(); EV("itype %d %d", g, (int)t); SIM(g).intr_type = (int)t; fake_gpio_hw.pin[g].int_type = (uint32_t)t;
}
void gpio_ll_clear_intr_status(gpio_dev_t *h, uint32_t m)
{
    (void)h; EV("clr %d", __builtin_ctz(m));
    for (int i = 0; i < 32; i++) if (m & (1u << i)) SIM(i).status = 0;
}
void gpio_ll_clear_intr_status_high(gpio_dev_t *h, uint32_t m)
{
    (void)h; EV("clrh %d", 32 + __builtin_ctz(m));
    for (int i = 0; i < 32 && 32 + i < PADS; i++) if (m & (1u << i)) SIM(32 + i).status = 0;
}
static uint32_t last_status_core = 99;
void gpio_ll_get_intr_status(gpio_dev_t *h, uint32_t c, uint32_t *s)
{
    (void)h; last_status_core = c; *s = 0;
    for (int i = 0; i < 32; i++) if (SIM(i).status) *s |= 1u << i;
}
void gpio_ll_get_intr_status_high(gpio_dev_t *h, uint32_t c, uint32_t *s)
{
    (void)h; last_status_core = c; *s = 0;
    for (int i = 0; i < 32 && 32 + i < PADS; i++) if (SIM(32 + i).status) *s |= 1u << i;
}
void gpio_ll_wakeup_enable(gpio_dev_t *h, int g)  { (void)h; RMW(); EV("wake+ %d", g); }
void gpio_ll_wakeup_disable(gpio_dev_t *h, int g) { (void)h; RMW(); EV("wake- %d", g); }
void gpio_ll_sleep_sel_dis(gpio_dev_t *h, int g)  { (void)h; RMW(); EV("slp- %d", g); }
void gpio_ll_sleep_sel_en(gpio_dev_t *h, int g)   { (void)h; RMW(); EV("slp+ %d", g); }
void gpio_ll_pin_input_hysteresis_disable(gpio_dev_t *h, int g) { (void)h; RMW(); EV("hys- %d", g); }

static void rtc_need(void) { if (!rtc_depth) rmw_unlocked++; }
static int rtc_gpio(int num)
{
    for (int g = 0; g < SOC_GPIO_PIN_COUNT; g++) if (rtc_io_num_map[g] == num) return g;
    return 0;
}
void rtcio_ll_function_select(int n, int f) { rtc_need(); EV("r.fn %d %d", n, f); }
void rtcio_ll_output_mode_set(int n, int m) { rtc_need(); EV("r.omode %d %d", n, m); }
void rtcio_ll_output_disable(int n)  { rtc_need(); EV("r.oe- %d", n); }
void rtcio_ll_input_disable(int n)   { rtc_need(); EV("r.ie- %d", n); }
void rtcio_ll_pullup_enable(int n)   { rtc_need(); EV("r.pu+ %d", n); pad[rtc_gpio(n)].pu = 1; }
void rtcio_ll_pullup_disable(int n)  { rtc_need(); EV("r.pu- %d", n); pad[rtc_gpio(n)].pu = 0; }
void rtcio_ll_pulldown_enable(int n) { rtc_need(); EV("r.pd+ %d", n); pad[rtc_gpio(n)].pd = 1; }
void rtcio_ll_pulldown_disable(int n){ rtc_need(); EV("r.pd- %d", n); pad[rtc_gpio(n)].pd = 0; }
void rtcio_ll_wakeup_enable(int n, gpio_int_type_t t) { rtc_need(); EV("r.wake+ %d %d", n, (int)t); }
void rtcio_ll_wakeup_disable(int n)  { rtc_need(); EV("r.wake- %d", n); }
void rtcio_ll_force_hold_enable(int n)  { rtc_need(); EV("r.hold+ %d", n); }
void rtcio_ll_force_hold_disable(int n) { rtc_need(); EV("r.hold- %d", n); }

int8_t rtc_io_num_map[SOC_GPIO_PIN_COUNT];

static void rtc_map_init(void)
{
    for (int i = 0; i < SOC_GPIO_PIN_COUNT; i++) rtc_io_num_map[i] = -1;
#if defined(FAKE_ESP32)
    static const int8_t of[][2] = { {0,11},{2,12},{4,10},{12,15},{13,14},{14,16},{15,13},{25,6},{26,7},
                                    {27,17},{32,9},{33,8},{34,4},{35,5},{36,0},{37,1},{38,2},{39,3} };
    for (unsigned k = 0; k < sizeof of / sizeof of[0]; k++) rtc_io_num_map[of[k][0]] = of[k][1];
#else
    for (int i = 0; i < SOC_RTCIO_PIN_COUNT; i++) rtc_io_num_map[i] = (int8_t)i;
#endif
}

/* --- helpers -------------------------------------------------------------------------------- */

static void fresh(void)
{
    model_reset();
    rtc_map_init();
#if defined(FAKE_ESP32)
    lp_in_use = 1;
#else
    lp_in_use = 0;
#endif
    if (s_svc != SVC_BUSY) free(s_svc);
    s_svc = NULL; reserved_mask = 0; delay_hook = 0;
    memset(&fake_gpio_hw, 0, sizeof fake_gpio_hw);
    alloc_calls = free_calls = 0;
    fail_alloc = fail_intr = 0; fire_pad = -1; reenter = 0; mem_live = 0; last_status_core = 99;
}

static void expect(const char *const *want, int n, const char *what)
{
    int ok = n == nev;
    for (int i = 0; ok && i < n; i++) ok = strcmp(want[i], ev[i]) == 0;
    t_run++;
    if (!ok) {
        t_fail++;
        fprintf(stderr, "  FAIL %s: sequence differs\n   want:", what);
        for (int i = 0; i < n; i++) fprintf(stderr, " [%s]", want[i]);
        fprintf(stderr, "\n   got: ");
        for (int i = 0; i < nev; i++) fprintf(stderr, " [%s]", ev[i]);
        fprintf(stderr, "\n");
    }
}
#define EXPECT(arr, what) expect(arr, (int)(sizeof(arr) / sizeof(arr[0])), what)

/* --- the pads that hurt: set_dir(OUTPUT), set_dir(INPUT), release ---------------------------- */

#if defined(FAKE_ESP32)
#define HOLD_LOW_PAD 25
#define HOLD_LOW_RTC 6
#else
#define HOLD_LOW_PAD 15
#define HOLD_LOW_RTC 15
#endif

static void test_set_dir_output_on_the_pad_that_must_not_glitch(void)
{
    fresh();
    CHECK_INT(duneos_hal_gpio_set_dir(HOLD_LOW_PAD, DUNEOS_GPIO_DIR_OUTPUT), 0);
#if defined(FAKE_ESP32)
    /* GPIO25: an RTC pad whose pulls are RTC registers; LP IO in use, so the whole RTC disable runs. */
    static const char *const want[] = {
        "reserve 25", "lock", "rtc+", "r.fn 6 0", "r.omode 6 0", "r.oe- 6", "r.ie- 6", "r.pu- 6",
        "r.pd- 6", "rtc-", "ie- 25", "od- 25", "outsig 25 256", "oe+ 25", "func 25 2", "rtc+",
        "r.pu- 6", "rtc-", "rtc+", "r.pd- 6", "rtc-", "itype 25 0", "int- 25", "clr 25", "func 25 2",
        "unlock",
    };
#elif defined(FAKE_ESP32S3)
    static const char *const want[] = {
        "reserve 15", "lock", "rtc+", "r.fn 15 0", "rtc-", "ie- 15", "od- 15", "outsig 15 256",
        "oe+ 15", "func 15 1", "pu- 15", "pd- 15", "itype 15 0", "int- 15", "clr 15", "func 15 1",
        "unlock",
    };
#else
    static const char *const want[] = {
        "reserve 15", "lock", "rtc+", "r.fn 15 0", "rtc-", "ie- 15", "od- 15", "outsig 15 256",
        "oe+ 15", "func 15 1", "pu- 15", "pd- 15", "itype 15 0", "int- 15", "clr 15", "hys- 15",
        "func 15 1", "unlock",
    };
#endif
    EXPECT(want, "set_dir(OUTPUT)");
    CHECK_INT(oe_rose, 1);
    CHECK_INT(rmw_unlocked, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].hold, 1);
    CHECK_INT(lock_depth, 0);
    CHECK_INT(rtc_depth, 0);
}

static void test_the_output_latch_is_not_written_by_set_dir(void)
{
    fresh();
    duneos_hal_gpio_set_dir(HOLD_LOW_PAD, DUNEOS_GPIO_DIR_OUTPUT);
    for (int i = 0; i < nev; i++) CHECK(strncmp(ev[i], "set_level", 9) != 0);
    CHECK_INT(duneos_hal_gpio_set_level(HOLD_LOW_PAD, 1), 0);
    CHECK_INT(nev > 0 && strncmp(ev[nev - 1], "set_level", 9) == 0, 1);
    CHECK_INT(pad[HOLD_LOW_PAD].level_latch, 1);
}

static void test_set_dir_input_never_drives(void)
{
    fresh();
    CHECK_INT(duneos_hal_gpio_set_dir(HOLD_LOW_PAD, DUNEOS_GPIO_DIR_INPUT), 0);
    CHECK_INT(oe_rose, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].ie, 1);
    CHECK_INT(rmw_unlocked, 0);
}

static void test_an_analog_pad_floats_with_its_input_buffer_off(void)
{
    fresh();
    pad[HOLD_LOW_PAD].oe = pad[HOLD_LOW_PAD].ie = 1;
    pad[HOLD_LOW_PAD].pu = pad[HOLD_LOW_PAD].pd = 1;
    oe_rose = 0;
    CHECK_INT(hal_gpio_analog(HOLD_LOW_PAD), 0);
    CHECK_INT(oe_rose, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].oe, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].ie, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].pu + pad[HOLD_LOW_PAD].pd, 0);
    CHECK_INT(rmw_unlocked, 0);
    CHECK_INT(hal_gpio_analog(-1), -EINVAL);
}

static void test_release_never_drives_and_the_pull_is_applied_last(void)
{
    fresh();
    pad[HOLD_LOW_PAD].oe = 1;
    pad[HOLD_LOW_PAD].pu = 0;
    oe_rose = 0;
    CHECK_INT(duneos_hal_gpio_release(HOLD_LOW_PAD, DUNEOS_GPIO_PULL_UP), 0);
    CHECK_INT(oe_rose, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].oe, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].pu, 1);
    CHECK_INT(pad[HOLD_LOW_PAD].pd, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].ie, 1);
    CHECK_INT(pad[HOLD_LOW_PAD].outsig, 256);
    CHECK_INT(rmw_unlocked, 0);
    CHECK_INT(pad[HOLD_LOW_PAD].hold, 1);
    int rom = 0;
    for (int i = 0; i < nev; i++)
        if (!strncmp(ev[i], "rom_connect", 11)) rom++;
    CHECK_INT(rom, 0);
}

static void test_release_sequence_on_a_plain_pad(void)
{
    fresh();
    CHECK_INT(duneos_hal_gpio_release(5, DUNEOS_GPIO_PULL_NONE), 0);
#if defined(FAKE_ESP32)
    static const char *const want[] = {
        "lock", "int- 5", "clr 5", "pu+ 5", "pd- 5", "ie- 5", "oe- 5", "oectl 5 0 0", "func 5 2",
        "outsig 5 256", "func 5 2", "unlock", "revoke 5", "lock", "ie+ 5",
        "od- 5", "oe- 5", "oectl 5 0 0", "func 5 2", "pu- 5", "pd- 5", "itype 5 0", "int- 5", "clr 5",
        "func 5 2", "unlock",
    };
#elif defined(FAKE_ESP32S3)
    static const char *const want[] = {
        "lock", "int- 5", "clr 5", "pu+ 5", "pd- 5", "ie- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "outsig 5 256", "rtc+", "r.fn 5 0", "rtc-", "func 5 1", "unlock", "revoke 5", "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0",
        "func 5 1", "pu- 5", "pd- 5", "itype 5 0", "int- 5", "clr 5", "func 5 1", "unlock",
    };
#else
    static const char *const want[] = {
        "lock", "int- 5", "clr 5", "pu+ 5", "pd- 5", "ie- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "outsig 5 256", "rtc+", "r.fn 5 0", "rtc-", "func 5 1", "unlock", "revoke 5", "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0",
        "func 5 1", "pu- 5", "pd- 5", "itype 5 0", "int- 5", "clr 5", "hys- 5", "func 5 1", "unlock",
    };
#endif
    EXPECT(want, "release(NONE)");
}

static void test_set_pull_touches_only_the_pulls(void)
{
    fresh();
    pad[20].oe = 1;
    CHECK_INT(duneos_hal_gpio_set_pull(20, DUNEOS_GPIO_PULL_UP), 0);
    static const char *const want_up[] = { "lock", "pd- 20", "pu+ 20", "unlock" };
    expect(want_up, 4, "set_pull(UP)");
    CHECK_INT(pad[20].oe, 1);
    CHECK_INT(oe_rose, 0);
    nev = 0;
    CHECK_INT(duneos_hal_gpio_set_pull(20, DUNEOS_GPIO_PULL_DOWN), 0);
    static const char *const want_dn[] = { "lock", "pd+ 20", "pu- 20", "unlock" };
    expect(want_dn, 4, "set_pull(DOWN)");
    nev = 0;
    duneos_hal_gpio_set_pull(20, DUNEOS_GPIO_PULL_UPDOWN);
    static const char *const want_ud[] = { "lock", "pd+ 20", "pu+ 20", "unlock" };
    expect(want_ud, 4, "set_pull(UPDOWN)");
    nev = 0;
    duneos_hal_gpio_set_pull(20, DUNEOS_GPIO_PULL_NONE);
    static const char *const want_no[] = { "lock", "pd- 20", "pu- 20", "unlock" };
    expect(want_no, 4, "set_pull(NONE)");
    CHECK_INT(rmw_unlocked, 0);
}

static void test_arguments_keep_the_old_errno(void)
{
    fresh();
    errno = 0; CHECK_INT(duneos_hal_gpio_set_pull(5, (duneos_gpio_pull_t)9), -1); CHECK_INT(errno, EINVAL);
    errno = 0; CHECK_INT(duneos_hal_gpio_release(5, DUNEOS_GPIO_PULL_UPDOWN), -1); CHECK_INT(errno, EINVAL);
    errno = 0; CHECK_INT(duneos_hal_gpio_set_dir(-1, DUNEOS_GPIO_DIR_INPUT), -1); CHECK_INT(errno, EINVAL);
    errno = 0; CHECK_INT(duneos_hal_gpio_set_dir(GPIO_NUM_MAX, DUNEOS_GPIO_DIR_INPUT), -1); CHECK_INT(errno, EINVAL);
    errno = 0; CHECK_INT(duneos_hal_gpio_set_level(-1, 1), -1); CHECK_INT(errno, EINVAL);
    errno = 0; CHECK_INT(duneos_hal_gpio_get_level(GPIO_PIN_COUNT), -1); CHECK_INT(errno, EINVAL);
    errno = 0; CHECK_INT(duneos_hal_gpio_set_intr(5, (duneos_gpio_intr_type_t)99, NULL, NULL), -1);
    CHECK_INT(errno, EINVAL);
    CHECK_INT(duneos_hal_gpio_count(), GPIO_NUM_MAX);
    CHECK_INT(nev, 0);
}

/* --- interrupts: one owner ------------------------------------------------------------------ */

static int handler_hits;
static void handler(void *arg) { EV("handler %d", *(int *)arg); handler_hits++; }

static void test_disable_before_any_handler_allocates_nothing(void)
{
    fresh();
    alloc_calls = 0;
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_DISABLE, NULL, NULL), 0);
    CHECK_INT(alloc_calls, 0);
    CHECK(s_svc == NULL);
}

static void test_the_service_is_taken_once_on_the_gpio_source(void)
{
    static int arg = 7;
    fresh();
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_NEGEDGE, handler, &arg), 0);
    CHECK_INT(duneos_hal_gpio_set_intr(6, DUNEOS_GPIO_INTR_LOW_LEVEL, handler, &arg), 0);
    CHECK_INT(alloc_calls, 1);
    CHECK_INT(alloc_src, GPIO_LL_INTR_SOURCE0);
    CHECK(alloc_fn == gpio_isr);
    CHECK(alloc_arg == s_svc);
    CHECK_INT(pad[5].intr_type, GPIO_INTR_NEGEDGE);
    CHECK_INT(pad[5].intr_ena, 1);
    CHECK_INT(pad[6].intr_type, GPIO_INTR_LOW_LEVEL);
    CHECK_INT(rmw_unlocked, 0);
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_DISABLE, NULL, NULL), 0);
    CHECK_INT(pad[5].intr_ena, 0);
    CHECK_INT(pad[5].intr_type, GPIO_INTR_DISABLE);
    CHECK(s_svc->tab[5].fn == NULL);
}

static void test_set_intr_sequence_on_a_plain_pad(void)
{
    static int arg = 1;
    fresh();
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_NEGEDGE, handler, &arg), 0);
#if defined(FAKE_ESP32)
    static const char *const want[] = {
        "lock", "unlock", "intr_alloc", "lock", "unlock",
        "lock", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0", "func 5 2", "pu- 5", "pd- 5", "itype 5 2",
        "clr 5", "int+ 5 c1", "func 5 2", "unlock",
        "lock", "int- 5", "clr 5", "clr 5", "int+ 5 c1", "unlock",
    };
#elif defined(FAKE_ESP32S3)
    static const char *const want[] = {
        "lock", "unlock", "intr_alloc", "lock", "unlock",
        "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "pu- 5", "pd- 5", "itype 5 2", "clr 5", "int+ 5 c0", "func 5 1", "unlock",
        "lock", "int- 5", "clr 5", "clr 5", "int+ 5 c0", "unlock",
    };
#else
    static const char *const want[] = {
        "lock", "unlock", "intr_alloc", "lock", "unlock",
        "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "pu- 5", "pd- 5", "itype 5 2", "clr 5", "int+ 5 c0", "hys- 5", "func 5 1", "unlock",
        "lock", "int- 5", "clr 5", "clr 5", "int+ 5 c0", "unlock",
    };
#endif
    EXPECT(want, "set_intr(NEGEDGE)");
    CHECK_INT(rmw_unlocked, 0);
}

static void test_an_edge_is_cleared_before_its_handler_and_a_level_after(void)
{
    static int a5 = 5, a6 = 6;
    fresh();
    duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_ANYEDGE, handler, &a5);
    duneos_hal_gpio_set_intr(6, DUNEOS_GPIO_INTR_HIGH_LEVEL, handler, &a6);
    nev = 0; handler_hits = 0;
    pad[5].status = 1;
    gpio_isr(s_svc);
    static const char *const edge[] = { "clr 5", "handler 5" };
    expect(edge, 2, "edge ISR");
    nev = 0;
    pad[6].status = 1;
    gpio_isr(s_svc);
    static const char *const level[] = { "handler 6", "clr 6" };
    expect(level, 2, "level ISR");
    nev = 0;
    pad[9].status = 1;
    gpio_isr(s_svc);
    static const char *const nobody[] = { "clr 9" };
    expect(nobody, 1, "a pad with no handler is still cleared");
}

static void test_esp_idf_users_of_the_service_land_on_the_one_table(void)
{
    fresh();
    CHECK_INT(__wrap_gpio_install_isr_service(0), ESP_OK);
    CHECK_INT(__wrap_gpio_install_isr_service(0), ESP_OK);
    CHECK_INT(alloc_calls, 1);
    CHECK_INT(fake_klog_errors, 0);
}

static void test_wake_arm_masks_before_arming_and_sleep_flag_comes_last(void)
{
    static int arg = 3;
    fresh();
    CHECK_INT(duneos_hal_gpio_wake_arm(14, 0, handler, &arg), 0);
    CHECK_INT(strcmp(ev[nev - 1], "sleep_wake"), 0);
    int first_int_off = -1, wake_on = -1;
    for (int i = 0; i < nev; i++) {
        if (first_int_off < 0 && !strcmp(ev[i], "int- 14")) first_int_off = i;
        if (!strcmp(ev[i], "wake+ 14")) wake_on = i;
    }
    CHECK(first_int_off >= 0 && wake_on > first_int_off);
    CHECK_INT(pad[14].intr_type, GPIO_INTR_LOW_LEVEL);
    CHECK_INT(pad[14].intr_ena, 1);
    CHECK_INT(rmw_unlocked, 0);
    nev = 0;
    duneos_hal_gpio_wake_mask(14);
    static const char *const mask[] = { "lock_isr", "int- 14", "clr 14", "unlock_isr" };
    expect(mask, 4, "wake_mask");
    CHECK_INT(duneos_hal_gpio_wake_disarm(14), 0);
    CHECK_INT(pad[14].intr_ena, 0);
    CHECK(s_svc->tab[14].fn == NULL);
}

static void test_a_failed_interrupt_allocation_is_undone_and_reported(void)
{
    fresh();
    fail_alloc = 1;
    errno = 0;
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_POSEDGE, NULL, NULL), -1);
    CHECK_INT(errno, EIO);
    CHECK(s_svc == NULL);
    fail_alloc = 0;
    fail_intr = 1;
    errno = 0;
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_POSEDGE, NULL, NULL), -1);
    CHECK_INT(errno, EIO);
    CHECK(s_svc == NULL);
    CHECK_INT(pad[5].intr_ena, 0);
}


static int has(const char *what)
{
    for (int i = 0; i < nev; i++) if (!strcmp(ev[i], what)) return i;
    return -1;
}

#if defined(FAKE_ESP32)
#define HI_PAD 39
#else
#define HI_PAD 40
#endif

static void test_a_pad_the_driver_configured_itself_lands_on_our_table(void)
{
    static int a7 = 7, a8 = 8;
    fresh();
    /* esp_hosted sets the interrupt type through gpio_config() and then adds its handler. */
    fake_gpio_hw.pin[7].int_type = GPIO_INTR_NEGEDGE;
    fake_gpio_hw.pin[8].int_type = GPIO_INTR_HIGH_LEVEL;
    CHECK_INT(__wrap_gpio_isr_handler_add(7, handler, &a7), ESP_OK);
    CHECK_INT(__wrap_gpio_isr_handler_add(8, handler, &a8), ESP_OK);
    CHECK_INT(alloc_calls, 1);
    CHECK_INT(pad[7].intr_ena, 1);
    nev = 0;
    pad[7].status = 1;
    gpio_isr(s_svc);
    static const char *const edge[] = { "clr 7", "handler 7" };
    expect(edge, 2, "a foreign edge pad is cleared before its handler");
    nev = 0;
    pad[8].status = 1;
    gpio_isr(s_svc);
    static const char *const level[] = { "handler 8", "clr 8" };
    expect(level, 2, "a foreign level pad is cleared after its handler");
    CHECK_INT(__wrap_gpio_isr_handler_remove(7), ESP_OK);
    CHECK_INT(pad[7].intr_ena, 0);
    CHECK(s_svc->tab[7].fn == NULL);
    CHECK_INT(__wrap_gpio_isr_handler_add(-1, handler, &a7), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_isr_handler_add(7, NULL, &a7), ESP_ERR_INVALID_ARG);
}

static void test_a_caller_that_finds_the_service_half_built_waits_for_it(void)
{
    fresh();
    s_svc = SVC_BUSY;
    delay_hook = 1;
    CHECK_INT(service_ensure(), 0);
    CHECK_INT(alloc_calls, 0);
    CHECK(svc() != NULL);
    fresh();
    s_svc = SVC_BUSY;
    delay_hook = 2;
    CHECK_INT(service_ensure(), -EIO);
    CHECK(svc() == NULL);
}

static void test_a_failed_interrupt_leaves_nothing_and_the_next_call_retries(void)
{
    fresh();
    fail_intr = 1;
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_POSEDGE, handler, NULL), -1);
    CHECK(s_svc == NULL);
    CHECK_INT(fake_klog_errors, 1);
    CHECK_INT(mem_live, 0);
    fail_intr = 0;
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_POSEDGE, handler, NULL), 0);
    CHECK_INT(alloc_calls, 2);
    CHECK(s_svc != NULL && s_svc != SVC_BUSY);
}

static void test_an_interrupt_between_the_allocation_and_the_publication_is_cleared(void)
{
    fresh();
    pad[5].intr_ena = 1;
    fire_pad = 5;
    CHECK_INT(service_ensure(), 0);
    CHECK_INT(pad[5].status, 0);
#if defined(FAKE_ESP32)
    CHECK_INT(last_status_core, 1);
#else
    CHECK_INT(last_status_core, 0);
#endif
    CHECK(s_svc != NULL && s_svc != SVC_BUSY);
}

static void test_a_second_builder_finds_the_claim_and_does_not_allocate(void)
{
    fresh();
    reenter = 1;
    CHECK_INT(service_ensure(), 0);
    CHECK_INT(reenter_calls, 1);
    CHECK_INT(reenter_rc, -EIO);
    CHECK_INT(alloc_calls, 1);
}

static void test_a_builder_that_never_finishes_is_waited_for_a_bounded_time(void)
{
    fresh();
    s_svc = SVC_BUSY;
    const uint32_t t0 = fake_ms;
    CHECK_INT(service_ensure(), -ETIMEDOUT);
    CHECK(s_svc == SVC_BUSY);
    CHECK_INT(fake_klog_errors, 1);
    CHECK(fake_ms - t0 >= 1000 && fake_ms - t0 < 2000);
}

static void test_revoke_gives_the_pad_back_without_touching_it(void)
{
    fresh();
    duneos_hal_gpio_set_dir(12, DUNEOS_GPIO_DIR_OUTPUT);
    CHECK(reserved_mask & (1ull << 12));
    nev = 0;
    CHECK_INT(duneos_hal_gpio_revoke(12), 0);
    CHECK(!(reserved_mask & (1ull << 12)));
    CHECK_INT(pad[12].oe, 1);
    CHECK_INT(nev, 1);
    errno = 0; CHECK_INT(duneos_hal_gpio_revoke(-1), -1); CHECK_INT(errno, EINVAL);
}

static void test_wake_disarm_clears_every_wake_bit(void)
{
    static int arg = 3;
    fresh();
    duneos_hal_gpio_wake_arm(14, 0, handler, &arg);
#if defined(FAKE_ESP32)
    CHECK(has("lpclk 14 1") < 0);
    CHECK(has("r.wake+ 16 4") >= 0);
#else
    CHECK(has("lpclk 14 1") >= 0);
    CHECK(has("r.wake+ 14 4") >= 0);
    CHECK(has("slp- 14") >= 0);
#endif
    CHECK(has("wake+ 14") >= 0);
    nev = 0;
    CHECK_INT(duneos_hal_gpio_wake_disarm(14), 0);
#if defined(FAKE_ESP32)
    static const char *const want[] = {
        "lock", "int- 14", "clr 14", "unlock", "lock", "int- 14", "clr 14", "unlock",
        "rtc+", "r.wake- 16", "rtc-", "lock", "wake- 14", "unlock",
    };
#else
    static const char *const want[] = {
        "lock", "int- 14", "clr 14", "unlock", "lock", "int- 14", "clr 14", "unlock",
        "rtc+", "r.wake- 14", "rtc-", "lpclk 14 0", "lock", "wake- 14", "slp+ 14", "unlock",
    };
#endif
    EXPECT(want, "wake_disarm");
}

static void test_the_lp_io_clock_is_forced_off_when_the_pad_was_in_use(void)
{
#if !defined(FAKE_ESP32)
    fresh();
    lp_in_use = 1;
    CHECK_INT(duneos_hal_gpio_set_dir(5, DUNEOS_GPIO_DIR_INPUT), 0);
    int fn = has("r.fn 5 0"), om = has("r.omode 5 0"), pd = has("r.pd- 5"), off = has("lpclk_off 5");
    CHECK(fn >= 0 && om > fn && pd > om && off > pd);
    nev = 0;
    lp_in_use = 0;
    duneos_hal_gpio_set_dir(5, DUNEOS_GPIO_DIR_INPUT);
    CHECK(has("lpclk_off 5") < 0 && has("r.omode 5 0") < 0);
#endif
}

static void test_a_reserved_pad_is_warned_about_and_a_free_one_is_not(void)
{
    fresh();
    duneos_hal_gpio_set_dir(20, DUNEOS_GPIO_DIR_OUTPUT);
    CHECK_INT(fake_conflict_warnings, 0);
    duneos_hal_gpio_set_dir(20, DUNEOS_GPIO_DIR_OUTPUT);
    CHECK_INT(fake_conflict_warnings, 1);
    reserved_mask |= 1ULL << 21;
    pad[21].ie = 1;
    duneos_hal_gpio_set_dir(21, DUNEOS_GPIO_DIR_INPUT);
    CHECK_INT(fake_conflict_warnings, 2);
    duneos_hal_gpio_release(21, DUNEOS_GPIO_PULL_NONE);
    CHECK_INT(fake_conflict_warnings, 2);
}

static void test_pads_of_the_high_register_are_cleared_and_read_there(void)
{
    static int arg = 9;
    fresh();
    CHECK_INT(duneos_hal_gpio_set_intr(HI_PAD, DUNEOS_GPIO_INTR_ANYEDGE, handler, &arg), 0);
    char clrh[24];
    snprintf(clrh, sizeof clrh, "clrh %d", HI_PAD);
    CHECK(has(clrh) >= 0);
    nev = 0; handler_hits = 0;
    pad[HI_PAD].status = 1;
    gpio_isr(s_svc);
    CHECK_INT(handler_hits, 1);
    CHECK(has(clrh) >= 0 && has(clrh) < has("handler 9"));
    pad[HI_PAD].level_latch = 1;
    CHECK_INT(duneos_hal_gpio_get_level(HI_PAD), 1);
    CHECK_INT(duneos_hal_gpio_set_intr(HI_PAD, DUNEOS_GPIO_INTR_DISABLE, NULL, NULL), 0);
    CHECK_INT(pad[HI_PAD].intr_ena, 0);
}

static void test_a_released_chip_select_is_driven_high_with_its_pull_up_kept(void)
{
    fresh();
    pad[12].oe = 1;
    CHECK_INT(duneos_hal_gpio_release(12, DUNEOS_GPIO_PULL_UP), 0);
    CHECK_INT(pad[12].pu, 1);
    CHECK_INT(duneos_hal_gpio_set_level(12, 1), 0);
    CHECK_INT(duneos_hal_gpio_set_dir(12, DUNEOS_GPIO_DIR_OUTPUT), 0);
    CHECK_INT(pad[12].pu, 0);
    CHECK_INT(pad[12].oe, 1);
    CHECK_INT(duneos_hal_gpio_set_pull(12, DUNEOS_GPIO_PULL_UP), 0);
    CHECK_INT(pad[12].pu, 1);
    CHECK_INT(pad[12].oe, 1);
    CHECK_INT(pad[12].level_latch, 1);
}

/* The Guition swaps the PHYs: GPIO24 to 27 are the OTG controller's pads, and ESP-IDF's pad calls
 * would clear its pad-enable bit (a bus reset). Every public call, on every one of those pads,
 * writes the IO MUX field and nothing of a USB controller; the same calls on the same pads with the
 * default wiring do reach the model (the counter is not dead). */
static void test_no_pad_call_writes_a_usb_bit_while_the_phys_are_swapped(void)
{
#if defined(FAKE_ESP32P4)
    for (int swapped = 0; swapped <= 1; swapped++) {
        for (int g = 24; g <= 27; g++) {
            fresh();
            fake_phys_swapped = swapped;
            const bool bus = swapped && (g == 24 || g == 25);
            const int want = bus ? -1 : 0;
            CHECK_INT(duneos_hal_gpio_set_dir(g, DUNEOS_GPIO_DIR_OUTPUT), want);
            CHECK_INT(duneos_hal_gpio_set_dir(g, DUNEOS_GPIO_DIR_INPUT), want);
            CHECK_INT(duneos_hal_gpio_set_pull(g, DUNEOS_GPIO_PULL_NONE), want);
            CHECK_INT(duneos_hal_gpio_set_pull(g, DUNEOS_GPIO_PULL_UP), want);
            CHECK_INT(duneos_hal_gpio_release(g, DUNEOS_GPIO_PULL_UP), want);
            CHECK_INT(duneos_hal_gpio_release(g, DUNEOS_GPIO_PULL_NONE), want);
            CHECK_INT(duneos_hal_gpio_set_intr(g, DUNEOS_GPIO_INTR_POSEDGE, handler, NULL), want);
            if (bus) {
                CHECK_INT(errno, EBUSY);
                CHECK_INT(usb_bit_writes, 0);
                CHECK_INT(fake_io_mux.gpio[g].mcu_sel, 0);
                CHECK_INT(pad[g].oe, 0);
                CHECK_INT(pad[g].ie, 0);
                CHECK_INT(pad[g].pu, 0);
                CHECK_INT(pad[g].intr_ena, 0);
                continue;
            }
            if (swapped) {
                CHECK_INT(usb_bit_writes, 0);
                CHECK_INT(fake_io_mux.gpio[g].mcu_sel, PIN_FUNC_GPIO);
                CHECK_INT(fake_io_mux.gpio[g].fun_wpu, 0);
            } else {
                CHECK(usb_bit_writes > 0);
            }
        }
    }
    fresh();
    fake_phys_swapped = 1;
    CHECK_INT(duneos_hal_gpio_release(5, DUNEOS_GPIO_PULL_UP), 0);
    CHECK_INT(usb_bit_writes, 0);
    CHECK_INT(SIM(5).func, PIN_FUNC_GPIO);
    CHECK_INT(fake_io_mux.gpio[5].mcu_sel, 0);
#endif
}

/* --- ESP-IDF's names (hal_gpio_names.c): the driver's writes, in its order, under the one lock ------- */

#define NAME(what, call, ...)                                       \
    do {                                                            \
        fresh();                                                    \
        CHECK_INT(call, ESP_OK);                                    \
        static const char *const want[] = { __VA_ARGS__ };          \
        EXPECT(want, what);                                         \
        CHECK_INT(rmw_unlocked, 0);                                 \
        CHECK_INT(lock_depth + rtc_depth, 0);                       \
    } while (0)

static void test_the_names_make_the_drivers_writes(void)
{
#if defined(FAKE_ESP32)
#define FN "2"
#define FROM_RTC                    /* pad 5 is no RTC pad there */
#else
#define FN "1"
#define FROM_RTC "rtc+", "r.fn 5 0", "rtc-",
#endif
    /* Pad 33: no RTC pad on the S3 and the P4; the plain ESP32's has its pulls in the RTC block. */
    NAME("func_sel", __wrap_gpio_func_sel(5, 3), "lock", "func 5 3", "unlock");
    NAME("iomux_input", __wrap_gpio_iomux_input(5, 3, 14), "lock", "from 14 0", "ie+ 5", "func 5 3", "unlock");
    NAME("iomux_output", __wrap_gpio_iomux_output(5, 3), "lock", "func 5 3", "unlock");
    NAME("matrix_input", __wrap_gpio_matrix_input(5, 14, true), "lock", "ie+ 5", "insig 14 5 1", "unlock");
    NAME("a constant", __wrap_gpio_matrix_input(GPIO_MATRIX_CONST_ONE_INPUT, 14, false), "lock", "insig 14 56 0", "unlock");
    NAME("matrix_output", __wrap_gpio_matrix_output(5, 14, false, false), "lock", "func 5 " FN, "rom_connect 5 14", "unlock");
    NAME("output_disable", __wrap_gpio_output_disable(5), "lock", "oe- 5", "oectl 5 0 0", "func 5 " FN, "unlock");
    NAME("input_enable", __wrap_gpio_input_enable(5), "lock", "ie+ 5", "unlock");
    NAME("set_intr_type", __wrap_gpio_set_intr_type(5, GPIO_INTR_LOW_LEVEL), "lock", "itype 5 4", "unlock");
    NAME("intr_enable", __wrap_gpio_intr_enable(5), "lock", "clr 5", "int+ 5 c0", "unlock");
    NAME("intr_disable", __wrap_gpio_intr_disable(5), "lock", "int- 5", "unlock");
    NAME("pullup_en", __wrap_gpio_pullup_en(5), "lock", "pu+ 5", "unlock");
    NAME("pullup_dis", __wrap_gpio_pullup_dis(5), "lock", "pu- 5", "unlock");
    NAME("pulldown_en", __wrap_gpio_pulldown_en(5), "lock", "pd+ 5", "unlock");
    NAME("pulldown_dis", __wrap_gpio_pulldown_dis(5), "lock", "pd- 5", "unlock");
    NAME("direction", __wrap_gpio_set_direction(5, GPIO_MODE_INPUT_OUTPUT_OD), "lock", "ie+ 5", "od+ 5",
         "outsig 5 256", "oe+ 5", "func 5 " FN, "unlock");
    NAME("reset_pin", __wrap_gpio_reset_pin(5), "lock", "int- 5", "clr 5", "pu+ 5", "pd- 5", "ie- 5", "oe- 5",
         "oectl 5 0 0", "func 5 " FN, FROM_RTC "func 5 " FN, "unlock", "revoke 5");
    NAME("sleep_sel_en", __wrap_gpio_sleep_sel_en(5), "lock", "slp+ 5", "unlock");
    NAME("sleep_sel_dis", __wrap_gpio_sleep_sel_dis(5), "lock", "slp- 5", "unlock");
    NAME("sleep direction", __wrap_gpio_sleep_set_direction(5, GPIO_MODE_INPUT), "lock", "s.ie+ 5", "s.oe- 5", "unlock");
    NAME("sleep pull up", __wrap_gpio_sleep_set_pull_mode(5, GPIO_PULLUP_ONLY), "lock", "s.pd- 5", "s.pu+ 5", "unlock");
    NAME("sleep pull down", __wrap_gpio_sleep_set_pull_mode(5, GPIO_PULLDOWN_ONLY), "lock", "s.pd+ 5", "s.pu- 5", "unlock");
    NAME("sleep, both", __wrap_gpio_sleep_set_pull_mode(5, GPIO_PULLUP_PULLDOWN), "lock", "s.pd+ 5", "s.pu+ 5", "unlock");
    NAME("sleep, none", __wrap_gpio_sleep_set_pull_mode(5, GPIO_FLOATING), "lock", "s.pd- 5", "s.pu- 5", "unlock");
#if !defined(FAKE_ESP32)
    NAME("hold", __wrap_gpio_hold_en(33), "lock", "hold+ 33", "unlock");
    NAME("release a hold", __wrap_gpio_hold_dis(33), "lock", "hold- 33", "unlock");
#endif
#if defined(FAKE_ESP32P4)
    NAME("drive", __wrap_gpio_set_drive_capability(5, GPIO_DRIVE_CAP_3), "lock", "drive 5 3", "unlock");
#endif
}

static void test_the_names_on_an_rtc_pad(void)
{
    fresh();
    CHECK(__wrap_rtc_gpio_is_valid_gpio(HOLD_LOW_PAD) && !__wrap_rtc_gpio_is_valid_gpio(40) &&
          !__wrap_rtc_gpio_is_valid_gpio(GPIO_PIN_COUNT));
    CHECK_INT(__wrap_rtc_io_number_get(HOLD_LOW_PAD), HOLD_LOW_RTC);
    CHECK_INT(__wrap_gpio_hold_en(HOLD_LOW_PAD), ESP_OK);
    CHECK_INT(__wrap_gpio_hold_dis(HOLD_LOW_PAD), ESP_OK);
    char on[16], off[16];
    snprintf(on, sizeof on, "r.hold+ %d", HOLD_LOW_RTC);
    snprintf(off, sizeof off, "r.hold- %d", HOLD_LOW_RTC);
    const char *want[] = { "rtc+", on, "rtc-", "rtc+", off, "rtc-" };
    EXPECT(want, "hold of an RTC pad");
    CHECK_INT(rmw_unlocked, 0);
}

/* gpio_config() of ESP-IDF's code and set_dir() of DuneOS's go through one function. */
static void test_config_is_the_hal_path(void)
{
    char hal[MAXEV][48];
    fresh();
    CHECK_INT(duneos_hal_gpio_set_dir(5, DUNEOS_GPIO_DIR_OUTPUT), 0);
    int n = nev;
    memcpy(hal, ev, sizeof hal);
    fresh();
    const pads_config_t one = { .pin_bit_mask = 1ull << 5, .mode = GPIO_MODE_OUTPUT };
    CHECK_INT(__wrap_gpio_config(&one), ESP_OK);
    CHECK_INT(nev, n);
    for (int i = 0; i < n; i++) CHECK_STR(ev[i], hal[i]);

    fresh();
    const pads_config_t two = { .pin_bit_mask = 1ull << 5 | 1ull << 33, .mode = GPIO_MODE_INPUT_OUTPUT_OD,
                                .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_NEGEDGE };
    CHECK_INT(__wrap_gpio_config(&two), ESP_OK);
    CHECK(pad[5].oe && pad[33].oe && pad[5].ie && pad[33].ie && pad[5].pu && pad[33].pu && !pad[5].pd);
    CHECK(pad[5].intr_type == GPIO_INTR_NEGEDGE && pad[33].intr_ena);
    CHECK_INT(rmw_unlocked, 0);

    fresh();
    pad[5].oe = 1;
    reserved_mask = 1ull << 5;
    CHECK_INT(__wrap_gpio_reset_pin(5), ESP_OK);
    CHECK(!pad[5].oe && !pad[5].ie && pad[5].pu && !pad[5].pd && !pad[5].intr_ena && !reserved_mask);
}

static void test_the_names_refuse_a_pad_that_is_not_one(void)
{
    fresh();
    const pads_config_t none = { .mode = GPIO_MODE_INPUT }, far = { .pin_bit_mask = 1ull << 60, .mode = GPIO_MODE_INPUT };
    CHECK_INT(__wrap_gpio_config(NULL), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_config(&none), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_config(&far), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_set_level(-1, 1), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_pullup_en(-1), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_matrix_output(60, 1, false, false), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_matrix_input(60 + 4, 1, false), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_set_intr_type(5, GPIO_INTR_MAX), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_reset_pin(-1), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_gpio_hold_en(41), ESP_ERR_NOT_SUPPORTED);
#if defined(FAKE_ESP32)
    CHECK_INT(__wrap_gpio_set_direction(34, GPIO_MODE_OUTPUT), ESP_ERR_INVALID_ARG);     /* input only */
    CHECK_INT(__wrap_gpio_pullup_en(34), ESP_ERR_INVALID_ARG);
#endif
    CHECK_INT(nev, 0);
}

/* ESP-IDF's code may not reach a USB controller's bits either (the Guition's connector). */
static void test_the_names_write_no_usb_bit_while_the_phys_are_swapped(void)
{
#if defined(FAKE_ESP32P4)
    for (int swapped = 0; swapped <= 1; swapped++) {
        fresh();
        fake_phys_swapped = swapped;
        (void)__wrap_gpio_func_sel(26, 2);
        (void)__wrap_gpio_iomux_input(26, 2, 14);
        (void)__wrap_gpio_iomux_output(27, 2);
        (void)__wrap_gpio_matrix_output(26, 14, false, false);
        (void)__wrap_gpio_output_disable(27);
        (void)__wrap_gpio_pullup_dis(27);
        CHECK(swapped ? usb_bit_writes == 0 : usb_bit_writes >= 6);
    }
#endif
}

int main(void)
{
    test_set_dir_output_on_the_pad_that_must_not_glitch();
    test_the_output_latch_is_not_written_by_set_dir();
    test_set_dir_input_never_drives();
    test_an_analog_pad_floats_with_its_input_buffer_off();
    test_release_never_drives_and_the_pull_is_applied_last();
    test_release_sequence_on_a_plain_pad();
    test_set_pull_touches_only_the_pulls();
    test_arguments_keep_the_old_errno();
    test_disable_before_any_handler_allocates_nothing();
    test_the_service_is_taken_once_on_the_gpio_source();
    test_set_intr_sequence_on_a_plain_pad();
    test_an_edge_is_cleared_before_its_handler_and_a_level_after();
    test_esp_idf_users_of_the_service_land_on_the_one_table();
    test_wake_arm_masks_before_arming_and_sleep_flag_comes_last();
    test_a_failed_interrupt_allocation_is_undone_and_reported();
    test_a_pad_the_driver_configured_itself_lands_on_our_table();
    test_a_caller_that_finds_the_service_half_built_waits_for_it();
    test_a_failed_interrupt_leaves_nothing_and_the_next_call_retries();
    test_an_interrupt_between_the_allocation_and_the_publication_is_cleared();
    test_a_second_builder_finds_the_claim_and_does_not_allocate();
    test_a_builder_that_never_finishes_is_waited_for_a_bounded_time();
    test_revoke_gives_the_pad_back_without_touching_it();
    test_wake_disarm_clears_every_wake_bit();
    test_the_lp_io_clock_is_forced_off_when_the_pad_was_in_use();
    test_a_reserved_pad_is_warned_about_and_a_free_one_is_not();
    test_pads_of_the_high_register_are_cleared_and_read_there();
    test_a_released_chip_select_is_driven_high_with_its_pull_up_kept();
    test_no_pad_call_writes_a_usb_bit_while_the_phys_are_swapped();
    test_the_names_make_the_drivers_writes();
    test_the_names_on_an_rtc_pad();
    test_config_is_the_hal_path();
    test_the_names_refuse_a_pad_that_is_not_one();
    test_the_names_write_no_usb_bit_while_the_phys_are_swapped();
    return t_report("test_hal_ll_gpio");
}
