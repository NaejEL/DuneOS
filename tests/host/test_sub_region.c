/*
 * SUBGHZ-04 S3 — file names, frequency lists, the hopper and the peak hold,
 * compiled from the SHIPPED sdk/radio/sub_names.c. There is no region table:
 * the lists are only checked against the chip's own bands.
 */

#include "duneos/cc1101.h"
#include "duneos/sub_names.h"
#include "tassert.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define XOSC 26000000u

static void test_names_are_validated(void)
{
    CHECK_INT(sub_name_valid("Princeton_000"), 0);
    CHECK_INT(sub_name_valid("a-B_9"), 0);
    char forty[SUB_NAME_MAX + 2];
    memset(forty, 'a', sizeof(forty));
    forty[SUB_NAME_MAX] = '\0';
    CHECK_INT(sub_name_valid(forty), 0);
    forty[SUB_NAME_MAX] = 'a';
    forty[SUB_NAME_MAX + 1] = '\0';
    CHECK_INT(sub_name_valid(forty), -EINVAL);
    CHECK_INT(sub_name_valid(""), -EINVAL);
    CHECK_INT(sub_name_valid(NULL), -EINVAL);
    CHECK_INT(sub_name_valid("a b"), -EINVAL);
    CHECK_INT(sub_name_valid("a.b"), -EINVAL);
    CHECK_INT(sub_name_valid("../x"), -EINVAL);
    CHECK_INT(sub_name_valid("a/b"), -EINVAL);
    CHECK_INT(sub_name_valid("caf\xc3\xa9"), -EINVAL);
}

static const char *s_taken[8];
static int s_ntaken;

static int is_taken(void *ctx, const char *name)
{
    (void)ctx;
    for (int i = 0; i < s_ntaken; i++)
        if (strcmp(s_taken[i], name) == 0) return 1;
    return 0;
}

static void test_a_name_in_use_is_refused(void)
{
    s_taken[0] = "mine";
    s_ntaken = 1;
    CHECK_INT(sub_name_check_new("mine", is_taken, NULL), -EEXIST);
    CHECK_INT(sub_name_check_new("other", is_taken, NULL), 0);
    CHECK_INT(sub_name_check_new("bad name", is_taken, NULL), -EINVAL);
}

