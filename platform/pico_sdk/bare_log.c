#include "bare_log.h"

static volatile uint16_t slots[BARE_LOG_SIZE];
static uint32_t head;

static uint16_t tag_of(uint32_t pos)
{
    return (uint16_t)(((pos / BARE_LOG_SIZE) % 255u) + 1u) << 8;
}

void bare_log_reset(void)
{
    for (uint32_t i = 0; i < BARE_LOG_SIZE; i++)
        slots[i] = 0;
    __atomic_store_n(&head, 0, __ATOMIC_RELEASE);
}

uint32_t bare_log_head(void)
{
    return __atomic_load_n(&head, __ATOMIC_ACQUIRE);
}

void bare_log_write(const char *s, size_t n)
{
    if (n == 0)
        return;
    uint32_t start = __atomic_fetch_add(&head, (uint32_t)n, __ATOMIC_ACQ_REL);
    for (size_t i = 0; i < n; i++) {
        uint32_t pos = start + (uint32_t)i;
        slots[pos % BARE_LOG_SIZE] = (uint16_t)(tag_of(pos) | (uint8_t)s[i]);
    }
}

uint32_t bare_log_rewind(bare_log_reader_t *r)
{
    uint32_t h = bare_log_head();
    r->pos = h > BARE_LOG_SIZE ? h - BARE_LOG_SIZE : 0;
    return r->pos;
}

size_t bare_log_read(bare_log_reader_t *r, char *dst, size_t cap, uint32_t *lost)
{
    uint32_t h = bare_log_head();
    if (lost)
        *lost = 0;
    if (h - r->pos > BARE_LOG_SIZE) {
        uint32_t oldest = h - BARE_LOG_SIZE;
        if (lost)
            *lost = oldest - r->pos;
        r->pos = oldest;
    }
    size_t n = 0;
    while (n < cap && r->pos != h) {
        uint16_t v = slots[r->pos % BARE_LOG_SIZE];
        if ((uint16_t)(v & 0xff00u) != tag_of(r->pos))
            break;
        dst[n++] = (char)(v & 0xffu);
        r->pos++;
    }
    return n;
}
