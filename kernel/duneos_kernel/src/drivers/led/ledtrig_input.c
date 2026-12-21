#include "ledtrig_input.h"

#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT

#include "drv_ledstrip_priv.h"
#include "../input/drv_input_priv.h"
#include "../../power/screen_power.h"
#include "board_config.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/ledring.h"
#include "duneos/osal.h"

#include <errno.h>
#include <stddef.h>
#include <string.h>

#ifndef DUNEOS_LEDRING_STRIP
#error "CONFIG_DUNEOS_LEDTRIG_INPUT without a strip that declares ring: in board.yaml"
#endif

#define RING_ID           DUNEOS_LEDRING_STRIP
#define RING_SIZE         DUNEOS_LEDRING_SIZE

/* A frame every 20 ms at most while something fades; the channel is kept a second
 * past the last frame so a run of turns does not claim and release it each time. */
#define STEP_US    20000u
#define LINGER_US  1000000u

enum { PH_IDLE = 0, PH_ACTIVE, PH_LINGER };

static const char *TAG = "duneos/ledstrip";

static const ledring_geom_t k_geom = {
    DUNEOS_LEDRING_SIZE,
    DUNEOS_LEDRING_OFFSET,
    DUNEOS_LEDRING_CCW,
};

#if !defined(DUNEOS_LEDRING_THEME_COUNT) || !defined(DUNEOS_LEDRING_THEME_PALS)
#error "a ring board's board_config.h carries the theme palette table (tools/duneos-bspgen.py)"
#endif

/* Every system theme's palette, built by dbt at build time with the maths of lib/ledfx and
 * checked against it by tests/host/test_led_ring_policy.c. Flash, not RAM. */
static const uint16_t k_theme_pal[DUNEOS_LEDRING_THEME_COUNT][LEDRING_PAL_WORDS] =
    DUNEOS_LEDRING_THEME_PALS;

_Static_assert(RING_SIZE >= 2 && RING_SIZE <= LEDRING_MAX, "a ring has 2 to LEDRING_MAX pixels");
_Static_assert(sizeof(((duneos_ledstrip_trigger_t *)0)->pal) == sizeof(led_palette16_t),
               "the ioctl palette is a led_palette16_t");

/* Everything below is guarded by drv_input's ring lock: the input hook runs under
 * it, from the PCNT ISR included, and the renderer takes it to read and to decide
 * what happens next. Only the frame itself is sent outside it. */
static ledring_t        s_ring;
static ledring_params_t s_par;
static uint32_t         s_fx_state[LEDRING_FX_STATE_MAX / 4];
static uint32_t         s_frames;
static bool             s_fx_dirty;
static uint8_t          s_phase;
static bool             s_suspended;
static bool             s_lit;
static bool             s_claimed;
static bool             s_fail_logged;
static bool             s_kick_req;
static osal_utimer_t    s_timer;

