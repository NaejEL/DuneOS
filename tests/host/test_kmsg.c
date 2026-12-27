/*
 * /dev/kmsg (ADR 019): the shipped drv_klog.c over the shipped klog_ring.c, with the
 * ring, the task identity and the clock stubbed. Writes follow `<N>text`, reads are
 * Linux records "pri,seq,ts_us,-;text\n" (+ " TAG=tag\n"), one per read().
 */

#include <errno.h>
#include <regex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/klog_ring.h"
#include "duneos/osal.h"
#include "tassert.h"

#define CAP 4096u
#define SMALL_CAP 300u

static struct {
    klog_ring_hdr_t hdr;
    char            data[CAP];
} s_store;
static klog_ring_t s_ring;

static uint64_t    s_now_us;
static const char *s_writer = "tagger";
static const char *s_registered;

static void   (*s_listener)(void);
static unsigned s_notified;
static uint64_t s_write_ms = 7000;

void klog_set_listener(void (*fn)(void)) { s_listener = fn; }
void duneos_dev_select_notify(const duneos_dev_driver_t *drv) { (void)drv; s_notified++; }

uint64_t klog_line_ms(size_t pos) { return klog_ring_line_ms(&s_ring, pos, klog_ring_oldest()); }
bool klog_ring_at_line_start(size_t pos) { return klog_ring_is_line_start(&s_ring, pos); }

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    char line[256];
    if (level == 'D') return;
    int  p = snprintf(line, sizeof(line), "[%c]%llu[%s] ", level,
                      (unsigned long long)(s_write_ms += 250), tag);
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + p, sizeof(line) - (size_t)p, fmt, ap);
    va_end(ap);
    size_t total = (size_t)(p + m);
    line[total++] = '\n';
    klog_ring_append(&s_ring, line, total);
    if (s_listener) s_listener();
}

size_t klog_ring_read(size_t *abs_pos, char *buf, size_t max_len)
{
    return klog_ring_copy(&s_ring, abs_pos, buf, max_len);
}
size_t klog_ring_write_pos(void) { return klog_ring_pos_write(&s_ring); }
size_t klog_ring_oldest(void)
{
    size_t oldest = klog_ring_pos_oldest(&s_ring);
    return oldest > s_store.hdr.boot_abs ? oldest : s_store.hdr.boot_abs;
}
void   klog_capture_rom_output(void) {}

int duneos_dev_register(const duneos_dev_driver_t *drv)
{
    s_registered = drv->name;
    return drv->init ? drv->init() : 0;
}
void _duneos_driver_record(int prio, duneos_driver_init_fn init, const char *name)
{
    (void)prio; (void)init; (void)name;
}

uint64_t duneos_hal_monotonic_us(void) { return s_now_us += 100000; }

osal_mutex_t osal_mutex_create(void)      { return (osal_mutex_t)&s_store; }
int  osal_mutex_lock(osal_mutex_t m)      { (void)m; return 0; }
int  osal_mutex_unlock(osal_mutex_t m)    { (void)m; return 0; }
osal_task_t osal_task_current(void)       { return (osal_task_t)&s_writer; }
const char *osal_task_name(osal_task_t t) { (void)t; return s_writer; }
void osal_critical_enter(osal_spinlock_t *l) { (void)l; }
void osal_critical_exit(osal_spinlock_t *l)  { (void)l; }

#include "../../kernel/duneos_kernel/src/drivers/drv_klog.c"

static void ring_reset(uint32_t cap)
{
    memset(&s_store, 0, sizeof(s_store));
    s_ring = (klog_ring_t){ &s_store.hdr, s_store.data, cap };
    klog_ring_attach(&s_ring);
    s_cp_pos = 0;
    s_cp_seq = 0;
    s_next_seq = 0;
    s_write_ms = 7000;
}

static duneos_devfd_t open_node(void)
{
    duneos_devfd_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.open = true;
    fd.drv  = &s_drv_klog;
    CHECK_INT(s_drv_klog.open(&fd, 0), 0);
    return fd;
}

static void put(const char *text)
{
    duneos_devfd_t w = open_node();
    CHECK_INT(s_drv_klog.write(&w, text, strlen(text)), (long)strlen(text));
}

static long rd(duneos_devfd_t *fd, char *buf, size_t len)
{
    return (long)s_drv_klog.read(fd, buf, len);
}

static long seq_of_record(const char *rec)
{
    long pri, seq;
    CHECK(sscanf(rec, "%ld,%ld,", &pri, &seq) == 2);
    return seq;
}

