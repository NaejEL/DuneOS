#include "duneos/ir_learn.h"

#include <errno.h>

#include "duneos/lirc_ioctl.h"

void ir_learn_raw_init(ir_learn_raw_t *r, uint32_t *dur, size_t cap)
{
    r->dur = dur;
    r->cap = cap;
    r->n   = 0;
}

int ir_learn_raw_append(ir_learn_raw_t *r, const uint32_t *words, size_t cnt, uint32_t gap_us)
{
    size_t first = 0;
    while (first < cnt && !LIRC_IS_PULSE(words[first])) first++;
    if (first == cnt) return -EINVAL;
    size_t last = cnt;
    while (last > first && !LIRC_IS_PULSE(words[last - 1])) last--;
    size_t add = last - first;
    size_t need = add + (r->n ? 1 : 0);
    if (r->n + need > r->cap) return -ENOSPC;
    if (r->n) r->dur[r->n++] = gap_us > LIRC_VALUE_MASK ? LIRC_VALUE_MASK : gap_us;
    for (size_t i = first; i < last; i++) r->dur[r->n++] = LIRC_VALUE(words[i]);
    return 0;
}

uint32_t ir_learn_gap_us(uint32_t timeout_us, uint64_t end_seen_us, uint64_t next_seen_us)
{
    uint64_t extra = next_seen_us > end_seen_us ? next_seen_us - end_seen_us : 0;
    uint64_t gap = (uint64_t)timeout_us + extra;
    return gap > LIRC_VALUE_MASK ? LIRC_VALUE_MASK : (uint32_t)gap;
}
