#include "pinmux.h"
#include "board_config.h"

#ifdef DUNEOS_SHARED_COUNT

#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include <errno.h>
#include <stddef.h>

typedef struct {
    const char   *name;
    const char   *members;       /* the nodes that share it, for a reader of the table */
    uint8_t       idle_pull;
    uint8_t       npins;
    const int8_t *pins;
} pinmux_group_t;

_Static_assert(DUNEOS_SHARED_COUNT <= 32, "a logic observer holds one bit per group");

static const pinmux_group_t k_groups[DUNEOS_SHARED_COUNT] = { DUNEOS_SHARED_LIST };

/* Calls in flight on one group at once. A further call waits for a slot rather
 * than run untracked. */
#define PINMUX_CALLS 2

typedef struct {
    const pinmux_fn_t *holder;       /* during hw_init, the function being opened */
    const void        *busy_task;    /* the task running hw_init or hw_deinit */
    const void        *calls[PINMUX_CALLS];   /* the task inside each call in flight */
    uint16_t           opens;
    uint8_t            observers;
    uint8_t            busy : 1;     /* hw_init or hw_deinit is running */
    uint8_t            initing : 1;  /* it is hw_init */
    uint8_t            release_pending : 1;
    uint8_t            draining : 1; /* a reinit waits for the calls in flight to end */
} pinmux_state_t;

_Static_assert(sizeof(void *) != 4 || sizeof(pinmux_state_t) <= 32,
               "pin group state is at most 32 B per group");

static pinmux_state_t  s_state[DUNEOS_SHARED_COUNT];
static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;

static const char *TAG = "pinmux";

/* Only /dev/logic0 observes a group. */
static const char k_observer[] = "logic0";

/* A hw_init reports -1 with errno set, or -errno itself. */
static int init_error(int rc)
{
    if (rc < -1) return rc;
    return -(errno ? errno : EIO);
}

static void refuse(const pinmux_group_t *g, const char *who, const char *holder)
{
    klog_w(TAG, "group %s: %s refused, held by %s", g->name, who, holder);
}

static int ncalls(const pinmux_state_t *st)
{
    int n = 0;
    for (int i = 0; i < PINMUX_CALLS; i++)
        if (st->calls[i]) n++;
    return n;
}

static bool call_remove(pinmux_state_t *st, const void *task)
{
    for (int i = 0; i < PINMUX_CALLS; i++) {
        if (st->calls[i] == task) {
            st->calls[i] = NULL;
            return true;
        }
    }
    return false;
}

/* Under s_lock. */
static void begin_busy(pinmux_state_t *st)
{
    st->busy = 1;
    st->busy_task = osal_task_current();
}

static void release_pins(const pinmux_group_t *g, const int8_t *pins, int n)
{
    const duneos_gpio_pull_t pull =
        g->idle_pull == PINMUX_PULL_UP   ? DUNEOS_GPIO_PULL_UP
      : g->idle_pull == PINMUX_PULL_DOWN ? DUNEOS_GPIO_PULL_DOWN
                                         : DUNEOS_GPIO_PULL_NONE;
    for (int i = 0; i < n; i++) {
        (void)duneos_hal_gpio_release(pins[i], pull);
        /* release leaves the pad recorded as owned; the next function of the group claims it
         * (a UART or an I2C bus routes it) and would log a conflict with nobody. */
        (void)duneos_hal_gpio_revoke(pins[i]);
    }
}

/* Entered with busy set and the lock released; clears the hold last. With a
 * logic observer still on the group the pins keep the observer's pull: the last
 * observer to leave hands them back. A reap runs this for a task that died
 * inside hw_init or here, so every hw_deinit must accept a half-made or already
 * released function. */
static void teardown(const pinmux_fn_t *fn, pinmux_state_t *st)
{
    fn->hw_deinit();
    osal_critical_enter(&s_lock);
    bool observed = st->observers > 0;
    osal_critical_exit(&s_lock);
    if (!observed) release_pins(&k_groups[fn->group], fn->pins, fn->npins);
    osal_critical_enter(&s_lock);
    st->holder = NULL;
    st->initing = 0;
    st->busy_task = NULL;
    st->opens = 0;
    st->release_pending = 0;
    st->draining = 0;
    for (int i = 0; i < PINMUX_CALLS; i++) st->calls[i] = NULL;
    st->busy = 0;
    bool late = observed && st->observers == 0;
    osal_critical_exit(&s_lock);
    if (late) release_pins(&k_groups[fn->group], fn->pins, fn->npins);
}