static void test_record_format(void)
{
    ring_reset(CAP);
    put("<3>boom");

    duneos_devfd_t fd = open_node();
    char rec[KMSG_LINE_MAX * 4];
    long n = rd(&fd, rec, sizeof(rec));
    CHECK(n > 0);
    rec[n] = '\0';

    char *nl = strchr(rec, '\n');
    CHECK(nl != NULL);
    char first[64];
    snprintf(first, sizeof(first), "%.*s", (int)(nl - rec), rec);
    regex_t re;
    CHECK_INT(regcomp(&re, "^3,[0-9]+,7250000,-;boom$", REG_EXTENDED), 0);
    CHECK_INT(regexec(&re, first, 0, NULL, 0), 0);
    regfree(&re);
    CHECK_STR(nl + 1, " TAG=tagger\n");
    CHECK_INT(rd(&fd, rec, sizeof(rec)), -EAGAIN);
}

static void test_levels_and_escapes(void)
{
    ring_reset(CAP);
    put("<4>warn");
    put("<7>dbg");              /* debug never enters the ring */
    put("plain");

    duneos_devfd_t fd = open_node();
    char rec[512];
    long n = rd(&fd, rec, sizeof(rec));
    CHECK(n > 0 && strncmp(rec, "4,", 2) == 0);
    n = rd(&fd, rec, sizeof(rec));
    CHECK(n > 0 && strncmp(rec, "6,", 2) == 0);
    CHECK_INT(rd(&fd, rec, sizeof(rec)), -EAGAIN);

    ring_reset(CAP);
    put("a\\b");
    fd = open_node();
    n = rd(&fd, rec, sizeof(rec));
    rec[n > 0 ? n : 0] = '\0';
    CHECK(strstr(rec, ";a\\x5cb\n") != NULL);
}

static void test_sequence_and_seek_end(void)
{
    ring_reset(CAP);
    for (int i = 0; i < 5; i++) {
        char t[16];
        snprintf(t, sizeof(t), "msg%d", i);
        put(t);
    }

    duneos_devfd_t fd = open_node();
    char rec[512];
    long prev = -1;
    for (int i = 0; i < 5; i++) {
        long n = rd(&fd, rec, sizeof(rec));
        CHECK(n > 0);
        rec[n > 0 ? n : 0] = '\0';
        long seq = seq_of_record(rec);
        if (prev >= 0) CHECK_INT(seq, prev + 1);
        prev = seq;
    }
    CHECK_INT(rd(&fd, rec, sizeof(rec)), -EAGAIN);

    duneos_devfd_t late = open_node();
    CHECK_INT(s_drv_klog.lseek(&late, 0, SEEK_END), 0);
    CHECK_INT(rd(&late, rec, sizeof(rec)), -EAGAIN);
    put("newer");
    long n = rd(&late, rec, sizeof(rec));
    CHECK(n > 0);
    rec[n > 0 ? n : 0] = '\0';
    CHECK(strstr(rec, ";newer\n") != NULL);
    CHECK_INT(seq_of_record(rec), prev + 1);
    CHECK_INT(rd(&late, rec, sizeof(rec)), -EAGAIN);

    CHECK_INT(s_drv_klog.lseek(&late, 0, SEEK_SET), 0);
    n = rd(&late, rec, sizeof(rec));
    rec[n > 0 ? n : 0] = '\0';
    CHECK(strstr(rec, ";msg0\n") != NULL);
    CHECK_INT(s_drv_klog.lseek(&late, 0, SEEK_DATA), 0);
    CHECK_INT(s_drv_klog.lseek(&late, 0, SEEK_CUR), 0);
    CHECK_INT(s_drv_klog.lseek(&late, 5, SEEK_SET), -EINVAL);
    CHECK_INT(s_drv_klog.lseek(&late, 1, SEEK_END), -EINVAL);
}

static void test_short_buffer(void)
{
    ring_reset(CAP);
    put("<3>boom");
    duneos_devfd_t fd = open_node();
    char tiny[8];
    CHECK_INT(rd(&fd, tiny, sizeof(tiny)), -EINVAL);
    char rec[512];
    CHECK(rd(&fd, rec, sizeof(rec)) > 0);
}

static void test_escape_ending_at_the_end_of_the_buffer(void)
{
    ring_reset(CAP);
    put("\\");
    duneos_devfd_t fd = open_node();
    char rec[128];
    long n = rd(&fd, rec, sizeof(rec));
    CHECK(n > 0);
    const char *semi = memchr(rec, ';', (size_t)n);
    CHECK(semi != NULL);
    size_t h = (size_t)(semi + 1 - rec);

    for (size_t len = h + 1; len <= h + 6; len++) {
        char guarded[64];
        memset(guarded, 0x5a, sizeof(guarded));
        CHECK(len < sizeof(guarded));
        CHECK_INT(s_drv_klog.lseek(&fd, 0, SEEK_SET), 0);
        long r = rd(&fd, guarded, len);
        CHECK(r < 0 || (size_t)r <= len);
        CHECK_INT((unsigned char)guarded[len], 0x5a);
    }
}

