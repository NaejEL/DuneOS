#include "boot_guard.h"

#define MAGIC 0x42475244u

static uint32_t checksum(const boot_guard_record_t *r)
{
    return r->magic ^ (r->failures * 0x9E3779B9u) ^ (r->steady << 16) ^ 0xA5A5u;
}

static void store(boot_guard_record_t *r, uint32_t failures, uint32_t steady)
{
    r->magic = MAGIC;
    r->failures = failures;
    r->steady = steady;
    r->check = checksum(r);
}

bool boot_guard_begin(boot_guard_record_t *r, bool fault)
{
    const bool valid = r->magic == MAGIC && r->check == checksum(r);
    const uint32_t failures = valid && fault && r->steady == 0u ? r->failures + 1u : 0u;
    const bool give_up = failures >= BOOT_GUARD_MAX;
    store(r, give_up ? 0u : failures, 0u);
    return give_up;
}

bool boot_guard_settle(boot_guard_record_t *r, bool reachable)
{
    if (reachable) {
        store(r, 0u, 1u);
    }
    return reachable;
}
