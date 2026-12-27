#pragma once
/*
 * A companion with Espressif's firmware 2.3.2, as much of it as DuneOS talks to: the registers and the
 * data window of its SDIO side, its counters, and behind them the answers of its WiFi (c6_sim_wifi.h).
 * Every rule here was read in its sources, commit ddf88781 of esp-hosted-mcu; the names in the comments
 * are theirs. A test breaks it on purpose through `fault`.
 */
#include "hosted_frame.h"
#include "hosted_link.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SIM_BUFFERS   20u           /* CONFIG_ESP_SDIO_RX_Q_SIZE */
#define SIM_FIFO      (1u << 20)

typedef struct {
    pthread_mutex_t m;
    pthread_cond_t  wake;
    /* registers */
    uint32_t loaded, length, raised;
    uint32_t others;                        /* raw interrupts nobody enabled: up with every frame */
    uint16_t seq;
    bool     open;                          /* ESP_OPEN_DATA_PATH */
    bool     alive;                         /* a card that answers */
    /* what it has sent and the host has not read: a stream, H_ESP_SDIO_STREAMING_MODE */
    uint8_t *fifo;
    size_t   head, tail;
    uint32_t in_read;                       /* bytes of the read under way the host has not taken */
    /* what the host has sent: given to `on_frame` in the host's own call */
    void   (*on_frame)(const hosted_frame_t *f);
    void   (*on_open)(void);
    unsigned busy;                          /* receive buffers not given back yet */
    unsigned written, resets;
    struct {
        bool     mute;                      /* raises no interrupt line: only the counters tell */
        int      fail_reads, fail_writes;   /* the next data transfers fail (their data lost or not taken) */
        int      fail_regs;
        bool     garble;                    /* the next read brings something else */
        bool     hoard;                     /* gives no receive buffer back */
        uint32_t stuck;                     /* interrupts that no acknowledgement takes down */
    } fault;
} c6_sim_t;

static c6_sim_t c6;

static void c6_lock(void)   { pthread_mutex_lock(&c6.m); }
static void c6_unlock(void) { pthread_mutex_unlock(&c6.m); }

/* Power on or reset: counters and data path start again. */
static void c6_reset(void)
{
    static bool made;
    if (!made) {
        made = true;
        pthread_condattr_t a;
        pthread_condattr_init(&a);
        pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
        pthread_cond_init(&c6.wake, &a);
        pthread_mutexattr_t r;
        pthread_mutexattr_init(&r);
        pthread_mutexattr_settype(&r, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&c6.m, &r);
        c6.fifo = malloc(SIM_FIFO);
    }
    c6_lock();
    c6.loaded = SIM_BUFFERS;
    c6.length = 0;
    c6.raised = c6.others = 0;
    c6.seq = 0;
    c6.open = false;
    c6.alive = true;
    c6.head = c6.tail = 0;
    c6.in_read = 0;
    c6.busy = 0;
    c6.resets++;
    c6_unlock();
}

static void c6_raise(uint32_t bits)
{
    c6_lock();
    c6.raised |= bits;
    if (!c6.fault.mute) pthread_cond_broadcast(&c6.wake);
    c6_unlock();
}

#define C6_NEW_PACKET (1u << 23)
#define C6_STOP       (1u << 7)
#define C6_GO         (1u << 6)

/* sdio_write(): one frame into the stream. */
static void c6_send(uint8_t ifc, uint8_t flags, uint8_t kind, const void *data, size_t n)
{
    uint8_t        head[HOSTED_HEAD];
    hosted_frame_t f = { .ifc = ifc, .flags = flags, .kind = kind, .len = (uint16_t)n };
    hosted_frame_head(head, &f);
    c6_lock();
    head[8] = (uint8_t)c6.seq;
    head[9] = (uint8_t)(c6.seq++ >> 8);
    c6.others |= 0x004cf000u;
    for (size_t i = 0; i < HOSTED_HEAD + n; i++)
        c6.fifo[c6.tail++ % SIM_FIFO] = i < HOSTED_HEAD ? head[i] : ((const uint8_t *)data)[i - HOSTED_HEAD];
    c6.length = (c6.length + HOSTED_HEAD + (uint32_t)n) & 0xfffff;
    c6_raise(C6_NEW_PACKET);
    c6_unlock();
}

/* generate_startup_event() of a C6, 2.3.2 */
static uint8_t c6_major = 2;
static void __attribute__((unused)) c6_hello(void)
{
    const uint8_t hello[] = { 0x22, 21, 0x12, 1, 13, 0x11, 1, 0x0d, 0x13, 1, 0, 0x15, 1, 20,
                                     0x14, 1, 20, 0x17, 4, 2, 3, c6_major, 0 };
    c6_send(HOSTED_IF_PRIVATE, 0, HOSTED_KIND_EVENT, hello, sizeof hello);
}

