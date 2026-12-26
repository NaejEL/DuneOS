#pragma once
#include <stddef.h>
#include <stdint.h>

/* One log of text kept in RAM. A print never waits and may come from any core or context: the
 * writer reserves its bytes with one atomic add and publishes each byte with its lap tag, so a
 * reader stops at the first byte that is not yet written. Text holds no NUL byte. */
#define BARE_LOG_SIZE 16384u

typedef struct {
    uint32_t pos;
} bare_log_reader_t;

void bare_log_write(const char *s, size_t n);
/* Moves the reader to the oldest byte still in the ring; returns the number of bytes lost
 * before it (0 when the whole text since the start is still there). */
uint32_t bare_log_rewind(bare_log_reader_t *r);
/* Copies up to `cap` published bytes; returns how many (0 when caught up). A reader that was
 * overrun skips to the oldest byte still there and `lost` counts what it missed. */
size_t bare_log_read(bare_log_reader_t *r, char *dst, size_t cap, uint32_t *lost);
uint32_t bare_log_head(void);
void bare_log_reset(void);
