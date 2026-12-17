/*
 * libdune — thread-specific data (POSIX-03).
 *
 * Keys live in the app, not in ESP-IDF's one global list, which the kernel
 * shares for its own bookkeeping: an app can neither read nor delete a kernel
 * key, and its keys cost the kernel heap nothing at launch. A thread's values
 * are released, destructors first, when it ends: pthread_create's start
 * routine and pthread_exit call duneos_key_thread_exit().
 */

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#ifndef DUNEOS_PTHREAD_KEYS_MAX
#define DUNEOS_PTHREAD_KEYS_MAX 16
#endif
#define KEY_DESTRUCTOR_ITERATIONS 4
#define KEY_LOCK_BACKOFF_NS       100000L

/* Slots past the last app key hold libdune's own per-thread state. */
#define SLOT_CANCEL  DUNEOS_PTHREAD_KEYS_MAX
#define SLOT_COUNT   (DUNEOS_PTHREAD_KEYS_MAX + 1)

typedef struct key_value {
    struct key_value *next;
    pthread_t         thread;
    unsigned          slot;
    void             *value;
} key_value_t;

static struct {
    bool  used;
    void (*destructor)(void *);
} s_slots[SLOT_COUNT];

static key_value_t *s_values;
static int          s_lock;

/* Held for a few instructions; the holder can be preempted by a lower
 * priority waiter, so the waiter sleeps instead of spinning. */
static void key_lock(void)
{
    const struct timespec backoff = { .tv_sec = 0, .tv_nsec = KEY_LOCK_BACKOFF_NS };
    while (__atomic_exchange_n(&s_lock, 1, __ATOMIC_ACQUIRE))
        nanosleep(&backoff, NULL);
}

static void key_unlock(void)
{
    __atomic_store_n(&s_lock, 0, __ATOMIC_RELEASE);
}

static bool key_valid(pthread_key_t key)
{
    return key < DUNEOS_PTHREAD_KEYS_MAX && s_slots[key].used;
}

static key_value_t **value_find(pthread_t thread, unsigned slot)
{
    key_value_t **pp = &s_values;
    while (*pp && !((*pp)->thread == thread && (*pp)->slot == slot))
        pp = &(*pp)->next;
    return pp;
}

static void *slot_get(unsigned slot)
{
    pthread_t self = pthread_self();
    key_lock();
    key_value_t *v = *value_find(self, slot);
    void *value = v ? v->value : NULL;
    key_unlock();
    return value;
}

static int slot_set(unsigned slot, const void *value)
{
    pthread_t    self = pthread_self();
    key_value_t *fresh = NULL;
    if (value) fresh = malloc(sizeof(*fresh));

    key_lock();
    key_value_t **pp = value_find(self, slot);
    if (*pp) {
        (*pp)->value = (void *)value;
    } else if (fresh) {
        fresh->next   = NULL;
        fresh->thread = self;
        fresh->slot   = slot;
        fresh->value  = (void *)value;
        *pp   = fresh;
        fresh = NULL;
    } else if (value) {
        key_unlock();
        return ENOMEM;
    }
    key_unlock();
    free(fresh);
    return 0;
}

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
    if (!key) return EINVAL;
    int rc = EAGAIN;
    key_lock();
    for (unsigned i = 0; i < DUNEOS_PTHREAD_KEYS_MAX; i++) {
        if (s_slots[i].used) continue;
        s_slots[i].used       = true;
        s_slots[i].destructor = destructor;
        *key = i;
        rc = 0;
        break;
    }
    key_unlock();
    return rc;
}

int pthread_key_delete(pthread_key_t key)
{
    key_value_t *dead = NULL;
    key_lock();
    if (!key_valid(key)) {
        key_unlock();
        return EINVAL;
    }
    s_slots[key].used       = false;
    s_slots[key].destructor = NULL;
    for (key_value_t **pp = &s_values; *pp;) {
        key_value_t *v = *pp;
        if (v->slot == key) {
            *pp = v->next;
            v->next = dead;
            dead = v;
        } else {
            pp = &v->next;
        }
    }
    key_unlock();
    while (dead) {
        key_value_t *next = dead->next;
        free(dead);
        dead = next;
    }
    return 0;
}

int pthread_setspecific(pthread_key_t key, const void *value)
{
    key_lock();
    bool ok = key_valid(key);
    key_unlock();
    return ok ? slot_set(key, value) : EINVAL;
}

void *pthread_getspecific(pthread_key_t key)
{
    key_lock();
    bool ok = key_valid(key);
    key_unlock();
    return ok ? slot_get(key) : NULL;
}

/* Cancellation is refused (pthread_cancel is ENOSYS), but the state a thread
 * sets is kept and reported. Zero, the unset value, is ENABLE and DEFERRED. */
unsigned duneos_key_cancel_bits(void)
{
    return (unsigned)(uintptr_t)slot_get(SLOT_CANCEL);
}

int duneos_key_cancel_set(unsigned bits)
{
    return slot_set(SLOT_CANCEL, (void *)(uintptr_t)bits);
}

/* Runs the destructors of the calling thread's non-NULL values, as often as
 * POSIX asks, then drops what is left. */
void duneos_key_thread_exit(void)
{
    pthread_t self = pthread_self();
    for (int round = 0; round < KEY_DESTRUCTOR_ITERATIONS; round++) {
        bool ran = false;
        for (unsigned slot = 0; slot < DUNEOS_PTHREAD_KEYS_MAX; slot++) {
            key_lock();
            key_value_t *v = *value_find(self, slot);
            void *value = v ? v->value : NULL;
            void (*destructor)(void *) =
                s_slots[slot].used ? s_slots[slot].destructor : NULL;
            if (value && destructor) v->value = NULL;
            key_unlock();
            if (value && destructor) {
                destructor(value);
                ran = true;
            }
        }
        if (!ran) break;
    }

    key_value_t *dead = NULL;
    key_lock();
    for (key_value_t **pp = &s_values; *pp;) {
        key_value_t *v = *pp;
        if (v->thread == self) {
            *pp = v->next;
            v->next = dead;
            dead = v;
        } else {
            pp = &v->next;
        }
    }
    key_unlock();
    while (dead) {
        key_value_t *next = dead->next;
        free(dead);
        dead = next;
    }
}
