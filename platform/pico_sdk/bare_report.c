#include "bare_report.h"

#include <stddef.h>

__attribute__((section(".kept"))) static volatile bare_report_t kept_report;
__attribute__((section(".kept"))) static volatile bare_kept_state_t kept_state;
__attribute__((section(".kept"))) static volatile bare_run_t kept_run;

uint32_t bare_report_checksum(const void *p, unsigned words)
{
    const uint32_t *w = (const uint32_t *)p;
    uint32_t sum = 0x9e3779b9u;
    for (unsigned i = 0; i < words; i++)
        sum = (sum << 5 | sum >> 27) ^ w[i];
    return sum;
}

static void copy_words(volatile void *dst, const void *src, unsigned bytes)
{
    volatile uint32_t *d = (volatile uint32_t *)dst;
    const uint32_t *s = (const uint32_t *)src;
    for (unsigned i = 0; i < bytes / 4; i++)
        d[i] = s[i];
}

void bare_report_store(const bare_report_t *r)
{
    bare_report_t local = *r;
    local.magic = BARE_REPORT_MAGIC;
    local.check = bare_report_checksum(&local, (offsetof(bare_report_t, check)) / 4);
    copy_words(&kept_report, &local, sizeof local);
}

int bare_report_take(bare_report_t *out)
{
    bare_report_t local;
    copy_words(&local, (const void *)&kept_report, sizeof local);
    kept_report.magic = 0;
    if (local.magic != BARE_REPORT_MAGIC
        || local.check != bare_report_checksum(&local, (offsetof(bare_report_t, check)) / 4))
        return 0;
    *out = local;
    return 1;
}

int bare_report_pending(void)
{
    return kept_report.magic == BARE_REPORT_MAGIC;
}

void bare_kept_state_store(const bare_kept_state_t *s)
{
    bare_kept_state_t local = *s;
    local.magic = BARE_REPORT_MAGIC;
    local.check = bare_report_checksum(&local, (offsetof(bare_kept_state_t, check)) / 4);
    copy_words(&kept_state, &local, sizeof local);
}

int bare_kept_state_load(bare_kept_state_t *out)
{
    bare_kept_state_t local;
    copy_words(&local, (const void *)&kept_state, sizeof local);
    if (local.magic != BARE_REPORT_MAGIC
        || local.check != bare_report_checksum(&local, (offsetof(bare_kept_state_t, check)) / 4))
        return 0;
    *out = local;
    return 1;
}

void bare_kept_state_clear(void)
{
    kept_state.magic = 0;
}

void bare_run_store(const bare_run_t *r)
{
    bare_run_t local = *r;
    local.magic = BARE_REPORT_MAGIC;
    local.check = bare_report_checksum(&local, (offsetof(bare_run_t, check)) / 4);
    copy_words(&kept_run, &local, sizeof local);
}

int bare_run_load(bare_run_t *out)
{
    bare_run_t local;
    copy_words(&local, (const void *)&kept_run, sizeof local);
    if (local.magic != BARE_REPORT_MAGIC
        || local.check != bare_report_checksum(&local, (offsetof(bare_run_t, check)) / 4))
        return 0;
    *out = local;
    return 1;
}
