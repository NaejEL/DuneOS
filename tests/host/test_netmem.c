/*
 * NET-RAM-01: the network memory ledger (netmem.c), compiled from the shipped
 * source against a fake osal_mem_info. Built twice: with klog and with
 * CONFIG_DUNEOS_KERNEL_SILENT, because the record must not depend on klog_d.
 */
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/netmem.h"
#include "duneos/osal.h"
#include "tassert.h"

#ifndef PUBLISHED
#define PUBLISHED "test_netmem.out"
#endif

static size_t g_free, g_largest;

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
    out->total_free   = g_free;
    out->largest_free = g_largest;
}

#ifndef CONFIG_DUNEOS_KERNEL_SILENT
void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}
#endif

static void step_with(netmem_step_t step, const char *ifname, size_t before, size_t after,
                      size_t largest)
{
    g_free = before;
    netmem_mark_t m = netmem_begin();
    g_free = after;
    g_largest = largest;
    netmem_end(step, ifname, m);
}

static void read_published(netmem_record_t *out, off_t *size)
{
    struct stat st;
    CHECK_INT(stat(PUBLISHED, &st), 0);
    *size = st.st_size;
    int fd = open(PUBLISHED, O_RDONLY);
    CHECK(fd >= 0);
    memset(out, 0, sizeof(*out));
    if (fd >= 0) {
        CHECK_INT(read(fd, out, sizeof(*out)), (long)sizeof(*out));
        close(fd);
    }
}

/* Steps the network takes before the file exists (the file is made at boot, a driver may
 * run earlier) reach its first publication, oldest first. */
static void test_steps_recorded_before_the_file_exists_appear_in_its_first_publication(void)
{
    CHECK(access(PUBLISHED, F_OK) != 0);
    step_with(NETMEM_STEP_DRIVER_INIT, "", 9000, 4000, 1000);
    step_with(NETMEM_STEP_LWIP_START, "", 4000, 3000, 900);
    CHECK_INT(netmem_record()->count, 2);
    CHECK(access(PUBLISHED, F_OK) != 0);

    CHECK_INT(netmem_create(), 0);
    netmem_record_t pub;
    off_t size;
    read_published(&pub, &size);
    CHECK_INT(size, (long)sizeof(netmem_record_t));
    CHECK_INT(pub.count, 2);
    CHECK_INT(pub.entries[0].step, NETMEM_STEP_DRIVER_INIT);
    CHECK_INT(pub.entries[0].free_before, 9000);
    CHECK_INT(pub.entries[0].free_after, 4000);
    CHECK_INT(pub.entries[1].step, NETMEM_STEP_LWIP_START);
    CHECK_INT(pub.total, 2);
}

static void test_the_record_is_small_and_fixed(void)
{
    _Static_assert(sizeof(netmem_record_t) + 32u <= 512u, "netmem unit within 512 B");
    CHECK(netmem_record()->magic == NETMEM_MAGIC);
}

static void test_each_step_records_interface_free_before_after_and_largest(void)
{
    static const struct { netmem_step_t step; const char *ifname; } steps[] = {
        { NETMEM_STEP_DRIVER_INIT, "" },
        { NETMEM_STEP_LWIP_START, "" },
        { NETMEM_STEP_STA_ATTACH, "wlan0" },
        { NETMEM_STEP_STA_ASSOCIATED, "wlan0" },
        { NETMEM_STEP_AP_LINK_UP, "ap0" },
        { NETMEM_STEP_AP_ADDRESSED, "ap0" },
        { NETMEM_STEP_AP_DOWN, "ap0" },
        { NETMEM_STEP_STA_DISCONNECTED, "wlan0" },
        { NETMEM_STEP_DRIVER_DEINIT, "" },
        { NETMEM_STEP_STA_DETACH, "wlan0" },
    };
    CHECK_INT(NETMEM_STEP_COUNT, 10);
    CHECK_INT(netmem_create(), 0);
    const unsigned base = netmem_record()->count;

    for (unsigned i = 0; i < 10; i++)
        step_with(steps[i].step, steps[i].ifname, 100000u - i * 1000u,
                  90000u - i * 1000u, 20000u + i);

    const netmem_record_t *r = netmem_record();
    CHECK_INT(r->count, base + 10);
    for (unsigned i = 0; i < 10; i++) {
        const netmem_entry_t *e = &r->entries[base + i];
        CHECK_INT(e->step, steps[i].step);
        CHECK_STR(e->ifname, steps[i].ifname);
        CHECK_INT(e->free_before, 100000u - i * 1000u);
        CHECK_INT(e->free_after, 90000u - i * 1000u);
        CHECK_INT(e->largest_after, 20000u + i);
    }
}

