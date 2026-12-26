#include "bare.h"
#include "bare_internal.h"
#include "board_config.h"
#include "rp2350_hal.h"

#if defined(DUNEOS_LEDSTRIP_COUNT) && DUNEOS_LEDSTRIP_COUNT > 0
#define STATUS_WS2812 1
#ifndef DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS
#define DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS 255
#endif
#else
#define STATUS_WS2812 0
#endif

#define SLOW_HALF_US 500000u
#define FAST_HALF_US 100000u

static bare_state_t state = BARE_STATE_OFF;
static int ready;
#if !STATUS_WS2812
static int lit;
static uint64_t next_toggle;
#endif

#if STATUS_WS2812
static void show(bare_state_t s)
{
    unsigned v = DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS;
    uint32_t word = rp2350_ws2812_word(s == BARE_STATE_FAILED ? v : 0, s == BARE_STATE_PASSED ? v : 0,
                                       s == BARE_STATE_RUNNING ? v : 0, DUNEOS_LEDSTRIP0_ORDER);
    (void)rp2350_ws2812_put(word);
}

static int start(void)
{
    return rp2350_ws2812_init(DUNEOS_LEDSTRIP0_PIN, bare_clock_sys_hz());
}
#else
static void show(bare_state_t s)
{
    lit = s == BARE_STATE_RUNNING || s == BARE_STATE_PASSED || s == BARE_STATE_FAILED;
    rp2350_gpio_put(DUNEOS_DISPLAY_BL_PIN, lit);
}

static int start(void)
{
    return rp2350_gpio_init_output(DUNEOS_DISPLAY_BL_PIN, 0);
}
#endif

void bare_status_set(bare_state_t s)
{
    if (!ready) {
        if (start() != 0)
            return;
        ready = 1;
    }
    state = s;
    show(s);
#if !STATUS_WS2812
    next_toggle = rp2350_time_us() + (s == BARE_STATE_FAILED ? FAST_HALF_US : SLOW_HALF_US);
#endif
}

void bare_status_poll(void)
{
#if !STATUS_WS2812
    if (!ready || (state != BARE_STATE_PASSED && state != BARE_STATE_FAILED))
        return;
    uint64_t now = rp2350_time_us();
    if (now < next_toggle)
        return;
    next_toggle = now + (state == BARE_STATE_FAILED ? FAST_HALF_US : SLOW_HALF_US);
    lit = !lit;
    rp2350_gpio_put(DUNEOS_DISPLAY_BL_PIN, lit);
#endif
}
