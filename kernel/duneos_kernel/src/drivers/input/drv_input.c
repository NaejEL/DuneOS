/*
 * DuneOS input event infrastructure — /dev/input/event0
 *
 * Generic layer: ring buffer, VFS device, blocking read().
 * Hardware backends (IOMatrix, GPIO buttons, encoder) call drv_input_push_event()
 * from their own source file compiled under CONFIG_DUNEOS_DRV_INPUT_*.
 */

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/input_ioctl.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/supervisor.h"
#include "drv_input_priv.h"
#include "board_config.h"
#include "../../power/screen_power.h"
#include "../led/ledtrig_input.h"

#ifdef CONFIG_DUNEOS_DRV_INPUT_ENCODER
extern void enc_quadrature_init(void);
#endif

#ifdef CONFIG_DUNEOS_DRV_TOUCH
#include "touch_point.h"
#endif

#include "duneos/osal.h"

#include <string.h>
#include <errno.h>

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
#include "enc_decode_trace.h"
#endif

static const char *TAG = "duneos/input";

/* ----- ring buffer -------------------------------------------------------- */

#define INPUT_RING_SIZE  64

static input_event_t     s_ring[INPUT_RING_SIZE];
static volatile int      s_head = 0;
static volatile int      s_tail = 0;
static osal_spinlock_t   s_mux  = OSAL_SPINLOCK_INIT;
static osal_sem_t        s_data_sem;

static const duneos_dev_driver_t s_drv_input;   /* fwd ref for select notify */

#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
static bool is_validate_press(const input_event_t *ev);
#endif

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
static volatile uint32_t s_dropped;

uint32_t drv_input_dropped_events(void)
{
    return s_dropped;
}
#endif

/* Both userspace producers inject time_ms = 0 (btn_gpio.c, kb_iomatrix.c): a
 * daemon has no cheap monotonic clock and the ring is the one place every event
 * passes through. Stamping here is what makes long-press resolvable at all —
 * sdk/input resolves short vs long from the press/release interval, and a
 * constant 0 made that interval permanently 0. An event that already carries a
 * timestamp (enc_quadrature, from the PCNT ISR) keeps its own. Done outside the
 * critical section so no HAL call runs inside it. Callable from task or ISR
 * context. */
void drv_input_push_event(const input_event_t *ev)
{
    input_event_t stamped = *ev;
    if (stamped.time_ms == 0)
        stamped.time_ms = (uint32_t)(duneos_hal_monotonic_us() / 1000);

    /* The screen policy decides under the ring lock so the drop is atomic with
     * the enqueue and ISR-safe; a dropped event never reaches select notify. */
    bool wake = false;
    bool deliver = true;
    bool was_empty = false;
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
    bool trig_kick = false;
    uint32_t trig_now = (uint32_t)(duneos_hal_monotonic_us() / 1000);
    bool trig_press = is_validate_press(&stamped);
#endif

    osal_critical_enter_safe(&s_mux);
    deliver = screen_power_decide(&stamped, &wake);
#ifdef CONFIG_DUNEOS_DRV_TOUCH
    if (deliver && touch_coalesce(s_ring, INPUT_RING_SIZE, s_head, s_tail, &stamped)) {
        osal_critical_exit_safe(&s_mux);
        return;
    }
#endif
    if (deliver) {
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
        trig_kick = ledtrig_input_event(&stamped, trig_now, trig_press);
#endif
        was_empty = (s_head == s_tail);
        int next = (s_head + 1) % INPUT_RING_SIZE;
        if (next != s_tail) {
            s_ring[s_head] = stamped;
            s_head = next;
        }
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
        if (next == s_tail) s_dropped++;
#endif
    }
    osal_critical_exit_safe(&s_mux);

    /* The encoder pushes from the PCNT ISR (ENC-02); the task-context APIs
     * are not legal there. Daemon tasks (btn_gpio, kb_iomatrix) keep the
     * task path. */
    if (osal_in_isr()) {
        bool woken = false;
        int sel_woken = 0;
        if (deliver && was_empty)
            osal_sem_give_from_isr(s_data_sem, &woken);
        if (deliver)
            duneos_dev_select_notify_isr(&s_drv_input, &sel_woken);
        /* The ISR cannot start the renderer's timer: the power task does, once woken. */
        bool pwr_wake = wake;
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
        pwr_wake = pwr_wake || trig_kick;
#endif
        bool pwr_woken = pwr_wake && screen_power_kick(true);
        if (woken || sel_woken || pwr_woken)
            osal_yield_from_isr(true);
        return;
    }

#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
    if (trig_kick)
        ledtrig_input_kick();
#endif
    if (wake)
        screen_power_kick(false);
    if (!deliver)
        return;

    if (was_empty)
        osal_sem_give(s_data_sem);

    duneos_dev_select_notify(&s_drv_input);
}

void drv_input_state_lock(void)
{
    osal_critical_enter(&s_mux);
}

void drv_input_state_unlock(void)
{
    osal_critical_exit(&s_mux);
}

static bool input_readable(duneos_devfd_t *fd)
{
    (void)fd;
    return s_head != s_tail;
}

/* ----- VFS callbacks ------------------------------------------------------ */

