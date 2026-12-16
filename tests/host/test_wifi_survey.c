/*
 * apps/system/wifi_daemon/wifi_survey.h — RAM-03, the on-demand survey buffer,
 * compiled from the shipped header with a counting allocator.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "wifi_survey.h"
#include "tassert.h"

static struct {
    int  allocs;
    int  frees;
    bool fail_alloc;
    int  survey_rc;      /* < 0: the survey fails with it; else records produced */
    bool fail_publish;
    int  published;
    size_t pub_len;
    uint8_t pub[2 + DUNEOS_WIFI_SURVEY_MAX * sizeof(duneos_wifi_bss_t)];
} g;

static void reset(void)
{
    memset(&g, 0, sizeof g);
}

static void *t_alloc(size_t n)
{
    if (g.fail_alloc) return NULL;
    g.allocs++;
    return malloc(n);
}

static void t_release(void *p)
{
    g.frees++;
    free(p);
}

static int t_survey(duneos_wifi_bss_t *out, int max, int passive)
{
    (void)passive;
    if (g.survey_rc < 0) return g.survey_rc;
    int n = g.survey_rc < max ? g.survey_rc : max;
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof out[i]);
        out[i].channel = (uint8_t)(i + 1);
        out[i].rssi = (int8_t)(-30 - i);
    }
    return g.survey_rc;
}

static bool t_publish(const uint8_t *blob, size_t len)
{
    if (g.fail_publish) return false;
    g.published++;
    g.pub_len = len;
    memcpy(g.pub, blob, len);
    return true;
}

static const wifi_survey_ops_t OPS = { t_alloc, t_release, t_survey, t_publish };

static void test_survey_buffers_freed_on_success(void)
{
    reset();
    g.survey_rc = 5;
    uint8_t seq = 7;
    CHECK_INT(wifi_survey_run(&OPS, &seq, false), 5);
    CHECK_INT(g.allocs, 1);
    CHECK_INT(g.frees, 1);
    CHECK_INT(g.published, 1);
    CHECK_INT(g.pub_len, 2 + 5 * sizeof(duneos_wifi_bss_t));
    CHECK_INT(g.pub[0], 8);
    CHECK_INT(g.pub[1], 5);
    CHECK_INT(seq, 8);
    for (int i = 0; i < 5; i++) {
        duneos_wifi_bss_t b;
        memcpy(&b, g.pub + 2 + (size_t)i * sizeof b, sizeof b);
        CHECK_INT(b.channel, i + 1);
        CHECK_INT(b.rssi, -30 - i);
    }

    reset();
    g.survey_rc = DUNEOS_WIFI_SURVEY_MAX + 9;
    seq = 0;
    CHECK_INT(wifi_survey_run(&OPS, &seq, true), DUNEOS_WIFI_SURVEY_MAX);
    CHECK_INT(g.allocs, g.frees);
}

static void test_survey_buffers_freed_when_survey_fails(void)
{
    reset();
    g.survey_rc = -EBUSY;
    uint8_t seq = 3;
    CHECK_INT(wifi_survey_run(&OPS, &seq, false), -EBUSY);
    CHECK_INT(g.allocs, 1);
    CHECK_INT(g.frees, 1);
    CHECK_INT(g.published, 0);
    CHECK_INT(seq, 3);
}

static void test_survey_buffers_freed_when_publish_fails(void)
{
    reset();
    g.survey_rc = 2;
    g.fail_publish = true;
    uint8_t seq = 0;
    CHECK_INT(wifi_survey_run(&OPS, &seq, false), -EIO);
    CHECK_INT(g.allocs, 1);
    CHECK_INT(g.frees, 1);
}

static void test_survey_alloc_failure_reports_enomem(void)
{
    reset();
    g.survey_rc = 4;
    g.fail_alloc = true;
    uint8_t seq = 9;
    CHECK_INT(wifi_survey_run(&OPS, &seq, false), -ENOMEM);
    CHECK_INT(g.published, 0);
    CHECK_INT(g.allocs, g.frees);
    CHECK_INT(seq, 9);
}

int main(void)
{
    test_survey_buffers_freed_on_success();
    test_survey_buffers_freed_when_survey_fails();
    test_survey_buffers_freed_when_publish_fails();
    test_survey_alloc_failure_reports_enomem();
    return t_report("test_wifi_survey");
}