static void test_worst_case_record_fits_the_readers_buffer(void)
{
    char text[KLOG_REC_TEXT_MAX + 1];
    memset(text, '\\', KLOG_REC_TEXT_MAX);
    text[KLOG_REC_TEXT_MAX] = '\0';

    ring_reset(CAP);
    put(text);
    duneos_devfd_t fd = open_node();
    char rec[784];
    long n = rd(&fd, rec, sizeof(rec));
    CHECK(n > 0);
    CHECK(n > (long)(KLOG_REC_TEXT_MAX * 4));
    CHECK_INT(rd(&fd, rec, sizeof(rec)), -EAGAIN);
}

static void test_wrap_keeps_sequence_rising(void)
{
    ring_reset(SMALL_CAP);
    duneos_devfd_t fd = open_node();
    char rec[512];
    long prev = -1;
    for (int i = 0; i < 40; i++) {
        char t[24];
        snprintf(t, sizeof(t), "line number %d", i);
        put(t);
        if (i % 14 == 13) {                /* the reader falls behind the ring */
            long n;
            while ((n = rd(&fd, rec, sizeof(rec))) > 0) {
                rec[n] = '\0';
                long seq = seq_of_record(rec);
                CHECK(seq > prev);
                prev = seq;
            }
        }
    }
    CHECK(prev >= 0);
}

static void expect_record(duneos_devfd_t *fd, const char *want)
{
    char rec[512];
    long n = rd(fd, rec, sizeof(rec));
    CHECK(n > 0);
    rec[n > 0 ? n : 0] = '\0';
    CHECK(strstr(rec, want) != NULL);
}

static void test_every_line_has_its_time_and_a_panic_line_that_of_the_line_before(void)
{
    ring_reset(CAP);
    for (int i = 0; i < 100; i++) put("fill");
    klog_ring_append(&s_ring, "abort() was called\n", 19);
    put("last");

    duneos_devfd_t fd = open_node();
    for (int i = 0; i < 100; i++) {
        char want[40];
        snprintf(want, sizeof(want), ",%d,-;fill\n", (7250 + i * 250) * 1000);
        expect_record(&fd, want);
    }
    expect_record(&fd, ",32000000,-;abort() was called\n");
    expect_record(&fd, ",32250000,-;last\n");
}

/* What the SDK wrote before the kernel ran reads like the kernel's own lines. */
static void test_the_sdks_lines_have_their_level_time_and_tag(void)
{
    static const char start[] = "ESP-ROM:esp32\nI (335) cpu_start: Pro cpu start user code\n"
                                "W (410) spi_flash: a warning\nassert failed: PC 0x40\n";
    ring_reset(CAP);
    klog_ring_append(&s_ring, start, sizeof(start) - 1);

    duneos_devfd_t fd = open_node();
    expect_record(&fd, "6,0,0,-;ESP-ROM:esp32\n");
    expect_record(&fd, "6,1,335000,-;Pro cpu start user code\n TAG=cpu_start\n");
    expect_record(&fd, "4,2,410000,-;a warning\n TAG=spi_flash\n");
    expect_record(&fd, "6,3,410000,-;assert failed: PC 0x40\n");
}

static void test_a_reader_sees_this_boot_only(void)
{
    char rec[512];
    ring_reset(CAP);
    put("old");
    klog_ring_attach(&s_ring);
    duneos_devfd_t fd = open_node();
    CHECK_INT(rd(&fd, rec, sizeof(rec)), -EAGAIN);
    put("new");
    expect_record(&fd, "6,0,7500000,-;new\n");
    CHECK_INT(s_drv_klog.lseek(&fd, 0, SEEK_SET), 0);
    expect_record(&fd, ";new\n");
}

static void test_a_caught_up_reader_waits_for_the_next_line(void)
{
    ring_reset(CAP);
    drv_klog_register();                       /* the listener is the wake-up */
    CHECK(s_listener != NULL);

    duneos_devfd_t fd = open_node();
    CHECK(!s_drv_klog.readable(&fd));
    char rec[512];
    CHECK_INT(rd(&fd, rec, sizeof(rec)), -EAGAIN);

    unsigned before = s_notified;
    put("wake up");
    CHECK(s_notified > before);
    CHECK(s_drv_klog.readable(&fd));
    CHECK(rd(&fd, rec, sizeof(rec)) > 0);
    CHECK(!s_drv_klog.readable(&fd));
}

static void test_node_name(void)
{
    s_registered = NULL;
    drv_klog_register();
    CHECK(s_registered != NULL);
    CHECK_STR(s_registered, "kmsg");
}

int main(void)
{
    test_record_format();
    test_levels_and_escapes();
    test_sequence_and_seek_end();
    test_short_buffer();
    test_escape_ending_at_the_end_of_the_buffer();
    test_worst_case_record_fits_the_readers_buffer();
    test_wrap_keeps_sequence_rising();
    test_every_line_has_its_time_and_a_panic_line_that_of_the_line_before();
    test_the_sdks_lines_have_their_level_time_and_tag();
    test_a_reader_sees_this_boot_only();
    test_a_caught_up_reader_waits_for_the_next_line();
    test_node_name();
    return t_report("test_kmsg");
}
