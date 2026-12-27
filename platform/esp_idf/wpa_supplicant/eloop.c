/*
 * hostap's event loop (utils/eloop.h) for the supplicant: timeouts only, one DuneOS timer for the earliest, and the
 * handlers run in the WiFi task, where the rest of the supplicant runs. The calls no file of this component makes
 * (sockets, signals, a blocking or an adjusted timeout) are not there; a missing one is a link error.
 */
#include "utils/includes.h"
#include "utils/common.h"
#include "utils/list.h"
#include "utils/eloop.h"
#include "esp_wifi_driver.h"

#include "duneos/hal_time.h"
#include "duneos/osal.h"

#define US_PER_S        1000000u
#define DESTROY_POLL_MS 10u

struct eloop_timeout {
    struct dl_list        list;
    uint64_t              due_us;  /* monotonic: hostap's os_get_reltime is the wall clock here, which NTP steps */
    void                 *eloop_data, *user_data;
    eloop_timeout_handler handler;
};

static struct {
    osal_spinlock_t lock;     /* running, busy, and the installation of mutex */
    osal_mutex_t    mutex;    /* the list and the timer; made once, never freed */
    osal_utimer_t   timer;
    struct dl_list  timeouts; /* earliest first */
    bool            running;
    unsigned        busy;     /* eloop_run calls in progress, or a destroy */
} s = { .lock = OSAL_SPINLOCK_INIT };

static bool running(unsigned come_in)
{
    osal_critical_enter(&s.lock);
    bool ok = s.running;
    if (ok) s.busy += come_in;
    osal_critical_exit(&s.lock);
    return ok;
}

static bool enter(void)
{
    return running(1);
}

static void leave(void)
{
    osal_critical_enter(&s.lock);
    s.busy--;
    osal_critical_exit(&s.lock);
}

/* With the mutex held. */
static void arm(void)
{
    (void)osal_utimer_stop(s.timer);
    if (dl_list_empty(&s.timeouts)) return;
    struct eloop_timeout *first = dl_list_first(&s.timeouts, struct eloop_timeout, list);
    uint64_t now = duneos_hal_monotonic_us();
    (void)osal_utimer_start_once(s.timer, first->due_us > now ? first->due_us - now : 0);
}

void eloop_run(void)
{
    if (!enter()) return;
    for (;;) {
        struct eloop_timeout *t = NULL;
        osal_mutex_lock(s.mutex);
        if (running(0) && !dl_list_empty(&s.timeouts)) {
            t = dl_list_first(&s.timeouts, struct eloop_timeout, list);
            if (duneos_hal_monotonic_us() >= t->due_us) {
                dl_list_del(&t->list);
            } else {
                t = NULL;
                arm();
            }
        }
        osal_mutex_unlock(s.mutex);
        if (!t) break;
        t->handler(t->eloop_data, t->user_data);
        os_free(t);
    }
    leave();
}

static int run_in_wifi_task(void *arg)
{
    (void)arg;
    eloop_run();
    return 0;
}

static void expired(void *arg)
{
    (void)arg;
    wifi_ipc_config_t call = { .fn = run_in_wifi_task };
    esp_wifi_ipc_internal(&call, false);
}

int eloop_init(void)
{
    if (!s.mutex) {
        osal_mutex_t m = osal_mutex_create();
        if (!m) return -1;
        osal_critical_enter(&s.lock);
        bool ours = !s.mutex;
        if (ours) s.mutex = m;
        osal_critical_exit(&s.lock);
        if (!ours) osal_mutex_destroy(m);
    }
    int ret = 0;
    osal_mutex_lock(s.mutex);
    if (!running(0)) {
        osal_critical_enter(&s.lock);
        bool free = s.busy == 0;  /* or a destroy is still waiting for the last handler */
        osal_critical_exit(&s.lock);
        if (free) s.timer = osal_utimer_create("eloop", expired, NULL);
        if (free && s.timer) {
            dl_list_init(&s.timeouts);
            osal_critical_enter(&s.lock);
            s.running = true;
            osal_critical_exit(&s.lock);
        } else {
            ret = -1;
        }
    }
    osal_mutex_unlock(s.mutex);
    return ret;
}

int eloop_register_timeout(unsigned int secs, unsigned int usecs, eloop_timeout_handler handler, void *eloop_data,
                           void *user_data)
{
    struct eloop_timeout *t = os_zalloc(sizeof(*t)), *at;
    if (!t) return -1;
    t->due_us = duneos_hal_monotonic_us() + (uint64_t)secs * US_PER_S + usecs;
    t->handler = handler;
    t->eloop_data = eloop_data;
    t->user_data = user_data;

    if (!enter()) {
        os_free(t);
        return -1;
    }
    osal_mutex_lock(s.mutex);
    struct dl_list *after = s.timeouts.prev;
    dl_list_for_each(at, &s.timeouts, struct eloop_timeout, list) {
        if (t->due_us < at->due_us) {
            after = at->list.prev;
            break;
        }
    }
    dl_list_add(after, &t->list);
    if (dl_list_first(&s.timeouts, struct eloop_timeout, list) == t) arm();
    osal_mutex_unlock(s.mutex);
    leave();
    return 0;
}

static bool matches(const struct eloop_timeout *t, eloop_timeout_handler handler, void *eloop_data, void *user_data)
{
    return t->handler == handler && (eloop_data == ELOOP_ALL_CTX || t->eloop_data == eloop_data) &&
           (user_data == ELOOP_ALL_CTX || t->user_data == user_data);
}

int eloop_cancel_timeout(eloop_timeout_handler handler, void *eloop_data, void *user_data)
{
    struct eloop_timeout *t, *next;
    int removed = 0;
    if (!enter()) return 0;
    osal_mutex_lock(s.mutex);
    dl_list_for_each_safe(t, next, &s.timeouts, struct eloop_timeout, list) {
        if (!matches(t, handler, eloop_data, user_data)) continue;
        dl_list_del(&t->list);
        os_free(t);
        removed++;
    }
    if (removed) arm();
    osal_mutex_unlock(s.mutex);
    leave();
    return removed;
}

int eloop_is_timeout_registered(eloop_timeout_handler handler, void *eloop_data, void *user_data)
{
    struct eloop_timeout *t;
    int found = 0;
    if (!enter()) return 0;
    osal_mutex_lock(s.mutex);
    dl_list_for_each(t, &s.timeouts, struct eloop_timeout, list) {
        if (matches(t, handler, eloop_data, user_data)) {
            found = 1;
            break;
        }
    }
    osal_mutex_unlock(s.mutex);
    leave();
    return found;
}

/* Not from a handler: it waits for the one that runs. */
void eloop_destroy(void)
{
    struct eloop_timeout *t, *next;
    osal_critical_enter(&s.lock);
    bool was = s.running;
    s.running = false;
    if (was) s.busy++;
    osal_critical_exit(&s.lock);
    if (!was) return;

    for (;;) {
        osal_critical_enter(&s.lock);
        bool alone = s.busy == 1;
        osal_critical_exit(&s.lock);
        if (alone) break;
        osal_delay_ms(DESTROY_POLL_MS);
    }
    /* Nobody else comes in now, so without the mutex: the timer's callback may be running, and is waited for here. */
    osal_utimer_destroy(s.timer);
    s.timer = NULL;
    dl_list_for_each_safe(t, next, &s.timeouts, struct eloop_timeout, list) {
        dl_list_del(&t->list);
        os_free(t);
    }
    leave();
}
