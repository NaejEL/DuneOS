#pragma once

/*
 * RAM-03: the survey's records and their packed blob exist only while a
 * SURVEY command runs. Header-only and free of libdune, so the host suite
 * (tests/host/test_wifi_survey.c) runs the shipped logic with a counting
 * allocator.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "duneos/wifi.h"

typedef struct {
    void *(*alloc)(size_t n);
    void  (*release)(void *p);
    int   (*survey)(duneos_wifi_bss_t *out, int max, int passive);
    bool  (*publish)(const uint8_t *blob, size_t len);
} wifi_survey_ops_t;

/* One block: the records are written at its start by the survey, then moved up
 * two bytes under the {seq, count} header, so the blob costs no second buffer. */
static inline size_t wifi_survey_block_size(void)
{
    return 2 + DUNEOS_WIFI_SURVEY_MAX * sizeof(duneos_wifi_bss_t);
}

/* Returns the number of records published (>= 0), -ENOMEM when the block could
 * not be taken (nothing is published), the survey's own -errno, or -EIO when
 * the publish failed. *seq advances once the survey has results, as before,
 * so a half-written file never repeats a seq the readers already hold. */
static inline int wifi_survey_run(const wifi_survey_ops_t *ops, uint8_t *seq, bool passive)
{
    uint8_t *blob = ops->alloc(wifi_survey_block_size());
    if (!blob) return -ENOMEM;

    int n = ops->survey((duneos_wifi_bss_t *)(void *)blob, DUNEOS_WIFI_SURVEY_MAX,
                        passive ? 1 : 0);
    if (n < 0) {
        ops->release(blob);
        return n;
    }
    if (n > DUNEOS_WIFI_SURVEY_MAX) n = DUNEOS_WIFI_SURVEY_MAX;

    size_t body = (size_t)n * sizeof(duneos_wifi_bss_t);
    memmove(blob + 2, blob, body);
    blob[0] = ++*seq;
    blob[1] = (uint8_t)n;

    bool ok = ops->publish(blob, 2 + body);
    ops->release(blob);
    return ok ? n : -EIO;
}