#define PINMUX_INIT_WAIT_MS 1000
#define PINMUX_RELEASE_WAIT_MS 1000
#define PINMUX_CALL_WAIT_MS 1000
#define PINMUX_POLL_MS 5

int pinmux_open(const pinmux_fn_t *fn)
{
    const pinmux_group_t *g = &k_groups[fn->group];
    pinmux_state_t *st = &s_state[fn->group];
    int released_waited = 0, init_waited = 0;

    for (;;) {
        const char *holder = NULL;
        int wait = 0;

        osal_critical_enter(&s_lock);
        if (st->busy) {
            if ((!st->initing || st->holder == fn) && init_waited < PINMUX_INIT_WAIT_MS)
                wait = 1;
            else
                holder = st->holder ? st->holder->node : fn->node;
        } else if (st->holder == fn) {
            st->opens++;
            st->release_pending = 0;
            osal_critical_exit(&s_lock);
            return 0;
        } else if (st->holder && st->release_pending && ncalls(st) > 0) {
            /* Its calls end when they return or their task is reaped, never on a clock:
             * this only bounds how long the opener waits before it is refused. */
            if (released_waited < PINMUX_RELEASE_WAIT_MS) wait = 2;
            else holder = st->holder->node;
        } else if (st->holder) {
            holder = st->holder->node;
        } else if (st->observers && !fn->observable) {
            holder = k_observer;
        }
        if (!holder && !wait) {
            begin_busy(st);
            st->holder = fn;
            st->initing = 1;
        }
        osal_critical_exit(&s_lock);

        if (wait) {
            osal_delay_ms(PINMUX_POLL_MS);
            if (wait == 1) init_waited += PINMUX_POLL_MS;
            else           released_waited += PINMUX_POLL_MS;
            continue;
        }
        if (holder) {
            refuse(g, fn->node, holder);
            return -EBUSY;
        }
        break;
    }

    errno = 0;
    int rc = fn->hw_init();
    if (rc != 0) rc = init_error(rc);

    osal_critical_enter(&s_lock);
    if (rc == 0) st->opens = 1;
    else         st->holder = NULL;
    st->initing = 0;
    st->busy_task = NULL;
    st->busy = 0;
    osal_critical_exit(&s_lock);
    return rc;
}

void pinmux_close(const pinmux_fn_t *fn)
{
    pinmux_state_t *st = &s_state[fn->group];

    osal_critical_enter(&s_lock);
    if (st->holder != fn || st->opens == 0 || --st->opens > 0) {
        osal_critical_exit(&s_lock);
        return;
    }
    if (ncalls(st) > 0 || st->busy) {
        st->release_pending = 1;
        osal_critical_exit(&s_lock);
        return;
    }
    begin_busy(st);
    osal_critical_exit(&s_lock);
    teardown(fn, st);
}

bool pinmux_enter(const pinmux_fn_t *fn)
{
    pinmux_state_t *st = &s_state[fn->group];
    const void *task = osal_task_current();

    for (int waited = 0;; waited += PINMUX_POLL_MS) {
        osal_critical_enter(&s_lock);
        bool held = st->holder == fn && st->opens > 0;
        if (held && !st->busy) {
            for (int i = 0; i < PINMUX_CALLS; i++) {
                if (!st->calls[i]) {
                    st->calls[i] = task;
                    osal_critical_exit(&s_lock);
                    return true;
                }
            }
        }
        osal_critical_exit(&s_lock);
        if (!held || waited >= PINMUX_CALL_WAIT_MS) return false;
        osal_delay_ms(PINMUX_POLL_MS);
    }
}

void pinmux_leave(const pinmux_fn_t *fn)
{
    pinmux_state_t *st = &s_state[fn->group];
    bool release = false;

    osal_critical_enter(&s_lock);
    if (st->holder == fn && call_remove(st, osal_task_current()) &&
        ncalls(st) == 0 && st->release_pending && st->opens == 0 && !st->busy) {
        st->release_pending = 0;
        begin_busy(st);
        release = true;
    }
    osal_critical_exit(&s_lock);
    if (release) teardown(fn, st);
}

