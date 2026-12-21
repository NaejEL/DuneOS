/*
 * PORT-P4-03: the ST7701S init table of lib/st7701, byte for byte against the
 * fixture transcribed from its cited source (ESPHome PR #12068), and the runner.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/st7701.h"
#include "tassert.h"

#define FIXTURE "../../tools/dbt/tests/fixtures/st7701_guition_init.txt"

typedef struct {
    uint8_t cmd, n, delay_ms;
    uint8_t params[32];
} want_t;

static want_t s_want[64];
static size_t s_nwant;

static void load_fixture(void)
{
    FILE *f = fopen(FIXTURE, "r");
    CHECK(f != NULL);
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        want_t w = { 0 };
        char *save = NULL;
        bool first = true;
        for (char *tok = strtok_r(line, " \n", &save); tok; tok = strtok_r(NULL, " \n", &save)) {
            if (strncmp(tok, "delay=", 6) == 0) {
                w.delay_ms = (uint8_t)atoi(tok + 6);
            } else if (first) {
                w.cmd = (uint8_t)strtoul(tok, NULL, 16);
                first = false;
            } else {
                w.params[w.n++] = (uint8_t)strtoul(tok, NULL, 16);
            }
        }
        s_want[s_nwant++] = w;
    }
    fclose(f);
}

static void test_the_table_is_the_fixture_byte_for_byte(void)
{
    CHECK_INT((long)st7701_guition_init_len, (long)s_nwant);
    for (size_t i = 0; i < s_nwant && i < st7701_guition_init_len; i++) {
        const st7701_step_t *s = &st7701_guition_init[i];
        CHECK_INT(s->cmd, s_want[i].cmd);
        CHECK_INT(s->n, s_want[i].n);
        CHECK_INT(s->delay_ms, s_want[i].delay_ms);
        if (s->n)
            CHECK(memcmp(s->params, s_want[i].params, s->n) == 0);
    }
}

static void test_the_ending_and_the_absent_colmod(void)
{
    size_t n = st7701_guition_init_len;
    CHECK(n > 3);
    const st7701_step_t *last_page = NULL;
    for (size_t i = 0; i + 2 < n; i++)
        if (st7701_guition_init[i].cmd == ST7701_PAGE_SEL)
            last_page = &st7701_guition_init[i];
    CHECK(last_page != NULL);
    static const uint8_t page0[] = { 0x77, 0x01, 0x00, 0x00, 0x00 };
    CHECK_INT(last_page->n, 5);
    CHECK(memcmp(last_page->params, page0, 5) == 0);
    CHECK(last_page == &st7701_guition_init[n - 3]);

    CHECK_INT(st7701_guition_init[n - 2].cmd, ST7701_SLPOUT);
    CHECK(st7701_guition_init[n - 2].delay_ms >= 120);
    CHECK_INT(st7701_guition_init[n - 1].cmd, ST7701_DISPON);
    CHECK(st7701_guition_init[n - 1].delay_ms >= 20);
    for (size_t i = 0; i < n; i++)
        CHECK(st7701_guition_init[i].cmd != 0x3A);
}

static uint8_t s_log[256];
static size_t  s_nlog;
static int     s_fail_at;

static int t_cmd(void *ctx, uint8_t cmd, const uint8_t *p, size_t n)
{
    (void)ctx; (void)p;
    if (s_fail_at && (int)s_nlog == s_fail_at) return -EIO;
    s_log[s_nlog++] = cmd;
    s_log[s_nlog++] = (uint8_t)n;
    return 0;
}

static unsigned s_slept;
static int t_delay(void *ctx, unsigned ms) { (void)ctx; s_slept += ms; return 0; }

static void test_the_runner_sends_every_step_in_order_and_waits(void)
{
    st7701_io_t io = { t_cmd, t_delay };
    s_nlog = 0; s_slept = 0; s_fail_at = 0;
    CHECK_INT(st7701_run(&io, NULL, st7701_guition_init, st7701_guition_init_len), 0);
    CHECK_INT((long)s_nlog, (long)(2 * st7701_guition_init_len));
    CHECK_INT(s_log[0], 0xFF);
    CHECK_INT(s_log[2 * (st7701_guition_init_len - 1)], ST7701_DISPON);
    CHECK_INT(s_slept, 140);

    s_nlog = 0; s_fail_at = 6;
    CHECK_INT(st7701_run(&io, NULL, st7701_guition_init, st7701_guition_init_len), -EIO);
    CHECK_INT((long)s_nlog, 6);

    st7701_io_t bad = { NULL, t_delay };
    CHECK_INT(st7701_run(&bad, NULL, st7701_guition_init, 1), -EINVAL);
    CHECK_INT(st7701_run(NULL, NULL, st7701_guition_init, 1), -EINVAL);
}

static void test_rddpm_needs_sleep_out_and_display_on(void)
{
    CHECK(st7701_dpm_is_on(0x9C));
    CHECK(st7701_dpm_is_on(0x14));
    CHECK(!st7701_dpm_is_on(0x10));
    CHECK(!st7701_dpm_is_on(0x04));
    CHECK(!st7701_dpm_is_on(0x00));
}

int main(void)
{
    load_fixture();
    test_the_table_is_the_fixture_byte_for_byte();
    test_the_ending_and_the_absent_colmod();
    test_the_runner_sends_every_step_in_order_and_waits();
    test_rddpm_needs_sleep_out_and_display_on();
    return t_report("test_st7701_init");
}
