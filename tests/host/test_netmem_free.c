/*
 * NET-RAM-01: the network section of `free`, its pure formatting unit compiled as shipped.
 */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "free_netmem.h"
#include "tassert.h"

static netmem_record_t sample(void)
{
    netmem_record_t r;
    memset(&r, 0, sizeof(r));
    r.magic = NETMEM_MAGIC;
    r.count = 2;
    r.sockets_open = 3;
    r.sockets_peak = 7;
    r.entries[0] = (netmem_entry_t){ .step = NETMEM_STEP_STA_ASSOCIATED, .ifname = "wlan0",
                                     .free_before = 80000, .free_after = 39744,
                                     .largest_after = 31744 };
    r.entries[1] = (netmem_entry_t){ .step = NETMEM_STEP_AP_DOWN, .ifname = "ap0",
                                     .free_before = 20000, .free_after = 26000,
                                     .largest_after = 9000 };
    return r;
}

static void test_a_step_line_has_the_signed_delta(void)
{
    netmem_record_t r = sample();
    char b[128];
    free_netmem_line(b, sizeof(b), &r.entries[0]);
    CHECK(strstr(b, "wlan0") != NULL);
    CHECK(strstr(b, "associated") != NULL);
    CHECK(strstr(b, "80000 ->  39744") != NULL);
    CHECK(strstr(b, "(-40256)") != NULL);
    CHECK(strstr(b, "largest  31744") != NULL);

    free_netmem_line(b, sizeof(b), &r.entries[1]);
    CHECK(strstr(b, "(+6000)") != NULL);
    CHECK(strstr(b, "ap0") != NULL);
}

static void test_a_step_without_an_interface_prints_a_dash(void)
{
    netmem_entry_t e = { .step = NETMEM_STEP_DRIVER_INIT, .free_before = 10, .free_after = 4 };
    char b[128];
    free_netmem_line(b, sizeof(b), &e);
    CHECK(strstr(b, "  -      driver init") != NULL);
}

static void test_the_sockets_line(void)
{
    netmem_record_t r = sample();
    char b[64];
    free_netmem_sockets_line(b, sizeof(b), &r);
    CHECK_STR(b, "sockets open 3 peak 7\r\n");
}

static void test_only_a_valid_record_is_printed(void)
{
    netmem_record_t r = sample();
    CHECK(free_netmem_valid(&r));
    r.count = NETMEM_ENTRIES + 1;
    CHECK(!free_netmem_valid(&r));
    memset(&r, 0, sizeof(r));
    CHECK(!free_netmem_valid(&r));
}

static void test_an_unknown_step_is_named_with_a_question_mark(void)
{
    CHECK_STR(free_netmem_step_name(200), "?");
}

static void write_file(const char *path, const void *data, size_t n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (fd < 0) return;
    CHECK_INT(write(fd, data, n), (long)n);
    close(fd);
}

/* With the file absent (a board with no network driver) or unusable, `free` prints
 * nothing of the network section. */
static void test_an_absent_or_short_or_foreign_file_loads_nothing(void)
{
    static const char *const path = "test_netmem_free.rec";
    netmem_record_t r = sample();
    netmem_record_t got;

    unlink(path);
    CHECK(!free_netmem_load(path, &got));

    write_file(path, &r, sizeof(r) - 1u);
    CHECK(!free_netmem_load(path, &got));

    write_file(path, "", 0);
    CHECK(!free_netmem_load(path, &got));

    netmem_record_t bad = r;
    bad.magic = 0;
    write_file(path, &bad, sizeof(bad));
    CHECK(!free_netmem_load(path, &got));

    write_file(path, &r, sizeof(r));
    CHECK(free_netmem_load(path, &got));
    CHECK_INT(got.sockets_peak, 7);
    unlink(path);
}

int main(void)
{
    test_a_step_line_has_the_signed_delta();
    test_a_step_without_an_interface_prints_a_dash();
    test_the_sockets_line();
    test_only_a_valid_record_is_printed();
    test_an_unknown_step_is_named_with_a_question_mark();
    test_an_absent_or_short_or_foreign_file_loads_nothing();
    return t_report("test_netmem_free");
}
