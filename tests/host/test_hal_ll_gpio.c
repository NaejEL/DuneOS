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

#include "hal/gpio_ll.h"
#include "hal/rtc_io_ll.h"
#include "hal/rtc_io_periph.h"
#include "ll_idf.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_sleep.h"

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
int  osal_core_id(void) { return 1; }
void *osal_mem_calloc(size_t n, size_t s, uint32_t f) { (void)f; return fail_alloc ? NULL : calloc(n, s); }
void  osal_mem_free(void *p) { free(p); }

uint64_t esp_gpio_reserve(uint64_t m)     { EV("reserve %d", __builtin_ctzll(m)); return 0; }
uint64_t esp_gpio_revoke(uint64_t m)      { EV("revoke %d", __builtin_ctzll(m)); return 0; }
uint64_t esp_gpio_is_reserved(uint64_t m) { (void)m; return 0; }
static int lp_in_use;
bool ll_lp_io_in_use(int g)               { (void)g; return lp_in_use; }
void ll_lp_io_clock(int g, bool on)       { EV("lpclk %d %d", g, on); }
void ll_lp_io_clock_force_off(int g)      { EV("lpclk_off %d", g); }

static int       alloc_calls, free_calls, alloc_src, fail_intr;
static void    (*alloc_fn)(void *);
esp_err_t ll_intr_alloc(int src, int fl, intr_handler_t fn, void *a, intr_handle_t *h)
{
    (void)fl; (void)a; alloc_calls++; alloc_src = src; alloc_fn = fn; *h = (void *)1; EV("intr_alloc");
    return fail_intr ? ESP_FAIL : ESP_OK;
}
esp_err_t ll_intr_free(intr_handle_t h) { (void)h; free_calls++; return ESP_OK; }

void esp_rom_gpio_connect_out_signal(uint32_t g, uint32_t s, bool i, bool o)
{
    (void)i; (void)o; RMW(); EV("rom_connect %u %u", g, s); SIM(g).outsig = (int)s;
}
esp_err_t esp_sleep_enable_gpio_wakeup(void) { EV("sleep_wake"); return ESP_OK; }

int  gpio_ll_get_level(gpio_dev_t *h, int g) { (void)h; return SIM(g).level_latch; }
void gpio_ll_set_level(gpio_dev_t *h, int g, uint32_t v) { (void)h; EV("set_level %d %u", g, v); SIM(g).level_latch = (int)v; }
void gpio_ll_pullup_en(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("pu+ %d", g); SIM(g).pu = 1; }
void gpio_ll_pullup_dis(gpio_dev_t *h, int g)   { (void)h; RMW(); EV("pu- %d", g); SIM(g).pu = 0; }
void gpio_ll_pulldown_en(gpio_dev_t *h, int g)  { (void)h; RMW(); EV("pd+ %d", g); SIM(g).pd = 1; }
void gpio_ll_pulldown_dis(gpio_dev_t *h, int g) { (void)h; RMW(); EV("pd- %d", g); SIM(g).pd = 0; }
void gpio_ll_input_enable(gpio_dev_t *h, int g)  { (void)h; RMW(); EV("ie+ %d", g); SIM(g).ie = 1; }
void gpio_ll_input_disable(gpio_dev_t *h, int g) { (void)h; RMW(); EV("ie- %d", g); SIM(g).ie = 0; }
bool gpio_ll_input_is_enabled(gpio_dev_t *h, int g) { (void)h; return SIM(g).ie; }
void gpio_ll_od_disable(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("od- %d", g); }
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
void gpio_ll_func_sel(gpio_dev_t *h, int g, int f) { (void)h; RMW(); EV("func %d %d", g, f); SIM(g).func = f; }
void gpio_ll_intr_disable(gpio_dev_t *h, int g)    { (void)h; RMW(); EV("int- %d", g); SIM(g).intr_ena = 0; }
void gpio_ll_intr_enable_on_core(gpio_dev_t *h, uint32_t c, int g)
{
    (void)h; RMW(); EV("int+ %d c%u", g, c); SIM(g).intr_ena = 1;
}
void gpio_ll_set_intr_type(gpio_dev_t *h, int g, gpio_int_type_t t)
{
    (void)h; RMW(); EV("itype %d %d", g, (int)t); SIM(g).intr_type = (int)t;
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
void gpio_ll_get_intr_status(gpio_dev_t *h, uint32_t c, uint32_t *s)
{
    (void)h; (void)c; *s = 0;
    for (int i = 0; i < 32; i++) if (SIM(i).status) *s |= 1u << i;
}
void gpio_ll_get_intr_status_high(gpio_dev_t *h, uint32_t c, uint32_t *s)
{
    (void)h; (void)c; *s = 0;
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

/* The shipped file, under test. */
#include HAL_GPIO_SRC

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
    free((void *)s_tab);
    s_tab = NULL; s_core = CORE_UNSET; s_edge_mask = 0;
    alloc_calls = free_calls = 0;
    fail_alloc = fail_intr = 0;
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
    int revoke = -1, rom = -1;
    for (int i = 0; i < nev; i++) {
        if (!strncmp(ev[i], "revoke", 6)) revoke = i;
        if (!strncmp(ev[i], "rom_connect", 11)) rom = i;
    }
    CHECK(revoke >= 0 && rom > revoke);
}

static void test_release_sequence_on_a_plain_pad(void)
{
    fresh();
    CHECK_INT(duneos_hal_gpio_release(5, DUNEOS_GPIO_PULL_NONE), 0);
#if defined(FAKE_ESP32)
    static const char *const want[] = {
        "lock", "int- 5", "clr 5", "pu+ 5", "pd- 5", "ie- 5", "oe- 5", "oectl 5 0 0", "func 5 2",
        "func 5 2", "unlock", "revoke 5", "lock", "rom_connect 5 256", "unlock", "lock", "ie+ 5",
        "od- 5", "oe- 5", "oectl 5 0 0", "func 5 2", "pu- 5", "pd- 5", "itype 5 0", "int- 5", "clr 5",
        "func 5 2", "unlock",
    };
#elif defined(FAKE_ESP32S3)
    static const char *const want[] = {
        "lock", "int- 5", "clr 5", "pu+ 5", "pd- 5", "ie- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "rtc+", "r.fn 5 0", "rtc-", "func 5 1", "unlock", "revoke 5", "lock", "rom_connect 5 256",
        "unlock", "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0",
        "func 5 1", "pu- 5", "pd- 5", "itype 5 0", "int- 5", "clr 5", "func 5 1", "unlock",
    };
#else
    static const char *const want[] = {
        "lock", "int- 5", "clr 5", "pu+ 5", "pd- 5", "ie- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "rtc+", "r.fn 5 0", "rtc-", "func 5 1", "unlock", "revoke 5", "lock", "rom_connect 5 256",
        "unlock", "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0",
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
    CHECK(s_tab == NULL);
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
    CHECK_INT(pad[5].intr_type, GPIO_INTR_NEGEDGE);
    CHECK_INT(pad[5].intr_ena, 1);
    CHECK_INT(pad[6].intr_type, GPIO_INTR_LOW_LEVEL);
    CHECK_INT(rmw_unlocked, 0);
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_DISABLE, NULL, NULL), 0);
    CHECK_INT(pad[5].intr_ena, 0);
    CHECK_INT(pad[5].intr_type, GPIO_INTR_DISABLE);
    CHECK(s_tab[5].fn == NULL);
}