static uint32_t now_ms(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

bool ledtrig_input_event(const input_event_t *ev, uint32_t now, bool validate_press)
{
    bool turn = ev->type == INPUT_EV_REL && ev->code == REL_WHEEL && ev->value != 0;
    if (!turn && !validate_press) return false;

    bool live = s_par.mode != LEDRING_MODE_NONE && !s_suspended;
    if (turn) {
        if (live) ledring_turn(&s_ring, &k_geom, ev->value, now);
        else      ledring_track(&s_ring, &k_geom, ev->value);
    } else if (live) {
        ledring_press(&s_ring, now);
    }
    if (!live || s_phase == PH_ACTIVE) return false;
    s_phase = PH_ACTIVE;
    s_kick_req = true;
    return true;
}

void ledtrig_input_kick(void)
{
    drv_input_state_lock();
    s_kick_req = false;
    drv_input_state_unlock();
    if (s_timer) osal_utimer_start_once(s_timer, 0);
}

void ledtrig_input_kick_service(void)
{
    drv_input_state_lock();
    bool req = s_kick_req;
    drv_input_state_unlock();
    if (req) ledtrig_input_kick();
}

static bool all_zero(const uint8_t *rgb, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (rgb[i]) return false;
    return true;
}

static bool is_live(void)
{
    return s_par.mode != LEDRING_MODE_NONE && !s_suspended && !screen_power_is_off();
}

static void render_cb(void *arg)
{
    (void)arg;
    uint32_t now = now_ms();
    uint8_t rgb[3u * RING_SIZE];

    drv_input_state_lock();
    bool live = is_live();
    if (!live)
        ledring_clear(&s_ring);
    else
        ledring_expire(&s_ring, &s_par, now);
    if (s_fx_dirty) {
        led_fx_reset((led_fx_id_t)s_par.fx, s_fx_state, RING_SIZE);
        s_fx_dirty = false;
    }
    ledring_t ring = s_ring;
    ledring_params_t par = s_par;
    uint8_t phase = s_phase;
    bool lit = s_lit;
    drv_input_state_unlock();

    if (phase == PH_LINGER && !(live && ledring_active(&ring, &par, now))) {
        drv_input_state_lock();
        bool expired = s_phase == PH_LINGER;
        if (expired) {
            s_phase = PH_IDLE;
            s_claimed = false;
        }
        drv_input_state_unlock();
        if (expired) ledstrip_trig_release(RING_ID);
        return;
    }

    uint32_t render_us = 0;
    if (live) {
        uint64_t r0 = duneos_hal_monotonic_us();
        ledring_render(&ring, &k_geom, &par, now, s_fx_state, rgb);
        render_us = (uint32_t)(duneos_hal_monotonic_us() - r0);
    } else {
        memset(rgb, 0, sizeof(rgb));
    }
    bool black = all_zero(rgb, sizeof(rgb));
    bool sent = false;
    bool failed = false;
    if (!black || lit) {
        int rc = ledstrip_trig_frame(RING_ID, rgb, render_us);
        sent = rc == 0;
        failed = rc != 0;
        if (failed && !s_fail_logged) {
            s_fail_logged = true;
            klog_d(TAG, "ring frame skipped (%d)", rc);
        } else if (sent) {
            s_fail_logged = false;
        }
    }

    drv_input_state_lock();
    if (sent) {
        s_frames++;
        s_lit = !black;
        s_claimed = true;
    } else if (failed) {
        s_lit = false;
        ledring_clear(&s_ring);
    }
    bool again = !failed && is_live() && ledring_active(&s_ring, &s_par, now);
    uint32_t arm_us = 0;
    if (again) {
        s_phase = PH_ACTIVE;
        arm_us = STEP_US;
    } else if (s_claimed) {
        s_phase = PH_LINGER;
        arm_us = LINGER_US;
    } else {
        s_phase = PH_IDLE;
    }
    uint8_t decided = s_phase;
    drv_input_state_unlock();

    if (!arm_us) return;
    osal_utimer_start_once(s_timer, arm_us);

    /* An event that landed between the decision and the arming started the renderer
     * at once, and this arming has just pushed that start back: start it again. */
    drv_input_state_lock();
    bool restart = s_phase != decided;
    drv_input_state_unlock();
    if (restart) osal_utimer_start_once(s_timer, 0);
}

void ledtrig_input_screen_off(void)
{
    bool kick = false;
    drv_input_state_lock();
    ledring_clear(&s_ring);
    if (s_lit && s_phase != PH_ACTIVE) {
        s_phase = PH_ACTIVE;
        kick = true;
    }
    drv_input_state_unlock();
    if (kick) ledtrig_input_kick();
}

void ledtrig_input_set_suspended(bool suspended)
{
    bool kick = false;
    drv_input_state_lock();
    s_suspended = suspended;
    if (suspended) {
        ledring_clear(&s_ring);
        s_lit = false;
        s_claimed = false;
    } else if (s_par.mode == LEDRING_MODE_AMBIENT && s_phase != PH_ACTIVE) {
        /* Ambient has no event of its own to restart it once the writer is gone. */
        s_phase = PH_ACTIVE;
        kick = true;
    }
    drv_input_state_unlock();
    if (kick) ledtrig_input_kick();
}

void ledtrig_input_screen_on(void)
{
    bool kick = false;
    drv_input_state_lock();
    if (s_par.mode == LEDRING_MODE_AMBIENT && s_phase != PH_ACTIVE) {
        s_phase = PH_ACTIVE;
        kick = true;
    }
    drv_input_state_unlock();
    if (kick) ledtrig_input_kick();
}

int ledtrig_input_set(const duneos_ledstrip_trigger_t *t)
{
    ledring_params_t np;
    ledring_params_default(&np);
    np.mode = t->mode;
    np.fx = t->fx;
    np.speed = t->speed;
    np.intensity = t->intensity;
    np.level = t->level;
    int rc = ledring_palette_resolve(&np.pal, t, k_theme_pal, DUNEOS_LEDRING_THEME_COUNT);
    if (rc != 0) return rc;
    rc = ledring_params_check(&np, &k_geom);
    if (rc != 0) return rc;

    bool kick = false;
    drv_input_state_lock();
    s_par = np;
    s_fx_dirty = true;
    /* A new policy restarts the ring from its reference: the head under the board's
     * offset, so an observer can check the geometry in absolute terms. */
    ledring_init(&s_ring, &k_geom);
    if (s_phase != PH_ACTIVE) {
        s_phase = PH_ACTIVE;
        kick = true;
    }
    drv_input_state_unlock();
    if (kick) ledtrig_input_kick();
    return 0;
}

void ledtrig_input_get(duneos_ledstrip_trigger_t *t)
{
    memset(t, 0, sizeof(*t));
    drv_input_state_lock();
    t->mode = s_par.mode;
    t->fx = s_par.fx;
    t->speed = s_par.speed;
    t->intensity = s_par.intensity;
    t->level = s_par.level;
    memcpy(t->pal, &s_par.pal, sizeof(t->pal));
    t->claimed = s_claimed;
    t->frames = s_frames;
    drv_input_state_unlock();
}

void ledtrig_input_init(void)
{
    ledring_params_default(&s_par);
    memcpy(&s_par.pal, k_theme_pal[DUNEOS_LEDRING_THEME_DEFAULT], sizeof(s_par.pal));
    ledring_init(&s_ring, &k_geom);
    s_timer = osal_utimer_create("ledring", render_cb, NULL);
    if (!s_timer) klog_e(TAG, "ring trigger: no timer, the ring stays dark");
}

#endif