static void test_a_long_interface_name_is_cut_and_terminated(void)
{
    step_with(NETMEM_STEP_STA_ATTACH, "averyveryverylongname", 10, 5, 1);
    const netmem_record_t *r = netmem_record();
    const netmem_entry_t *e = &r->entries[r->count - 1];
    CHECK_INT(strlen(e->ifname), NETMEM_IFNAME_MAX - 1);
}

static void test_a_full_table_replaces_the_oldest_and_the_file_keeps_its_size(void)
{
    netmem_record_t pub;
    off_t before, after;
    read_published(&pub, &before);
    CHECK_INT(before, (long)sizeof(netmem_record_t));

    for (unsigned i = 0; i < 100; i++)
        step_with(NETMEM_STEP_AP_DOWN, "ap0", 5000u + i, 4000u + i, i);

    const netmem_record_t *r = netmem_record();
    CHECK_INT(r->count, NETMEM_ENTRIES);
    CHECK_INT(r->entries[NETMEM_ENTRIES - 1].largest_after, 99);
    CHECK_INT(r->entries[0].largest_after, 99 - (long)NETMEM_ENTRIES + 1);
    CHECK(r->total >= 100u);

    read_published(&pub, &after);
    CHECK_INT(after, before);
    CHECK(memcmp(&pub, r, sizeof(pub)) == 0);
}

static void test_socket_counts_track_open_and_peak(void)
{
    netmem_socket_event(1);
    netmem_socket_event(1);
    netmem_socket_event(1);
    netmem_socket_event(-1);
    netmem_socket_event(-1);
    netmem_socket_event(1);
    const netmem_record_t *r = netmem_record();
    CHECK_INT(r->sockets_open, 2);
    CHECK_INT(r->sockets_peak, 3);

    netmem_record_t pub;
    off_t size;
    read_published(&pub, &size);
    CHECK_INT(pub.sockets_open, 2);
    CHECK_INT(pub.sockets_peak, 3);

    for (int i = 0; i < 10; i++) netmem_socket_event(-1);
    CHECK_INT(netmem_record()->sockets_open, 0);
}

#define WRITERS 4
#define ROUNDS  150

static void *hammer(void *arg)
{
    long id = (long)arg;
    for (int i = 0; i < ROUNDS; i++) {
        netmem_mark_t m = { .free = 1000u + (unsigned)i };
        if (id % 2 == 0) {
            netmem_end(NETMEM_STEP_STA_ATTACH, "wlan0", m);
        } else {
            netmem_socket_event(1);
            netmem_socket_event(-1);
        }
    }
    return NULL;
}

/* Two tasks that change the record at once publish whole records: after the last of
 * them, the file holds exactly the final record, never a mix of two. */
static void test_concurrent_events_publish_whole_records(void)
{
    netmem_record_t pub;
    off_t size;
    read_published(&pub, &size);
    uint32_t total0 = netmem_record()->total;

    pthread_t th[WRITERS];
    for (long i = 0; i < WRITERS; i++) CHECK_INT(pthread_create(&th[i], NULL, hammer, (void *)i), 0);
    for (int i = 0; i < WRITERS; i++) pthread_join(th[i], NULL);

    const netmem_record_t *r = netmem_record();
    CHECK_INT(r->total, total0 + (WRITERS / 2) * ROUNDS);
    CHECK_INT(r->sockets_open, 0);
    read_published(&pub, &size);
    CHECK_INT(size, (long)sizeof(netmem_record_t));
    CHECK(memcmp(&pub, r, sizeof(pub)) == 0);
}

int main(void)
{
    unlink(PUBLISHED);
    test_steps_recorded_before_the_file_exists_appear_in_its_first_publication();
    test_the_record_is_small_and_fixed();
    test_each_step_records_interface_free_before_after_and_largest();
    test_a_long_interface_name_is_cut_and_terminated();
    test_a_full_table_replaces_the_oldest_and_the_file_keeps_its_size();
    test_socket_counts_track_open_and_peak();
    test_concurrent_events_publish_whole_records();
    unlink(PUBLISHED);
    return t_report("test_netmem");
}