static void test_the_default_name_is_the_lowest_free(void)
{
    char out[SUB_NAME_MAX + 1];
    s_ntaken = 0;
    CHECK_INT(sub_name_pick_default("Princeton", is_taken, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "Princeton_000");
    s_taken[0] = "Princeton_000";
    s_taken[1] = "Princeton_001";
    s_taken[2] = "Princeton_003";
    s_ntaken = 3;
    CHECK_INT(sub_name_pick_default("Princeton", is_taken, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "Princeton_002");
    CHECK_INT(sub_name_pick_default("Nice FLO", is_taken, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "NiceFLO_000");
    CHECK_INT(sub_name_pick_default("RAW", NULL, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "RAW_000");
    CHECK_INT(sub_name_pick_default("???", NULL, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "Sub_000");
    char longp[80];
    memset(longp, 'x', sizeof(longp));
    longp[79] = '\0';
    CHECK_INT(sub_name_pick_default(longp, NULL, NULL, out, sizeof(out)), 0);
    CHECK_INT((int)strlen(out), (int)SUB_NAME_MAX);
    CHECK_INT(sub_name_valid(out), 0);
    CHECK_INT(sub_name_pick_default("RAW", NULL, NULL, out, 8), -EINVAL);
}

static int always(void *ctx, const char *name)
{
    (void)ctx;
    (void)name;
    return 1;
}

static void test_a_full_namespace_is_reported(void)
{
    char out[SUB_NAME_MAX + 1];
    CHECK_INT(sub_name_pick_default("RAW", always, NULL, out, sizeof(out)), -ENOSPC);
}

static void test_paths_and_file_names(void)
{
    char out[SUB_PATH_MAX];
    CHECK_INT(sub_name_path("/sd/subghz", "RAW_000", out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/subghz/RAW_000.sub");
    CHECK_INT(sub_name_path("/sd/subghz", "bad name", out, sizeof(out)), -EINVAL);
    CHECK_INT(sub_name_path("/sd/subghz", "RAW_000", out, 10), -ENOSPC);

    char nm[SUB_NAME_MAX + 1];
    CHECK_INT(sub_name_of_file("RAW_000.sub", nm, sizeof(nm)), 0);
    CHECK_STR(nm, "RAW_000");
    CHECK_INT(sub_name_of_file("GATE.SUB", nm, sizeof(nm)), 0);
    CHECK_STR(nm, "GATE");
    CHECK_INT(sub_name_of_file("notes.txt", nm, sizeof(nm)), -EINVAL);
    CHECK_INT(sub_name_of_file(".sub", nm, sizeof(nm)), -EINVAL);
    CHECK_INT(sub_name_of_file("with space.sub", nm, sizeof(nm)), -EINVAL);
}

static void test_every_listed_frequency_is_a_chip_frequency(void)
{
    uint32_t w, prev = 0;
    CHECK(sub_freq_count() >= 10);
    for (size_t i = 0; i < sub_freq_count(); i++) {
        CHECK_INT(cc1101_freq_word(XOSC, sub_freq_at(i), &w), 0);
        CHECK(sub_freq_at(i) > prev);
        prev = sub_freq_at(i);
    }
    CHECK_INT((int)sub_freq_at(sub_freq_count()), 0);
    int has_433 = 0;
    for (size_t i = 0; i < sub_freq_count(); i++) has_433 |= sub_freq_at(i) == 433920000u;
    CHECK(has_433);
    for (size_t i = 0; i < sub_hop_count(); i++)
        CHECK_INT(cc1101_freq_word(XOSC, sub_hop_at(i), &w), 0);
    CHECK_INT((int)sub_hop_at(sub_hop_count()), 0);
}

static void test_the_hopper_dwells_then_moves_and_stays_on_a_signal(void)
{
    sub_hop_t h;
    sub_hop_init(&h, 200, 600);
    CHECK_INT(sub_hop_tick(&h, 1000, -100, -70), 0);
    CHECK_INT(sub_hop_tick(&h, 1100, -100, -70), 0);
    CHECK_INT(sub_hop_tick(&h, 1200, -100, -70), 1);
    CHECK_INT((int)h.idx, 1);
    CHECK_INT(sub_hop_tick(&h, 1300, -60, -70), 0);
    CHECK_INT(sub_hop_tick(&h, 1500, -100, -70), 0);
    CHECK_INT(sub_hop_tick(&h, 1899, -100, -70), 0);
    CHECK_INT((int)h.idx, 1);
    CHECK_INT(sub_hop_tick(&h, 1900, -100, -70), 1);
    CHECK_INT((int)h.idx, 2);
    for (uint32_t t = 2100; t < 20000; t += 200) sub_hop_tick(&h, t, -100, -70);
    CHECK(h.idx < sub_hop_count());
    sub_hop_init(&h, 100, 100);
    h.started = true;
    h.since_ms = 0xFFFFFF00u;
    CHECK_INT(sub_hop_tick(&h, 0x20u, -100, -70), 1);
}

static void test_the_peak_is_held_and_replaced(void)
{
    sub_peak_t p;
    memset(&p, 0, sizeof(p));
    sub_peak_update(&p, 433920000u, -70, 0, 1000);
    CHECK_INT(p.dbm, -70);
    sub_peak_update(&p, 315000000u, -80, 500, 1000);
    CHECK((p.hz == 433920000u));
    sub_peak_update(&p, 868350000u, -60, 600, 1000);
    CHECK((p.hz == 868350000u));
    sub_peak_update(&p, 315000000u, -90, 1599, 1000);
    CHECK((p.hz == 868350000u));
    sub_peak_update(&p, 315000000u, -90, 1600, 1000);
    CHECK((p.hz == 315000000u));
    CHECK_INT(p.dbm, -90);
}

int main(void)
{
    test_names_are_validated();
    test_a_name_in_use_is_refused();
    test_the_default_name_is_the_lowest_free();
    test_a_full_namespace_is_reported();
    test_paths_and_file_names();
    test_every_listed_frequency_is_a_chip_frequency();
    test_the_hopper_dwells_then_moves_and_stays_on_a_signal();
    test_the_peak_is_held_and_replaced();
    return t_report("test_sub_region");
}