static void c6_give_back(unsigned n)
{
    c6_lock();
    if (n > c6.busy) n = c6.busy;
    c6.busy -= n;
    c6.loaded = (c6.loaded + n) & 0xfff;
    c6_unlock();
}

/* ---- the host's side of the bus --------------------------------------------------- */

static void le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }

static int c6_reg_read(void *ctx, uint32_t reg, void *buf, size_t n)
{
    (void)ctx;
    uint8_t all[0x100] = { 0 };
    c6_lock();
    bool ok = c6.alive && reg + n <= sizeof all && c6.fault.fail_regs == 0;
    if (c6.fault.fail_regs) c6.fault.fail_regs--;
    le32(all + 0x44, c6.loaded << 16);
    le32(all + 0x50, c6.raised | c6.others | c6.fault.stuck);
    le32(all + 0x58, c6.raised);
    le32(all + 0x60, c6.length | c6.length << 20);  /* the bits above the length mean nothing */
    if (ok) memcpy(buf, all + reg, n);
    c6_unlock();
    return ok ? 0 : -EIO;
}

static int c6_reg_write(void *ctx, uint32_t reg, const void *buf, size_t n)
{
    (void)ctx;
    const uint8_t *b = buf;
    bool           opened = false;
    c6_lock();
    bool ok = c6.alive && c6.fault.fail_regs == 0;
    if (c6.fault.fail_regs) c6.fault.fail_regs--;
    if (ok && reg == 0xd4 && n == 4) {
        uint32_t clear = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
        c6.raised &= ~clear;
        c6.others &= ~clear;
    } else if (ok && reg == 0x8c && n == 1) {
        if (b[0] & 1) opened = c6.open = true;
        if (b[0] & 2) c6.open = false;
    }
    c6_unlock();
    if (opened && c6.on_open) c6.on_open();
    return ok ? 0 : -EIO;
}

#define DATA_WINDOW_END 0x1f800u

static int c6_data_read(void *ctx, uint32_t addr, void *buf, size_t n)
{
    (void)ctx;
    int      rc = 0;
    uint8_t *out = buf;
    c6_lock();
    uint32_t left = DATA_WINDOW_END - addr;
    /* one read may take several transfers, each where the last one ended */
    if (!c6.alive || n > left || c6.tail - c6.head < left || (c6.in_read && left != c6.in_read)) {
        rc = -EIO;
    } else {
        for (size_t i = 0; i < n; i++) out[i] = c6.fifo[(c6.head + i) % SIM_FIFO];
        c6.head += n;
        c6.in_read = left - (uint32_t)n;
        if (c6.fault.fail_reads) {
            c6.fault.fail_reads--;
            c6.head += c6.in_read;
            c6.in_read = 0;
            rc = -EIO;
        }
        if (c6.fault.garble) {
            c6.fault.garble = false;
            memset(out, 0xee, n);
        }
    }
    c6_unlock();
    return rc;
}

static int c6_data_write(void *ctx, uint32_t addr, const void *buf, size_t n)
{
    (void)ctx;
    static uint8_t copy[HOSTED_FRAME_MAX];
    hosted_frame_t f;
    c6_lock();
    unsigned need = (unsigned)((n + HOSTED_FRAME_MAX - 1) / HOSTED_FRAME_MAX);
    if (!c6.alive || c6.fault.fail_writes || addr + n != DATA_WINDOW_END || n > sizeof copy ||
        c6.busy + need > SIM_BUFFERS) {
        if (c6.fault.fail_writes) c6.fault.fail_writes--;
        c6_unlock();
        return -EIO;
    }
    memcpy(copy, buf, n);
    c6.busy += need;
    c6.written++;
    const uint8_t *p = copy;
    size_t         left = n;
    int            got = hosted_frame_next(&p, &left, &f);
    if (got == 1 && c6.on_frame) c6.on_frame(&f);
    if (!c6.fault.hoard) c6_give_back(need);
    c6_unlock();
    return got == 1 && left == 0 ? 0 : -EPROTO;
}

/* 1 when the line is up within `ms`. */
static int __attribute__((unused)) c6_wait(void *ctx, uint32_t ms)
{
    (void)ctx;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_nsec += (long)(ms % 1000) * 1000000;
    t.tv_sec  += ms / 1000 + t.tv_nsec / 1000000000;
    t.tv_nsec %= 1000000000;
    c6_lock();
    int rc = 0;
    while (!(c6.raised && !c6.fault.mute) && rc == 0) rc = pthread_cond_timedwait(&c6.wake, &c6.m, &t);
    int up = c6.raised && !c6.fault.mute;
    c6_unlock();
    return up;
}

static const hosted_bus_t c6_bus __attribute__((unused)) = {
    .reg_read = c6_reg_read, .reg_write = c6_reg_write, .data_read = c6_data_read, .data_write = c6_data_write,
};