static ssize_t input_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd;
    size_t n = len / sizeof(input_event_t);
    if (n == 0) { errno = EINVAL; return -1; }

    /* Inside a kernel section: a reader that lost the race for the event waits
     * here, so the wait is sliced and ends at a stop request. */
    while (osal_sem_take(s_data_sem, 100) != 0) {
        if (duneos_supervisor_stop_pending() || duneos_supervisor_stop_overdue()) { errno = EINTR; return -1; }
    }

    size_t count = 0;
    input_event_t *out = (input_event_t *)buf;

    osal_critical_enter(&s_mux);
    while (count < n && s_head != s_tail) {
        out[count++] = s_ring[s_tail];
        s_tail = (s_tail + 1) % INPUT_RING_SIZE;
    }
    bool more = (s_head != s_tail);
    osal_critical_exit(&s_mux);

    /* push_event only gives the semaphore on an empty→non-empty transition.
     * A reader that drains fewer events than are queued (e.g. one event per
     * read(), the common case) would otherwise leave the rest stranded with
     * the semaphore at 0 — a lost wakeup that hangs the next read until a new
     * empty→non-empty edge. Re-signal so leftover events stay readable. */
    if (more) osal_sem_give(s_data_sem);

    return (ssize_t)(count * sizeof(input_event_t));
}

/* ----- input topology ----------------------------------------------------- */
/* Generated by tools/duneos-bspgen.py into board_config.h. `static const` is a
 * requirement, not a style: the kernel heap runs 50-80 KiB free on the
 * CardPuter and a map the ioctl allocates is a map the ioctl can fail to
 * serve. A board with CONFIG_DUNEOS_DRV_INPUT but no declared source still
 * compiles and answers with the empty map. */

#ifndef DUNEOS_INPUT_HAS_KEYBOARD
#define DUNEOS_INPUT_HAS_KEYBOARD 0
#endif
#ifndef DUNEOS_INPUT_HAS_TOUCH
#define DUNEOS_INPUT_HAS_TOUCH 0
#endif
#ifndef DUNEOS_INPUT_N_KEYS
#define DUNEOS_INPUT_N_KEYS 0
#endif
#ifndef DUNEOS_INPUT_N_AXES
#define DUNEOS_INPUT_N_AXES 0
#endif

static const input_topology_t s_topology = {
    .version   = INPUT_TOPOLOGY_VERSION,
    .flags     = (DUNEOS_INPUT_HAS_KEYBOARD ? INPUT_TOPO_KEYBOARD : 0) |
                 (DUNEOS_INPUT_HAS_TOUCH ? INPUT_TOPO_TOUCH : 0),
    .n_keys    = DUNEOS_INPUT_N_KEYS,
    .n_axes    = DUNEOS_INPUT_N_AXES,
    .batch_max = INPUT_INTENT_BATCH_MAX,
#ifdef DUNEOS_INPUT_KEYS_INIT
    .keys      = DUNEOS_INPUT_KEYS_INIT,
#endif
#ifdef DUNEOS_INPUT_AXES_INIT
    .axes      = DUNEOS_INPUT_AXES_INIT,
#endif
};

#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
/* The knob's press is whichever button the board maps to VALIDATE. */
static bool is_validate_press(const input_event_t *ev)
{
    if (ev->type != INPUT_EV_KEY || ev->value != INPUT_VAL_PRESS) return false;
    for (unsigned i = 0; i < s_topology.n_keys; i++)
        if (s_topology.keys[i].code == ev->code && s_topology.keys[i].intent == INPUT_INTENT_VALIDATE)
            return true;
    return false;
}
#endif

_Static_assert(DUNEOS_INPUT_N_KEYS <= INPUT_MAP_MAX_KEYS,
               "board declares more buttons than input_topology_t carries");
_Static_assert(DUNEOS_INPUT_N_AXES <= INPUT_MAP_MAX_AXES,
               "board declares more axes than input_topology_t carries");

/* ----- ioctl: userspace event injection + topology query ----------------- */
/* Polling-based input sources (keyboard matrix scanners, GPIO buttons) live in
 * userspace daemons since 24-debt #5. They open /dev/input/event0 and call
 * ioctl(INPUT_INJECT_EVENT, &ev) to feed the same ring buffer. Encoder stays
 * kernel-side (ISR path) and calls drv_input_push_event() directly. */
static int input_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    switch (cmd) {
    case INPUT_INJECT_EVENT: {
        if (!arg) { errno = EINVAL; return -1; }
        drv_input_push_event((const input_event_t *)arg);
        return 0;
    }
    case INPUT_GET_TOPOLOGY: {
        if (!arg) { errno = EINVAL; return -1; }
        *(input_topology_t *)arg = s_topology;
        return 0;
    }
    case INPUT_GET_SCREEN_OFF_S: {
        if (!arg) { errno = EINVAL; return -1; }
        if (screen_power_get_timeout((uint32_t *)arg) != 0) { errno = ENOTTY; return -1; }
        return 0;
    }
    case INPUT_SET_SCREEN_OFF_S: {
        if (!arg) { errno = EINVAL; return -1; }
        int rc = screen_power_set_timeout(*(const uint32_t *)arg);
        if (rc != 0) { errno = (rc == -EINVAL) ? EINVAL : ENOTTY; return -1; }
        return 0;
    }
    default:
        errno = ENOTTY;
        return -1;
    }
}

/* ----- driver init -------------------------------------------------------- */

static int input_init(void)
{
    s_data_sem = osal_sem_create_binary();
    if (!s_data_sem) return -1;
#ifdef CONFIG_DUNEOS_DRV_INPUT_ENCODER
    enc_quadrature_init();
#endif
    screen_power_init();
    klog_i(TAG, "/dev/input/event0 ready");
    return 0;
}

static const duneos_dev_driver_t s_drv_input = {
    .name     = "input/event0",
    .init     = input_init,
    .read     = input_read,
    .ioctl    = input_ioctl,
    .readable = input_readable,
};

void drv_input_register(void)
{
    duneos_dev_register(&s_drv_input);
}

DUNEOS_DRIVER_REGISTER(5, drv_input_register);
