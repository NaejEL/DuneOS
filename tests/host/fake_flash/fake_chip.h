#pragma once

/* arch/xtensa_esp32s3/hal/ll_flash.h for the host: the simulated chip of nor_sim.h, a stop that is
 * checked, a memory that cannot be reached during it, and caches that keep what they read until
 * they are told to forget it. */

#include <errno.h>
#include <pthread.h>

static void fake_touch(const void *p, size_t n);
#define SIM_TOUCH(p, n) fake_touch(p, n)
#include "nor_sim.h"

#define LL_FLASH_IRAM     __attribute__((noinline))
#define LL_FLASH_TABLE_AT 0x8000u

typedef int esp_err_t;
typedef struct esp_flash_s esp_flash_t;
#define ESP_OK                0
#define ESP_ERR_INVALID_ARG   0x102
#define ESP_ERR_NOT_ALLOWED   0x10D
#define ESP_FAIL              (-1)

extern nor_sim_t fake_sim;
extern uint8_t  *fake_cache;                /* SIM_BYTES */
extern unsigned  fake_stopped, fake_stops, fake_faults, fake_restarts;
extern uint64_t  fake_stop_us, fake_longest_us;
extern pthread_mutex_t fake_lock;           /* the stop is the lock, as on the chip */
extern pthread_t fake_owner;
extern const uint8_t *fake_far;             /* memory the stopped flash cannot be left from */
extern size_t    fake_far_n;
extern int       fake_map_rc;

/* A command from anybody but the one who stopped the flash is a fault. */
static nor_sim_t *sim_of(void *bus)
{
    (void)bus;
    if (!fake_stopped || !pthread_equal(fake_owner, pthread_self())) __atomic_add_fetch(&fake_faults, 1, __ATOMIC_SEQ_CST);
    return &fake_sim;
}

static inline void ll_flash_stop(void)
{
    pthread_mutex_lock(&fake_lock);
    fake_owner = pthread_self();
    if (fake_stopped++) fake_faults++;
    fake_stops++;
    fake_stop_us = fake_sim.waited_us;
}

static inline void ll_flash_start(void)
{
    if (fake_stopped-- != 1) fake_faults++;
    /* From here on the code is fetched from the chip again. */
    if (fake_sim.stuck || fake_sim.busy_us) fake_faults++;
    uint64_t t = fake_sim.waited_us - fake_stop_us;
    if (t > fake_longest_us) fake_longest_us = t;
    pthread_mutex_unlock(&fake_lock);
}

/* After a power cut in the middle of one. */
static inline void ll_flash_unstop(void)
{
    if (fake_stopped) pthread_mutex_unlock(&fake_lock);
    fake_stopped = 0;
}

typedef struct { int none; } ll_flash_saved_t;
static inline void ll_flash_save(ll_flash_saved_t *s) { s->none = 0; }
static inline void ll_flash_restore(const ll_flash_saved_t *s) { (void)s; }

static inline void ll_flash_set_clock(void) { }

static inline void ll_flash_lost(void)
{
    fake_restarts++;
    longjmp(fake_sim.power, 2);
}

static inline bool ll_flash_ram(const void *p, size_t n)
{
    const uint8_t *b = p;
    return !fake_far || b + n <= fake_far || b >= fake_far + fake_far_n;
}

static void fake_touch(const void *p, size_t n)
{
    if (p && !ll_flash_ram(p, n)) __atomic_add_fetch(&fake_faults, 1, __ATOMIC_SEQ_CST);
}

static inline void ll_flash_md5(const void *p, size_t n, uint8_t out[16])
{
    memset(out, 0x5A, 16);
    for (size_t i = 0; i < n; i++) out[i % 16] = (uint8_t)(out[i % 16] * 31 + ((const uint8_t *)p)[i]);
}

#ifdef FAKE_ROOM
/* The ESP32: FAKE_ROOM bytes of window at most, everything forgotten at once, commands for the rest. */
#define LL_FLASH_PART 1

extern unsigned fake_flushes;
extern const uint8_t *fake_window;
extern uint32_t fake_window_n;

static inline int ll_flash_map_part(uint32_t at, uint32_t n, const uint8_t **out, uint32_t *shown)
{
    const uint32_t room = FAKE_ROOM;
    if (room == 0) return -ENOSPC;
    *shown = n > room ? room : n;
    memcpy(fake_cache + at, fake_sim.mem + at, *shown);
    fake_window = fake_cache + at, fake_window_n = *shown;
    *out = fake_window;
    return 0;
}

static inline void ll_flash_forget(const uint8_t *p, uint32_t n)
{
    if (p < fake_window || p + n > fake_window + fake_window_n) fake_faults++;
    fake_flushes++;
    ll_flash_stop();
    memcpy(fake_cache + (fake_window - fake_cache), fake_sim.mem + (fake_window - fake_cache), fake_window_n);
    ll_flash_start();
}

extern bool     fake_quad_off;         /* reads on 4 lines answer, but not with the contents */
extern uint32_t fake_read_lines;       /* of the last one */
static uint32_t ll_flash_lines = 1;
static inline uint32_t ll_flash_lines_of_the_caches(void) { return 4; }

static inline int ll_flash_command_read(uint32_t at, uint8_t *out, uint32_t n)
{
    ll_flash_stop();
    bool ok = true;
    fake_read_lines = ll_flash_lines;
    for (uint32_t c; ok && n; at += c, out += c, n -= c) {
        c = n < NOR_BUS_MAX ? n : NOR_BUS_MAX;
        const duneos_nor_cmd_t cmd = { .op = 0x0B, .addr_bytes = 3, .addr = at, .rx = out, .n = c, .dummy = 8 };
        ok = nor_bus_run(NULL, &cmd);
        for (uint32_t i = 0; fake_quad_off && ll_flash_lines == 4 && i < c; i++) out[i] |= 0xCC;
    }
    ll_flash_start();
    return ok ? 0 : -EIO;
}
#else
static inline int ll_flash_map(uint32_t at, uint32_t n, const uint8_t **out)
{
    if (fake_map_rc) return fake_map_rc;
    memcpy(fake_cache + at, fake_sim.mem + at, n);
    *out = fake_cache + at;
    return 0;
}

static inline void ll_flash_forget(const uint8_t *p, uint32_t n)
{
    uintptr_t from = (uintptr_t)(p - fake_cache) & ~31u, to = ((uintptr_t)(p - fake_cache) + n + 31u) & ~31u;
    memcpy(fake_cache + from, fake_sim.mem + from, to - from);
}
#endif
