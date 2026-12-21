/*
 * /dev/livepipe: a bounded one-reader byte pipe. The shipped drv_livepipe.c is compiled here over
 * the host OSAL backend; the device registry is a stub that counts select notifications.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/dev_driver.h"
#include "tassert.h"

static int s_notified;

int duneos_dev_register(const duneos_dev_driver_t *drv) { (void)drv; return 0; }
void duneos_dev_select_notify(const duneos_dev_driver_t *drv) { (void)drv; s_notified++; }
void _duneos_driver_record(int prio, void (*init)(void), const char *name)
{
    (void)prio; (void)init; (void)name;
}

#include "../../kernel/duneos_kernel/src/drivers/drv_livepipe.c"

static duneos_devfd_t s_w, s_r;

static void open_both(int rflags)
{
    memset(&s_w, 0, sizeof(s_w));
    memset(&s_r, 0, sizeof(s_r));
    s_r.oflags = rflags;
    CHECK_INT(livepipe_open(&s_w, O_WRONLY), 0);
    CHECK_INT(livepipe_open(&s_r, O_RDONLY), 0);
}

static void close_both(void)
{
    CHECK_INT(livepipe_close(&s_w), 0);
    CHECK_INT(livepipe_close(&s_r), 0);
}

static void test_a_written_record_reads_back_and_polls(void)
{
    open_both(O_NONBLOCK);
    char buf[64];
    CHECK(!livepipe_readable(&s_r));
    CHECK_INT(livepipe_read(&s_r, buf, sizeof(buf)), -1);
    CHECK_INT(errno, EAGAIN);
    int before = s_notified;
    CHECK_INT(livepipe_write(&s_w, "one\n", 4), 4);
    CHECK(s_notified == before + 1);
    CHECK(livepipe_readable(&s_r));
    CHECK_INT(livepipe_read(&s_r, buf, sizeof(buf)), 4);
    CHECK(memcmp(buf, "one\n", 4) == 0);
    CHECK(!livepipe_readable(&s_r));
    close_both();
}

static void test_a_full_ring_drops_the_oldest_whole_records_and_says_so(void)
{
    open_both(O_NONBLOCK);
    char rec[65];
    for (int i = 0; i < 100; i++) {
        memset(rec, 'a' + i % 26, 63);
        rec[63] = '\n';
        CHECK_INT(livepipe_write(&s_w, rec, 64), 64);
    }
    char out[LIVEPIPE_BYTES + 64];
    ssize_t n = livepipe_read(&s_r, out, sizeof(out));
    CHECK(n > 0);
    CHECK(memcmp(out, "# gap ", 6) == 0);
    unsigned gap = 0;
    sscanf(out, "# gap %u\n", &gap);
    CHECK(gap >= 100 - LIVEPIPE_BYTES / 64);
    const char *data = strchr(out, '\n') + 1;
    size_t dn = (size_t)n - (size_t)(data - out);
    CHECK(dn % 64 == 0);
    CHECK(dn / 64 + gap == 100);
    CHECK(data[63] == '\n' && data[0] == (char)('a' + (int)gap % 26));
    close_both();
}

static void test_a_writer_never_waits_with_no_reader(void)
{
    memset(&s_w, 0, sizeof(s_w));
    CHECK_INT(livepipe_open(&s_w, O_WRONLY), 0);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < 20000; i++) CHECK_INT(livepipe_write(&s_w, "0123456789\n", 11), 11);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK((t1.tv_sec - t0.tv_sec) < 2);
    CHECK_INT(livepipe_close(&s_w), 0);
}

static void *late_writer(void *arg)
{
    (void)arg;
    usleep(100 * 1000);
    livepipe_write(&s_w, "late\n", 5);
    return NULL;
}

static void test_a_blocking_read_waits_for_the_writer(void)
{
    open_both(0);
    pthread_t t;
    pthread_create(&t, NULL, late_writer, NULL);
    char buf[16];
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    CHECK_INT(livepipe_read(&s_r, buf, sizeof(buf)), 5);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK((t1.tv_nsec - t0.tv_nsec) / 1000000 + (t1.tv_sec - t0.tv_sec) * 1000 >= 80);
    pthread_join(t, NULL);
    close_both();
}

static void test_the_ring_exists_only_while_the_node_is_open(void)
{
    CHECK(s_buf == NULL);
    open_both(O_NONBLOCK);
    CHECK(s_buf != NULL);
    close_both();
    CHECK(s_buf == NULL);
    CHECK_INT(livepipe_write(&s_w, "x\n", 2), 2);
}

int main(void)
{
    test_a_written_record_reads_back_and_polls();
    test_a_full_ring_drops_the_oldest_whole_records_and_says_so();
    test_a_writer_never_waits_with_no_reader();
    test_a_blocking_read_waits_for_the_writer();
    test_the_ring_exists_only_while_the_node_is_open();
    return t_report("test_livepipe");
}
