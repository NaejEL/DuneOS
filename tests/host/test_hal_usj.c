/*
 * The USB Serial/JTAG port (hal_usj.c), the shipped source over a model of the block: a 64-byte
 * FIFO each way, interrupts raised by edges, a host that reads or does not.
 */
#include "duneos/hal_usj.h"
#include "duneos/osal.h"
#include "stubs_usj/hal/usb_serial_jtag_ll.h"
#include "ll_idf.h"

#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdlib.h>

#include "tassert.h"

#define OUT_PKT USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT
#define IN_EMPTY USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY

static struct {
    pthread_mutex_t m;
    uint8_t  rx[64], tx[64];
    int      rx_n, rx_at, tx_n;
    bool     tx_done;          /* handed to the host */
    uint32_t raw, ena;
    void   (*isr)(void *);
    void    *arg;
    bool     host_reads, ate_short;
    bool     no_interrupt;
    int      rom_steals;       /* bytes the ROM puts in the FIFO before the next write */
    char     got[65536];
    size_t   got_n;
} b;

static void lock(void)   { pthread_mutex_lock(&b.m); }
static void unlock(void) { pthread_mutex_unlock(&b.m); }

esp_err_t ll_intr_alloc(int src, int flags, void (*h)(void *), void *arg, intr_handle_t *out)
{
    (void)src; (void)flags;
    if (b.no_interrupt) return ESP_OK + 1;
    b.arg = arg;
    b.isr = h;
    *out = &b;
    return ESP_OK;
}

void usb_serial_jtag_ll_ena_intr_mask(uint32_t m)     { lock(); b.ena |= m; unlock(); }
void usb_serial_jtag_ll_disable_intr_mask(uint32_t m) { lock(); b.ena &= ~m; unlock(); }
void usb_serial_jtag_ll_clr_intsts_mask(uint32_t m)   { lock(); b.raw &= ~m; unlock(); }
uint32_t usb_serial_jtag_ll_get_intsts_mask(void)     { lock(); uint32_t v = b.raw & b.ena; unlock(); return v; }
void usb_serial_jtag_ll_phy_set_defaults(void) {}
void usb_serial_jtag_ll_enable_bus_clock(bool on) { (void)on; }

int usb_serial_jtag_ll_read_rxfifo(uint8_t *buf, uint32_t n)
{
    lock();
    int k = 0;
    while (k < (int)n && b.rx_at < b.rx_n) buf[k++] = b.rx[b.rx_at++];
    unlock();
    return k;
}
int usb_serial_jtag_ll_rxfifo_data_available(void) { lock(); int v = b.rx_at < b.rx_n; unlock(); return v; }
int usb_serial_jtag_ll_txfifo_writable(void) { lock(); int v = !b.tx_done && b.tx_n < 64; unlock(); return v; }

int usb_serial_jtag_ll_write_txfifo(const uint8_t *buf, uint32_t n)
{
    lock();
    int k = 0;
    int room = 64 - b.rom_steals;
    b.rom_steals = 0;
    while (k < (int)n && !b.tx_done && b.tx_n < room) b.tx[b.tx_n++] = buf[k++];
    if (b.tx_n == 64) b.tx_done = true;      /* the hardware hands a full FIFO over by itself */
    unlock();
    return k;
}
void usb_serial_jtag_ll_txfifo_flush(void) { lock(); b.tx_done = true; unlock(); }