int pinmux_reinit(const pinmux_fn_t *fn)
{
    pinmux_state_t *st = &s_state[fn->group];

    osal_critical_enter(&s_lock);
    bool ok = st->holder == fn && st->opens > 0 && !st->busy;
    if (ok) {
        begin_busy(st);
        st->draining = 1;
    }
    osal_critical_exit(&s_lock);
    if (!ok) return -EBADF;

    /* No new call enters while busy; the HAL is reset only once the calls in
     * flight have returned or been reaped. A reap of this task ends the wait. */
    const void *me = osal_task_current();
    for (;;) {
        osal_critical_enter(&s_lock);
        bool mine = st->draining && st->busy_task == me;
        bool idle = mine && ncalls(st) == 0;
        if (idle) st->draining = 0;
        osal_critical_exit(&s_lock);
        if (!mine) return -EINTR;
        if (idle) break;
        osal_delay_ms(PINMUX_POLL_MS);
    }

    fn->hw_deinit();
    errno = 0;
    int rc = fn->hw_init();
    if (rc != 0) rc = init_error(rc);

    bool release = false;
    osal_critical_enter(&s_lock);
    st->busy_task = NULL;
    st->busy = 0;
    if (st->release_pending && st->opens == 0 && ncalls(st) == 0) {
        st->release_pending = 0;
        begin_busy(st);
        release = true;
    }
    osal_critical_exit(&s_lock);
    if (release) teardown(fn, st);
    return rc;
}

int pinmux_task_reap(const void *task)
{
    int ended = 0;

    if (!task) return 0;
    for (int g = 0; g < DUNEOS_SHARED_COUNT; g++) {
        pinmux_state_t *st = &s_state[g];
        const pinmux_fn_t *fn = NULL;
        int here = 0;

        osal_critical_enter(&s_lock);
        while (call_remove(st, task)) here++;
        bool recheck = here && !st->busy;
        if (st->busy && st->busy_task == task) {
            here++;
            if (st->draining) {
                /* Still waiting on other tasks' calls: the HAL was not touched. */
                st->draining = 0;
                st->busy = 0;
                st->busy_task = NULL;
                recheck = true;
            } else {
                fn = st->holder;
            }
        }
        if (recheck && st->holder && st->release_pending &&
            st->opens == 0 && ncalls(st) == 0) {
            st->release_pending = 0;
            begin_busy(st);
            fn = st->holder;
        }
        osal_critical_exit(&s_lock);
        if (fn) teardown(fn, st);
        ended += here;
    }
    return ended;
}

int pinmux_group_count(void)
{
    return DUNEOS_SHARED_COUNT;
}

int pinmux_group_of_pin(int pin)
{
    for (int g = 0; g < DUNEOS_SHARED_COUNT; g++)
        for (int i = 0; i < k_groups[g].npins; i++)
            if (k_groups[g].pins[i] == pin) return g;
    return -1;
}

int pinmux_observe_begin(int g, const char *who)
{
    pinmux_state_t *st = &s_state[g];
    const char *holder = NULL;

    osal_critical_enter(&s_lock);
    if (st->busy)
        holder = st->holder ? st->holder->node : who;
    else if (st->holder && !st->holder->observable)
        holder = st->holder->node;
    if (!holder) {
        st->observers++;
    }
    osal_critical_exit(&s_lock);
    if (holder) {
        refuse(&k_groups[g], who, holder);
        return -EBUSY;
    }
    return 0;
}

void pinmux_observe_end(int g)
{
    pinmux_state_t *st = &s_state[g];
    bool idle = false;

    osal_critical_enter(&s_lock);
    if (st->observers > 0) st->observers--;
    idle = st->observers == 0 && !st->holder && !st->busy;
    osal_critical_exit(&s_lock);
    if (idle) release_pins(&k_groups[g], k_groups[g].pins, k_groups[g].npins);
}

#else /* no group on this board */

#include <errno.h>

int  pinmux_open(const pinmux_fn_t *fn) { (void)fn; return -ENODEV; }
void pinmux_close(const pinmux_fn_t *fn) { (void)fn; }
bool pinmux_enter(const pinmux_fn_t *fn) { (void)fn; return false; }
void pinmux_leave(const pinmux_fn_t *fn) { (void)fn; }
int  pinmux_reinit(const pinmux_fn_t *fn) { (void)fn; return -ENODEV; }
int  pinmux_task_reap(const void *task) { (void)task; return 0; }
int  pinmux_group_count(void) { return 0; }
int  pinmux_group_of_pin(int pin) { (void)pin; return -1; }
int  pinmux_observe_begin(int g, const char *who) { (void)g; (void)who; return -ENODEV; }
void pinmux_observe_end(int g) { (void)g; }

#endif /* DUNEOS_SHARED_COUNT */