static void test_set_intr_sequence_on_a_plain_pad(void)
{
    static int arg = 1;
    fresh();
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_NEGEDGE, handler, &arg), 0);
#if defined(FAKE_ESP32)
    static const char *const want[] = {
        "lock", "unlock", "intr_alloc",
        "lock", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0", "func 5 2", "pu- 5", "pd- 5", "itype 5 2",
        "clr 5", "int+ 5 c1", "func 5 2", "unlock",
        "lock", "int- 5", "clr 5", "clr 5", "int+ 5 c1", "unlock",
    };
#elif defined(FAKE_ESP32S3)
    static const char *const want[] = {
        "lock", "unlock", "intr_alloc",
        "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "pu- 5", "pd- 5", "itype 5 2", "clr 5", "int+ 5 c1", "func 5 1", "unlock",
        "lock", "int- 5", "clr 5", "clr 5", "int+ 5 c1", "unlock",
    };
#else
    static const char *const want[] = {
        "lock", "unlock", "intr_alloc",
        "lock", "rtc+", "r.fn 5 0", "rtc-", "ie+ 5", "od- 5", "oe- 5", "oectl 5 0 0", "func 5 1",
        "pu- 5", "pd- 5", "itype 5 2", "clr 5", "int+ 5 c1", "hys- 5", "func 5 1", "unlock",
        "lock", "int- 5", "clr 5", "clr 5", "int+ 5 c1", "unlock",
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
    gpio_isr(NULL);
    static const char *const edge[] = { "clr 5", "handler 5" };
    expect(edge, 2, "edge ISR");
    nev = 0;
    pad[6].status = 1;
    gpio_isr(NULL);
    static const char *const level[] = { "handler 6", "clr 6" };
    expect(level, 2, "level ISR");
    nev = 0;
    pad[9].status = 1;
    gpio_isr(NULL);
    static const char *const nobody[] = { "clr 9" };
    expect(nobody, 1, "a pad with no handler is still cleared");
}

static void test_a_second_esp_idf_service_is_refused_out_loud(void)
{
    fresh();
    CHECK_INT(__wrap_gpio_install_isr_service(0), ESP_ERR_INVALID_STATE);
    CHECK_INT(fake_klog_errors, 1);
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
    CHECK(s_tab[14].fn == NULL);
}

static void test_a_failed_interrupt_allocation_is_undone_and_reported(void)
{
    fresh();
    fail_alloc = 1;
    errno = 0;
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_POSEDGE, NULL, NULL), -1);
    CHECK_INT(errno, EIO);
    CHECK(s_tab == NULL);
    fail_alloc = 0;
    fail_intr = 1;
    errno = 0;
    CHECK_INT(duneos_hal_gpio_set_intr(5, DUNEOS_GPIO_INTR_POSEDGE, NULL, NULL), -1);
    CHECK_INT(errno, EIO);
    CHECK(s_tab == NULL);
    CHECK_INT(pad[5].intr_ena, 0);
}

int main(void)
{
    test_set_dir_output_on_the_pad_that_must_not_glitch();
    test_the_output_latch_is_not_written_by_set_dir();
    test_set_dir_input_never_drives();
    test_release_never_drives_and_the_pull_is_applied_last();
    test_release_sequence_on_a_plain_pad();
    test_set_pull_touches_only_the_pulls();
    test_arguments_keep_the_old_errno();
    test_disable_before_any_handler_allocates_nothing();
    test_the_service_is_taken_once_on_the_gpio_source();
    test_set_intr_sequence_on_a_plain_pad();
    test_an_edge_is_cleared_before_its_handler_and_a_level_after();
    test_a_second_esp_idf_service_is_refused_out_loud();
    test_wake_arm_masks_before_arming_and_sleep_flag_comes_last();
    test_a_failed_interrupt_allocation_is_undone_and_reported();
    return t_report("test_hal_ll_gpio");
}