/* The interrupt line, and a host that polls the endpoint every millisecond. */
static void *world(void *arg)
{
    (void)arg;
    for (;;) {
        lock();
        if (b.host_reads && b.tx_done) {
            memcpy(b.got + b.got_n, b.tx, (size_t)b.tx_n);
            b.got_n += (size_t)b.tx_n;
            b.ate_short = b.tx_n < 64;
            b.tx_n = 0;
            b.tx_done = false;
            b.raw |= IN_EMPTY;
        }
        bool fire = b.isr && (b.raw & b.ena);
        unlock();
        if (fire) b.isr(b.arg);
        struct timespec ts = { 0, 300000 };
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static bool host_sends(const void *p, int n)
{
    lock();
    bool ok = b.rx_at == b.rx_n;
    if (ok) {
        memcpy(b.rx, p, (size_t)n);
        b.rx_n = n;
        b.rx_at = 0;
        b.raw |= OUT_PKT;
    }
    unlock();
    return ok;
}

static void settle(void) { osal_delay_ms(30); }
static void forget(void) { lock(); b.got_n = 0; unlock(); }

static void test_a_refused_open_keeps_nothing(void)
{
    b.no_interrupt = true;
    CHECK_INT(duneos_hal_usj_open(), -ENOSPC);
    size_t used = mallinfo2().uordblks;
    for (int i = 0; i < 8; i++) CHECK_INT(duneos_hal_usj_open(), -ENOSPC);
    CHECK(mallinfo2().uordblks == used);
    CHECK(!duneos_hal_usj_is_open());
    b.no_interrupt = false;
}

/* The few lines of a start: they wait for a host once, not at every line. */
static void test_a_write_to_a_closed_port(void)
{
    char big[200];
    memset(big, 'z', sizeof big);
    lock(); b.host_reads = false; unlock();
    uint32_t t0 = osal_uptime_ms();
    duneos_hal_usj_write_closed(big, sizeof big);
    uint32_t once = osal_uptime_ms() - t0;
    CHECK(once >= 50 && once < 500);
    t0 = osal_uptime_ms();
    for (int i = 0; i < 20; i++) duneos_hal_usj_write_closed(big, sizeof big);
    CHECK(osal_uptime_ms() - t0 < 50);

    lock(); b.host_reads = true; unlock();
    settle();
    forget();
    duneos_hal_usj_write_closed("one\ntwo", 7);
    settle();
    lock();
    CHECK(b.got_n == 8 && memcmp(b.got, "one\r\ntwo", 8) == 0);
    unlock();
    forget();
}

static void test_before_the_open(void)
{
    char c;
    CHECK_INT(duneos_hal_usj_write("x", 1), -ENODEV);
    CHECK_INT(duneos_hal_usj_take(&c, 1), 0);
    CHECK(host_sends("early", 5));
    lock(); b.raw &= ~OUT_PKT; unlock();   /* its interrupt was cleared by nobody we know */
    CHECK_INT(duneos_hal_usj_open(), 0);
    CHECK_INT(duneos_hal_usj_open(), 0);
    char got[8];
    CHECK(duneos_hal_usj_readable());
    CHECK_INT(duneos_hal_usj_take(got, sizeof got), 5);
    CHECK(memcmp(got, "early", 5) == 0);
    CHECK(!duneos_hal_usj_readable());
}

static uint8_t nth(int i) { return (uint8_t)(i * 7 + (i >> 8) * 31); }   /* not periodic over the ring */

/* Ten times the ring, read slowly: every byte arrives, in order, because the host waits. */
static void test_receive_never_loses(void)
{
    enum { TOTAL = 2560 };
    int sent = 0, got = 0, bad = 0;
    while (got < TOTAL) {
        uint8_t pkt[64];
        int n = 1 + rand() % 64;
        if (n > TOTAL - sent) n = TOTAL - sent;
        for (int i = 0; i < n; i++) pkt[i] = nth(sent + i);
        if (n > 0 && host_sends(pkt, n)) sent += n;
        osal_delay_ms(1);
        uint8_t out[40];
        int k = rand() % 3 ? 0 : duneos_hal_usj_take(out, 1 + (size_t)rand() % sizeof out);
        for (int i = 0; i < k; i++) if (out[i] != nth(got + i)) bad++;
        got += k;
    }
    CHECK_INT(got, TOTAL);
    CHECK_INT(bad, 0);
}

static void test_write(void)
{
    b.host_reads = true;
    CHECK_INT(duneos_hal_usj_write("one\ntwo\r\n", 9), 9);
    settle();
    CHECK_INT(b.got_n, 11);
    CHECK(memcmp(b.got, "one\r\ntwo\r\r\n", 11) == 0);   /* as ESP-IDF's file: every '\n' gets its '\r' */

    /* A multiple of 64 ends with an empty packet. */
    forget();
    char line[128];
    memset(line, 'a', sizeof line);
    CHECK_INT(duneos_hal_usj_write(line, sizeof line), 128);
    settle();
    CHECK_INT(b.got_n, 128);
    CHECK(b.ate_short);

    /* The ROM's output took part of the FIFO: nothing of ours is lost or sent twice. */
    forget();
    char text[200], want[400];
    size_t w = 0;
    for (size_t i = 0; i < sizeof text; i++) {
        text[i] = i % 3 == 2 ? '\n' : (char)('A' + i % 26);
        if (text[i] == '\n') want[w++] = '\r';
        want[w++] = text[i];
    }
    for (int steal = 1; steal < 64; steal++) {
        forget();
        lock(); b.rom_steals = steal; unlock();
        CHECK_INT(duneos_hal_usj_write(text, sizeof text), (int)sizeof text);
        settle();
        CHECK_INT(b.got_n, w);
        CHECK(memcmp(b.got, want, w) == 0);
    }
}

static void test_no_reader(void)
{
    char line[300];
    memset(line, 'z', sizeof line);
    b.host_reads = false;
    uint32_t t0 = osal_uptime_ms();
    CHECK_INT(duneos_hal_usj_write(line, sizeof line), 300);
    uint32_t first = osal_uptime_ms() - t0;
    CHECK(first >= 40 && first < 500);
    t0 = osal_uptime_ms();
    for (int i = 0; i < 100; i++) CHECK_INT(duneos_hal_usj_write(line, sizeof line), 300);
    CHECK(osal_uptime_ms() - t0 < 300);       /* and it waits no more */

    b.host_reads = true;
    settle();
    forget();
    CHECK_INT(duneos_hal_usj_write(line, sizeof line), 300);
    settle();
    CHECK_INT(b.got_n, 300);                  /* until somebody reads again */
}

static osal_sem_t s_done;
static void writer(void *arg)
{
    char line[90];
    memset(line, *(char *)arg, sizeof line);
    for (int i = 0; i < 50; i++) duneos_hal_usj_write(line, sizeof line);
    osal_sem_give(s_done);
    osal_task_delete(NULL);
}

static void test_two_writers_do_not_cut_each_other(void)
{
    static char a = 'a', z = 'z';
    s_done = osal_sem_create_counting(2, 0);
    forget();
    osal_task_config_t cfg = { .name = "w", .func = writer, .arg = &a, .stack_size = 16384, .priority = 3,
                               .core_id = OSAL_CORE_ANY };
    CHECK_INT(osal_task_create(&cfg, NULL), 0);
    cfg.arg = &z;
    CHECK_INT(osal_task_create(&cfg, NULL), 0);
    CHECK_INT(osal_sem_take(s_done, 20000), 0);
    CHECK_INT(osal_sem_take(s_done, 20000), 0);
    settle();
    CHECK_INT(b.got_n, 9000);
    int cuts = 0;
    for (size_t i = 0; i < b.got_n; i++) if (b.got[i] != b.got[i - i % 90]) cuts++;
    CHECK_INT(cuts, 0);
}

int main(void)
{
    pthread_t t;
    pthread_mutex_init(&b.m, NULL);
    pthread_create(&t, NULL, world, NULL);
    test_a_write_to_a_closed_port();
    test_a_refused_open_keeps_nothing();
    test_before_the_open();
    test_receive_never_loses();
    test_write();
    test_no_reader();
    test_two_writers_do_not_cut_each_other();
    return t_report("test_hal_usj");
}
